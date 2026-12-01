#include "codegen/Vectorize.h"

#include <cstdint>

#include "mlir/Conversion/VectorToSCF/VectorToSCF.h"
#include "mlir/Dialect/Affine/IR/AffineOps.h"
#include "mlir/Dialect/Affine/IR/ValueBoundsOpInterfaceImpl.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/Arith/IR/ValueBoundsOpInterfaceImpl.h"
#include "mlir/Dialect/Func/IR/FuncOps.h"
#include "mlir/Dialect/LLVMIR/LLVMAttrs.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/Dialect/Linalg/IR/Linalg.h"
#include "mlir/Dialect/Linalg/IR/ValueBoundsOpInterfaceImpl.h"
#include "mlir/Dialect/Linalg/Transforms/Hoisting.h"
#include "mlir/Dialect/Linalg/Transforms/Transforms.h"
#include "mlir/Dialect/MemRef/IR/MemRef.h"
#include "mlir/Dialect/MemRef/IR/ValueBoundsOpInterfaceImpl.h"
#include "mlir/Dialect/SCF/IR/ValueBoundsOpInterfaceImpl.h"
#include "mlir/Dialect/SCF/Transforms/TileUsingInterface.h"
#include "mlir/Dialect/SCF/Transforms/Transforms.h"
#include "mlir/Dialect/Vector/IR/VectorOps.h"
#include "mlir/Dialect/Vector/Transforms/LoweringPatterns.h"
#include "mlir/Dialect/Vector/Transforms/VectorRewritePatterns.h"
#include "mlir/IR/PatternMatch.h"
#include "mlir/Interfaces/TilingInterface.h"
#include "mlir/Transforms/GreedyPatternRewriteDriver.h"
#include "llvm/ADT/SetVector.h"

