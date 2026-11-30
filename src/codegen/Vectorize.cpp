#include "codegen/Vectorize.h"

#include <cstdint>

#include "mlir/Conversion/VectorToSCF/VectorToSCF.h"
#include "mlir/Dialect/Affine/IR/AffineOps.h"
#include "mlir/Dialect/Func/IR/FuncOps.h"
#include "mlir/Dialect/Linalg/IR/Linalg.h"
#include "mlir/Dialect/Linalg/Transforms/Hoisting.h"
#include "mlir/Dialect/Linalg/Transforms/Transforms.h"
#include "mlir/Dialect/MemRef/IR/MemRef.h"
#include "mlir/Dialect/SCF/Transforms/TileUsingInterface.h"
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

// The tile sizes that make `op`'s tiles one vector wide along its output's
// last dimension and up to four rows deep along the one before, or nothing
// if it should stay scalar. Every other dimension, reductions included, is
// a loop of tiles of one: splitting a reduction would add its terms in
// another order, which the proof of the op does not cover once its type is
// a float, and changes nothing that matters for an integer.
std::optional<llvm::SmallVector<int64_t>> tileSizes(mlir::linalg::LinalgOp op,
                                                    unsigned vectorBits) {
  if (!op.hasPureBufferSemantics() || op.getNumDpsInits() != 1)
    return std::nullopt;
  // Floats wait for ADR 0038's licences: the vector form of a contraction
  // fuses its multiply and add, which strict IEEE code may not.
  for (mlir::OpOperand &o : op->getOpOperands())
    if (!mlir::getElementTypeOrSelf(o.get().getType()).isSignlessInteger())
      return std::nullopt;
  llvm::SmallVector<int64_t> ranges = op.getStaticLoopRanges();
  if (ranges.empty() || llvm::any_of(ranges, mlir::ShapedType::isDynamic))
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
  llvm::SmallVector<int64_t> sizes(ranges.size(), 1);
  sizes[*inner] = largestDividing(ranges[*inner], lanes);
  if (sizes[*inner] < 2)
    return std::nullopt;
  if (out.getNumResults() >= 2)
    if (std::optional<unsigned> rows =
            parallelDim(out.getResults()[out.getNumResults() - 2]))
      sizes[*rows] = largestDividing(ranges[*rows], 4);
  return sizes;
}

} // namespace

unsigned vectorizeLinalg(mlir::ModuleOp module, unsigned vectorBits) {
  if (vectorBits == 0)
    return 0;
  mlir::MLIRContext *ctx = module.getContext();
  ctx->loadDialect<mlir::vector::VectorDialect, mlir::scf::SCFDialect,
                   mlir::memref::MemRefDialect, mlir::affine::AffineDialect>();
  llvm::SmallVector<mlir::linalg::LinalgOp> ops;
  module.walk([&](mlir::linalg::LinalgOp op) { ops.push_back(op); });

  mlir::IRRewriter rewriter(ctx);
  llvm::SetVector<mlir::func::FuncOp> changed;
  unsigned count = 0;
  for (mlir::linalg::LinalgOp op : ops) {
    std::optional<llvm::SmallVector<int64_t>> sizes = tileSizes(op, vectorBits);
    if (!sizes)
      continue;
    auto tileable = mlir::dyn_cast<mlir::TilingInterface>(op.getOperation());
    if (!tileable)
      continue;
    mlir::scf::SCFTilingOptions options;
    llvm::SmallVector<mlir::OpFoldResult> tiles;
    for (int64_t s : *sizes)
      tiles.push_back(rewriter.getIndexAttr(s));
    options.setTileSizes(tiles);
    rewriter.setInsertionPoint(op);
    mlir::FailureOr<mlir::scf::SCFTilingResult> tiled =
        mlir::scf::tileUsingSCF(rewriter, tileable, options);
    if (mlir::failed(tiled) || tiled->tiledOps.size() != 1)
      continue;
    auto func = op->getParentOfType<mlir::func::FuncOp>();
    // On buffers the op has no results: its tiles now do its writes.
    rewriter.eraseOp(op);
    if (func)
      changed.insert(func);
    mlir::Operation *tile = tiled->tiledOps.front();
    rewriter.setInsertionPoint(tile);
    mlir::FailureOr<mlir::linalg::VectorizationResult> vectorized =
        mlir::linalg::vectorize(rewriter, tile, /*inputVectorSizes=*/{},
                                /*inputScalableVecDims=*/{},
                                /*vectorizeNDExtract=*/false,
                                /*flatten1DDepthwiseConv=*/false,
                                /*assumeDynamicDimsMatchVecSizes=*/false,
                                /*createNamedContraction=*/true);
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
    mlir::populateVectorToSCFConversionPatterns(
        patterns, mlir::VectorTransferToSCFOptions().enableFullUnroll());
    (void)mlir::applyPatternsGreedily(func, std::move(patterns));
  }
  return count;
}

} // namespace pia::codegen