namespace pia::codegen {
namespace {

// Whether `v` is a buffer whose last dimension is contiguous, so a vector
// along it is one load or store.
bool unitInnerStride(mlir::Value v) {
  auto type = mlir::dyn_cast<mlir::MemRefType>(v.getType());
  if (!type || type.getRank() == 0)
    return false;
  llvm::SmallVector<int64_t> strides;
  int64_t offset;
  if (mlir::failed(type.getStridesAndOffset(strides, offset)))
    return false;
  return strides.back() == 1;
}

// The largest power of two, at most `most`, that divides `n`.
int64_t largestDividing(int64_t n, int64_t most) {
  int64_t t = 1;
  while (t * 2 <= most && n % (t * 2) == 0)
    t *= 2;
  return t;
}

// The `@fp` licence on `op` (ADR 0012), none if it has no licence.
mlir::arith::FastMathFlags licenceOf(mlir::linalg::LinalgOp op) {
  auto fp = op->getAttrOfType<mlir::arith::FastMathFlagsAttr>(kLinalgLicence);
  return fp ? fp.getValue() : mlir::arith::FastMathFlags::none;
}

// Whether `op` computes on floats, so that how its terms are rounded and
// ordered is part of what it means.
bool onFloats(mlir::linalg::LinalgOp op) {
  return llvm::any_of(op->getOpOperands(), [](mlir::OpOperand &o) {
    return mlir::isa<mlir::FloatType>(
        mlir::getElementTypeOrSelf(o.get().getType()));
  });
}

// How one linalg op is vectorised.
struct Plan {
  // The tile sizes: one vector wide along the output's last dimension,
  // `inner`, up to four rows deep along the one before, and one along
  // every other dimension.
  llvm::SmallVector<int64_t> sizes;
  unsigned inner = 0;
  // Where to split the op along `inner` when no vector width divides it:
  // the part before is whole vectors, and the part after, the remainder,
  // is planned again on its own.
  std::optional<int64_t> split;
  // For a remainder narrower than a vector, on a target with masked
  // vector loads and stores: the vector sizes, one full vector along
  // `inner`, whose lanes past the end are masked off.
  std::optional<llvm::SmallVector<int64_t>> masked;
  // For an extent known only at run time: the op is tiled, and the loop
  // over `inner` peeled, so that every tile but the last is a whole
  // vector, which is then planned again with a static shape, and the
  // last is the remainder (`kTail`).
  bool peel = false;
  // What the peeled-off last tile is marked: `kNarrow` after a tile of
  // several vectors, `kTail` after a tile of one.
  llvm::StringRef last;
};

// The remainder a peeled loop left, whose extent is known only at run time
// and is less than a vector.
constexpr llvm::StringLiteral kTail = "pia.vector_tail";

// The remainder of a tile several vectors wide, which is planned again one
// vector at a time.
constexpr llvm::StringLiteral kNarrow = "pia.vector_narrow";

// How many vectors wide a tile of a map is when its extent is known only
// at run time: several independent vectors an iteration hide each one's
// latency, as LLVM's loop vectoriser does by interleaving.
constexpr int64_t kInterleave = 4;

// A whole tile of several vectors, which is vectorised as one.
constexpr llvm::StringLiteral kWide = "pia.vector_wide";

// How `op` is vectorised, or nothing if it should stay scalar. Tiles are
// one vector wide along the output's last dimension and up to four rows
// deep along the one before. Every other dimension, reductions included,
// is a loop of tiles of one: splitting a reduction would add its terms in
// another order, which the proof of the op does not cover once its type is
// a float, and changes nothing that matters for an integer. Each lane of a
// tile then does what one iteration of the scalar loop does, in the same
// order, so a float op needs no licence unless its tile is a contraction
// that fuses (see `vectorizeLinalg`).
//
// An extent no vector width divides, such as 37, is split: whole vectors,
// then the remainder (#674). A remainder is a narrower vector if a power
// of two covers it exactly, a masked vector where the target masks loads
// and stores of lanes that wide (`maskedBits`, AVX2's `vmaskmov` for 32
// and 64 bits) and the op has no reduction, and otherwise the next power
// of two down that divides it, or scalar loops.
std::optional<Plan> plan(mlir::linalg::LinalgOp op, unsigned vectorBits,
                         unsigned maskedBits) {
  if (!op.hasPureBufferSemantics() || op.getNumDpsInits() != 1)
    return std::nullopt;
  unsigned narrowest = ~0u;
  for (mlir::OpOperand &o : op->getOpOperands()) {
    mlir::Type t = mlir::getElementTypeOrSelf(o.get().getType());
    if (!t.isSignlessInteger() && !mlir::isa<mlir::FloatType>(t))
      return std::nullopt;
    if (mlir::isa<mlir::MemRefType>(o.get().getType()))
      narrowest = std::min(narrowest, t.getIntOrFloatBitWidth());
  }
  llvm::SmallVector<int64_t> ranges = op.getStaticLoopRanges();
  if (ranges.empty())
    return std::nullopt;
  mlir::OpOperand *init = op.getDpsInitOperand(0);
  mlir::AffineMap out = op.getMatchingIndexingMap(init);
  if (out.getNumResults() == 0 || !out.isProjectedPermutation())
    return std::nullopt;
  llvm::SmallVector<mlir::utils::IteratorType> iterators =
      op.getIteratorTypesArray();
  auto parallelDim = [&](mlir::AffineExpr e) -> std::optional<unsigned> {
    auto d = mlir::dyn_cast<mlir::AffineDimExpr>(e);
    if (!d || iterators[d.getPosition()] != mlir::utils::IteratorType::parallel)
      return std::nullopt;
    return d.getPosition();
  };
  std::optional<unsigned> inner = parallelDim(out.getResults().back());
  if (!inner || !unitInnerStride(init->get()))
    return std::nullopt;
  // Only the vector's own dimension may be known only at run time.
  for (unsigned d = 0; d < ranges.size(); ++d)
    if (d != *inner && mlir::ShapedType::isDynamic(ranges[d]))
      return std::nullopt;
  // Each buffer is read along `inner` contiguously, or not along it at all
  // (a broadcast, as `a` is in a matmul); anything else is a gather, which
  // LLVM's own vectoriser does as well.
  for (mlir::OpOperand &o : op->getOpOperands()) {
    if (!mlir::isa<mlir::MemRefType>(o.get().getType()))
      continue;
    mlir::AffineMap map = op.getMatchingIndexingMap(&o);
    if (!map.isProjectedPermutation())
      return std::nullopt;
    if (!map.isFunctionOfDim(*inner))
      continue;
    if (map.getResults().back() != out.getResults().back() ||
        !unitInnerStride(o.get()))
      return std::nullopt;
  }
  unsigned bits =
      mlir::getElementTypeOrSelf(init->get().getType()).getIntOrFloatBitWidth();
  int64_t lanes = std::max<int64_t>(1, vectorBits / std::max(bits, 8u));
  int64_t extent = ranges[*inner];
  Plan p;
  p.inner = *inner;
  p.sizes.assign(ranges.size(), 1);
  if (out.getNumResults() >= 2)
    if (std::optional<unsigned> rows =
            parallelDim(out.getResults()[out.getNumResults() - 2]))
      p.sizes[*rows] = largestDividing(ranges[*rows], 4);
  bool reduces = llvm::any_of(iterators, [](mlir::utils::IteratorType t) {
    return t == mlir::utils::IteratorType::reduction;
  });
  bool maskable = maskedBits && narrowest >= maskedBits && !reduces;
  if (mlir::ShapedType::isDynamic(extent)) {
    if (op->hasAttr(kTail)) {
      // Fewer lanes than a vector: one masked vector, or scalar loops.
      if (!maskable)
        return std::nullopt;
      p.masked = p.sizes;
      (*p.masked)[*inner] = lanes;
      return p;
    }
    if (lanes < 2)
      return std::nullopt;
    bool wide = !reduces && !op->hasAttr(kNarrow);
    p.sizes[*inner] = wide ? lanes * kInterleave : lanes;
    p.peel = true;
    p.last = wide ? kNarrow : kTail;
    return p;
  }
  if (op->hasAttr(kWide)) {
    p.sizes[*inner] = extent;
    return p;
  }
  if (extent > lanes && extent % lanes != 0) {
    p.sizes[*inner] = lanes;
    p.split = extent - extent % lanes;
    return p;
  }
  p.sizes[*inner] = largestDividing(extent, lanes);
  if (p.sizes[*inner] == extent && extent >= 2)
    return p;
  if (extent < lanes && maskable) {
    p.sizes[*inner] = extent;
    p.masked = p.sizes;
    (*p.masked)[*inner] = lanes;
    return p;
  }
  if (p.sizes[*inner] < 2)
    return std::nullopt;
  return p;
}

// A remainder left scalar becomes its loops now, marked so that LLVM does
// not vectorise them again: they run fewer times than a vector has lanes.
void scalarTail(mlir::RewriterBase &rewriter, mlir::linalg::LinalgOp op) {
  rewriter.setInsertionPoint(op);
  mlir::FailureOr<mlir::linalg::LinalgLoops> loops =
      mlir::linalg::linalgOpToLoops(rewriter, op);
  if (mlir::failed(loops))
    return;
  mlir::MLIRContext *ctx = rewriter.getContext();
  auto no = mlir::BoolAttr::get(ctx, true);
  auto vectorize =
      mlir::LLVM::LoopVectorizeAttr::get(ctx, no, {}, {}, {}, {}, {}, {});
  auto annotation = mlir::LLVM::LoopAnnotationAttr::get(
      ctx, {}, {}, vectorize, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, 0, {}, {},
      {});
  for (mlir::Operation *loop : *loops)
    loop->setAttr(mlir::LLVM::getLoopAnnotationAttrName(), annotation);
  rewriter.eraseOp(op);
}

// Folds the extents peeling made constant into the views' types, and the
// views' casts into the linalg ops that use them, so each whole tile has a
// static shape.
void foldShapes(mlir::scf::ForOp loop) {
  mlir::MLIRContext *ctx = loop.getContext();
  mlir::RewritePatternSet patterns(ctx);
  mlir::memref::SubViewOp::getCanonicalizationPatterns(patterns, ctx);
  mlir::memref::CastOp::getCanonicalizationPatterns(patterns, ctx);
  mlir::affine::AffineMinOp::getCanonicalizationPatterns(patterns, ctx);
  mlir::affine::AffineApplyOp::getCanonicalizationPatterns(patterns, ctx);
  mlir::linalg::GenericOp::getCanonicalizationPatterns(patterns, ctx);
  mlir::GreedyRewriteConfig config;
  config.setRegionSimplificationLevel(
      mlir::GreedySimplifyRegionLevel::Disabled);
  // Only the loop's own ops: others are still on the vectoriser's list.
  config.setStrictness(mlir::GreedyRewriteStrictness::ExistingAndNewOps);
  llvm::SmallVector<mlir::Operation *> inside;
  loop.getBody()->walk([&](mlir::Operation *op) { inside.push_back(op); });
  (void)mlir::applyOpPatternsGreedily(inside, std::move(patterns), config);
}

} // namespace

unsigned vectorizeLinalg(mlir::ModuleOp module, unsigned vectorBits,
                         unsigned maskedBits) {
  if (vectorBits == 0)
    return 0;
  mlir::MLIRContext *ctx = module.getContext();
  ctx->loadDialect<mlir::vector::VectorDialect, mlir::scf::SCFDialect,
                   mlir::memref::MemRefDialect, mlir::affine::AffineDialect>();
  // Peeling a loop whose extent is known at run time reasons about the
  // bounds of the values it computes.
  mlir::DialectRegistry bounds;
  mlir::affine::registerValueBoundsOpInterfaceExternalModels(bounds);
  mlir::arith::registerValueBoundsOpInterfaceExternalModels(bounds);
  mlir::linalg::registerValueBoundsOpInterfaceExternalModels(bounds);
  mlir::memref::registerValueBoundsOpInterfaceExternalModels(bounds);
  mlir::scf::registerValueBoundsOpInterfaceExternalModels(bounds);
  ctx->appendDialectRegistry(bounds);
  llvm::SmallVector<mlir::linalg::LinalgOp> ops;
  module.walk([&](mlir::linalg::LinalgOp op) { ops.push_back(op); });

  mlir::IRRewriter rewriter(ctx);
  llvm::SetVector<mlir::func::FuncOp> changed;
  unsigned count = 0;
  while (!ops.empty()) {
    mlir::linalg::LinalgOp op = ops.pop_back_val();
    std::optional<Plan> p = plan(op, vectorBits, maskedBits);
    if (!p) {
      if (op->hasAttr(kTail))
        scalarTail(rewriter, op);
      continue;
    }
    auto tileable = mlir::dyn_cast<mlir::TilingInterface>(op.getOperation());
    if (!tileable)
      continue;
    auto func = op->getParentOfType<mlir::func::FuncOp>();
    if (p->split) {
      // Whole vectors, then the remainder, which is planned again. On
      // buffers the parts are the op on two views, and the op is erased.
      rewriter.setInsertionPoint(op);
      auto [whole, rest] = mlir::linalg::splitOp(
          rewriter, tileable, p->inner, rewriter.getIndexAttr(*p->split));
      if (!whole || !rest)
        continue;
      if (auto r = mlir::dyn_cast<mlir::linalg::LinalgOp>(rest.getOperation()))
        ops.push_back(r);
      tileable = whole;
      op = mlir::cast<mlir::linalg::LinalgOp>(whole.getOperation());
    }
    // A contraction becomes `vector.contract`, then outer products, whose
    // multiply and add are one `vector.fma`. That rounds once where the
    // op rounds twice, so a float op takes it only under `@fp(contract)`;
    // otherwise its tile is a multiply and then an add, each lane in the
    // scalar loop's order.
    bool fuses = !onFloats(op) ||
                 mlir::arith::bitEnumContainsAll(
                     licenceOf(op), mlir::arith::FastMathFlags::contract);
    if (op->hasAttr(kTail)) {
      // A run-time remainder is already one tile: one masked vector.
      if (func)
        changed.insert(func);
      rewriter.setInsertionPoint(op);
      llvm::SmallVector<bool> scalable(p->masked->size(), false);
      if (mlir::succeeded(
              mlir::linalg::vectorize(rewriter, op, *p->masked, scalable,
                                      /*vectorizeNDExtract=*/false,
                                      /*flatten1DDepthwiseConv=*/false,
                                      /*assumeDynamicDimsMatchVecSizes=*/false,
                                      /*createNamedContraction=*/fuses))) {
        rewriter.eraseOp(op);
        ++count;
      }
      continue;
    }
    mlir::scf::SCFTilingOptions options;
    llvm::SmallVector<mlir::OpFoldResult> tiles;
    for (int64_t s : p->sizes)
      tiles.push_back(rewriter.getIndexAttr(s));
    options.setTileSizes(tiles);
    rewriter.setInsertionPoint(op);
    mlir::FailureOr<mlir::scf::SCFTilingResult> tiled =
        mlir::scf::tileUsingSCF(rewriter, tileable, options);
    if (mlir::failed(tiled) || tiled->tiledOps.size() != 1)
      continue;
    // On buffers the op has no results: its tiles now do its writes.
    rewriter.eraseOp(op);
    if (func)
      changed.insert(func);
    if (p->peel) {
      // Every tile of the loop over `inner` but the last is a whole
      // vector. Peeling the last off lets MLIR fold the others' extent to
      // the vector's width, and they are planned again with that shape;
      // the last is the remainder.
      auto loop = p->inner < tiled->loops.size()
                      ? mlir::dyn_cast<mlir::scf::ForOp>(
                            tiled->loops[p->inner].getOperation())
                      : mlir::scf::ForOp();
      mlir::scf::ForOp last;
      if (!loop || mlir::failed(mlir::scf::peelForLoopAndSimplifyBounds(
                       rewriter, loop, last)))
        continue;
      last.walk([&](mlir::linalg::LinalgOp t) {
        t->setAttr(p->last, rewriter.getUnitAttr());
        ops.push_back(t);
      });
      foldShapes(loop);
      loop.walk([&](mlir::linalg::LinalgOp t) {
        if (p->last == kNarrow)
          t->setAttr(kWide, rewriter.getUnitAttr());
        ops.push_back(t);
      });
      continue;
    }
    mlir::Operation *tile = tiled->tiledOps.front();
    rewriter.setInsertionPoint(tile);
    llvm::SmallVector<int64_t> vectorSizes;
    if (p->masked)
      vectorSizes = *p->masked;
    llvm::SmallVector<bool> scalable(vectorSizes.size(), false);
    mlir::FailureOr<mlir::linalg::VectorizationResult> vectorized =
        mlir::linalg::vectorize(rewriter, tile, vectorSizes, scalable,
                                /*vectorizeNDExtract=*/false,
                                /*flatten1DDepthwiseConv=*/false,
                                /*assumeDynamicDimsMatchVecSizes=*/false,
                                /*createNamedContraction=*/fuses);
    // A tile the vectoriser does not take stays a linalg op, and becomes
    // loops like any other.
    if (mlir::failed(vectorized))
      continue;
    rewriter.eraseOp(tile);
    ++count;
  }

  for (mlir::func::FuncOp func : changed) {
    // A matmul's accumulator tile is read and written once, around the
    // loop over its reduction, instead of once an iteration. This is sound
    // because a buffer the op writes shares no storage with the buffers it
    // reads (#644).
    mlir::linalg::hoistRedundantVectorTransfers(func);
    // An unfused float contraction's tile is a multiply over [rows, lanes,
    // 1] and a sum over the last, unit, dimension. The sum of one term is
    // an add, and without the unit dimension the multiply is a row of
    // lanes, rather than one lane at a time.
    {
      mlir::RewritePatternSet tidy(ctx);
      mlir::vector::MultiDimReductionOp::getCanonicalizationPatterns(tidy, ctx);
      mlir::vector::populateDropUnitDimWithShapeCastPatterns(tidy);
      mlir::vector::populateVectorTransferDropUnitDimsPatterns(tidy);
      mlir::vector::ShapeCastOp::getCanonicalizationPatterns(tidy, ctx);
      mlir::vector::BroadcastOp::getCanonicalizationPatterns(tidy, ctx);
      (void)mlir::applyPatternsGreedily(func, std::move(tidy));
    }
    // Then the vector ops go down to what ConvertVectorToLLVM takes:
    // contractions as outer products (a broadcast and a multiply-add a
    // row), and transfers of more than one dimension as one a row.
    mlir::RewritePatternSet patterns(ctx);
    mlir::vector::populateVectorTransferPermutationMapLoweringPatterns(
        patterns);
    mlir::vector::populateVectorContractLoweringPatterns(
        patterns, mlir::vector::VectorContractLowering::OuterProduct);
    auto parallel = mlir::vector::VectorMultiReductionLowering::InnerParallel;
    mlir::vector::populateVectorMultiReductionReorderPatterns(patterns,
                                                              parallel);
    mlir::vector::populateVectorMultiReductionFlatteningPatterns(patterns,
                                                                 parallel);
    mlir::vector::populateVectorMultiReductionUnrollingPatterns(patterns,
                                                                parallel);
    mlir::vector::populateVectorBroadcastLoweringPatterns(patterns);
    // A masked remainder's reads and writes take their masks as operands,
    // which become LLVM's masked loads and stores.
    mlir::vector::populateVectorMaskLoweringPatternsForSideEffectingOps(
        patterns);
    mlir::vector::populateVectorMaskOpLoweringPatterns(patterns);
    mlir::populateVectorToSCFConversionPatterns(
        patterns, mlir::VectorTransferToSCFOptions().enableFullUnroll());
    (void)mlir::applyPatternsGreedily(func, std::move(patterns));
  }
  return count;
}

} // namespace pia::codegen
