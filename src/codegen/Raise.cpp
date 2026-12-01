#include "codegen/Raise.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/Func/IR/FuncOps.h"
#include "mlir/Dialect/Linalg/IR/Linalg.h"
#include "mlir/Dialect/MemRef/IR/MemRef.h"
#include "mlir/Dialect/SCF/IR/SCF.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/IR/PatternMatch.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "mlir/Transforms/LoopInvariantCodeMotionUtils.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/SmallPtrSet.h"

namespace pia::codegen {
namespace {

// The parameters of `f` that every call proved apart from its other
// buffers (#644), read before codegen erases the mark.
llvm::SmallPtrSet<mlir::Value, 4> apartArguments(mlir::func::FuncOp f) {
  llvm::SmallPtrSet<mlir::Value, 4> out;
  auto marks = f->getAttrOfType<mlir::DenseI64ArrayAttr>("pia.apart");
  if (!marks || f.isExternal())
    return out;
  llvm::ArrayRef<int64_t> m = marks.asArrayRef();
  // The count first: if it changed, the indices may name other values.
  if (m.empty() || m[0] != int64_t(f.getNumArguments()))
    return out;
  for (int64_t i : m.drop_front())
    out.insert(f.getArgument(unsigned(i)));
  return out;
}

bool isRankOneBuffer(mlir::Value v) {
  auto t = mlir::dyn_cast<mlir::MemRefType>(v.getType());
  return t && t.getRank() == 1;
}

// Whether `op` may run on every iteration although the loop ran it on
// some: it reads and writes nothing and cannot trap or be undefined.
bool speculatable(mlir::Operation *op) {
  return mlir::isPure(op) && mlir::isSpeculatable(op) &&
         op->getNumRegions() == 0;
}

// An `scf.if` whose arms only compute is a select: both arms run, which
// they may, and the condition picks a result. Rewrites each such `if` in
// `body`, innermost first, and says whether every `if` went.
bool ifsToSelects(mlir::Block &body, mlir::RewriterBase &rewriter) {
  llvm::SmallVector<mlir::scf::IfOp> ifs;
  body.walk<mlir::WalkOrder::PostOrder>(
      [&](mlir::scf::IfOp op) { ifs.push_back(op); });
  for (mlir::scf::IfOp op : ifs) {
    if (op.getNumResults() == 0 || op.getElseRegion().empty())
      return false;
    for (mlir::Block *arm : {op.thenBlock(), op.elseBlock()})
      for (mlir::Operation &inner : arm->without_terminator())
        if (!speculatable(&inner))
          return false;
    mlir::Block *thenBlock = op.thenBlock(), *elseBlock = op.elseBlock();
    auto thenYield = mlir::cast<mlir::scf::YieldOp>(thenBlock->getTerminator());
    auto elseYield = mlir::cast<mlir::scf::YieldOp>(elseBlock->getTerminator());
    llvm::SmallVector<mlir::Value> thenValues(thenYield.getOperands());
    llvm::SmallVector<mlir::Value> elseValues(elseYield.getOperands());
    rewriter.eraseOp(thenYield);
    rewriter.eraseOp(elseYield);
    rewriter.inlineBlockBefore(thenBlock, op);
    rewriter.inlineBlockBefore(elseBlock, op);
    rewriter.setInsertionPoint(op);
    llvm::SmallVector<mlir::Value> picked;
    for (auto [t, e] : llvm::zip(thenValues, elseValues))
      picked.push_back(mlir::arith::SelectOp::create(rewriter, op.getLoc(),
                                                     op.getCondition(), t, e));
    rewriter.replaceOp(op, picked);
  }
  return true;
}

// Where a loop reads or writes a buffer: at its index plus `value`, which
// is defined before the loop (none for 0), as an `i64` when `wide`.
struct Offset {
  mlir::Value value;
  bool wide = false;
  bool operator==(const Offset &o) const {
    return value == o.value && wide == o.wide;
  }
};

// The offset of `index` from the loop's index, if it is the loop's index
// plus a value defined before the loop. Pia computes indices in `i64` and
// casts them; an add the proof showed does not wrap (`nuw`) is the same
// add on `index`.
std::optional<Offset> offsetOf(mlir::Value index, mlir::scf::ForOp loop) {
  mlir::Value iv = loop.getInductionVar();
  if (index == iv)
    return Offset{};
  auto other = [&](mlir::Value a, mlir::Value b,
                   auto isIv) -> std::optional<mlir::Value> {
    if (isIv(a) && loop.isDefinedOutsideOfLoop(b))
      return b;
    if (isIv(b) && loop.isDefinedOutsideOfLoop(a))
      return a;
    return std::nullopt;
  };
  if (auto add = index.getDefiningOp<mlir::arith::AddIOp>())
    if (std::optional<mlir::Value> c = other(
            add.getLhs(), add.getRhs(), [&](mlir::Value v) { return v == iv; }))
      return Offset{*c, false};
  auto cast = index.getDefiningOp<mlir::arith::IndexCastUIOp>();
  if (!cast)
    return std::nullopt;
  auto isWideIv = [&](mlir::Value v) {
    auto c = v.getDefiningOp<mlir::arith::IndexCastUIOp>();
    return c && c.getIn() == iv && c.getType().isInteger(64);
  };
  mlir::Value wide = cast.getIn();
  if (isWideIv(wide))
    return Offset{};
  auto add = wide.getDefiningOp<mlir::arith::AddIOp>();
  if (!add || !wide.getType().isInteger(64) ||
      !mlir::arith::bitEnumContainsAll(add.getOverflowFlags(),
                                       mlir::arith::IntegerOverflowFlags::nuw))
    return std::nullopt;
  if (std::optional<mlir::Value> c =
          other(add.getLhs(), add.getRhs(), isWideIv))
    return Offset{*c, true};
  return std::nullopt;
}

// What a loop reads and writes, if it is an elementwise map, and where.
struct Map {
  llvm::SetVector<mlir::Value> reads, writes;
  llvm::DenseMap<mlir::Value, Offset> at;
  // Records where `buffer` is accessed: one place per buffer, so that two
  // elements of one buffer are never one element of the generic.
  bool access(mlir::Value buffer, Offset o) {
    auto [it, fresh] = at.try_emplace(buffer, o);
    return fresh || it->second == o;
  }
};

std::optional<Map> mapOf(mlir::scf::ForOp loop,
                         const llvm::SmallPtrSet<mlir::Value, 4> &apart) {
  if (loop.getNumResults() != 0 || loop.getNumRegionIterArgs() != 0)
    return std::nullopt;
  std::optional<int64_t> step = mlir::getConstantIntValue(loop.getStep());
  if (!step || *step != 1 || !loop.getInductionVar().getType().isIndex())
    return std::nullopt;
  Map m;
  for (mlir::Operation &op : loop.getBody()->without_terminator()) {
    if (auto load = mlir::dyn_cast<mlir::memref::LoadOp>(op)) {
      std::optional<Offset> o = offsetOf(load.getIndices().front(), loop);
      if (!isRankOneBuffer(load.getMemRef()) || !o ||
          !mlir::isa<mlir::BlockArgument>(load.getMemRef()) ||
          !m.access(load.getMemRef(), *o))
        return std::nullopt;
      m.reads.insert(load.getMemRef());
      continue;
    }
    if (auto store = mlir::dyn_cast<mlir::memref::StoreOp>(op)) {
      std::optional<Offset> o = offsetOf(store.getIndices().front(), loop);
      if (!isRankOneBuffer(store.getMemRef()) || !o ||
          !apart.contains(store.getMemRef()) ||
          !m.access(store.getMemRef(), *o) ||
          !m.writes.insert(store.getMemRef()))
        return std::nullopt;
      continue;
    }
    if (!speculatable(&op))
      return std::nullopt;
  }
  if (m.writes.empty())
    return std::nullopt;
  // A buffer read after the loop wrote it in the same iteration reads
  // what was written: the generic would read the old value.
  for (mlir::Operation &op : loop.getBody()->without_terminator())
    if (auto store = mlir::dyn_cast<mlir::memref::StoreOp>(op))
      for (mlir::Operation *after = op.getNextNode(); after;
           after = after->getNextNode())
        if (auto load = mlir::dyn_cast<mlir::memref::LoadOp>(after))
          if (load.getMemRef() == store.getMemRef())
            return std::nullopt;
  return m;
}

// The view of `buffer` that the loop's range covers.
mlir::Value viewOf(mlir::OpBuilder &b, mlir::Location at, mlir::Value buffer,
                   mlir::Value offset, mlir::Value size) {
  mlir::OpFoldResult one = b.getIndexAttr(1);
  return mlir::memref::SubViewOp::create(
      b, at, buffer, mlir::OpFoldResult(offset), mlir::OpFoldResult(size), one);
}

bool raise(mlir::scf::ForOp loop, const Map &m, mlir::RewriterBase &rewriter) {
  mlir::Location at = loop.getLoc();
  rewriter.setInsertionPoint(loop);
  mlir::Value lb = loop.getLowerBound(), ub = loop.getUpperBound();
  // A loop whose bounds cross runs no times, as the generic must.
  mlir::Value size = mlir::arith::MaxSIOp::create(
      rewriter, at, mlir::arith::SubIOp::create(rewriter, at, ub, lb),
      mlir::arith::ConstantIndexOp::create(rewriter, at, 0));
  // Where each view starts: the loop's first index plus the buffer's
  // offset.
  auto start = [&](mlir::Value buffer) -> mlir::Value {
    Offset o = m.at.lookup(buffer);
    if (!o.value)
      return lb;
    mlir::Value off = o.value;
    if (o.wide)
      off = mlir::arith::IndexCastUIOp::create(rewriter, at,
                                               rewriter.getIndexType(), off);
    return mlir::arith::AddIOp::create(rewriter, at, lb, off);
  };
  // A buffer that is written is an output, read through its block argument
  // when the loop also reads it; the rest are inputs.
  llvm::SmallVector<mlir::Value> ins, outs, inBuffers, outBuffers;
  for (mlir::Value r : m.reads)
    if (!m.writes.contains(r)) {
      inBuffers.push_back(r);
      ins.push_back(viewOf(rewriter, at, r, start(r), size));
    }
  for (mlir::Value w : m.writes) {
    outBuffers.push_back(w);
    outs.push_back(viewOf(rewriter, at, w, start(w), size));
  }
  mlir::MLIRContext *ctx = rewriter.getContext();
  mlir::AffineMap identity = mlir::AffineMap::getMultiDimIdentityMap(1, ctx);
  llvm::SmallVector<mlir::AffineMap> maps(ins.size() + outs.size(), identity);
  llvm::SmallVector<mlir::utils::IteratorType> iterators{
      mlir::utils::IteratorType::parallel};
  mlir::Block *body = loop.getBody();
  mlir::Value iv = loop.getInductionVar();
  mlir::linalg::GenericOp::create(
      rewriter, at, mlir::TypeRange{}, ins, outs, maps, iterators,
      [&](mlir::OpBuilder &nb, mlir::Location loc, mlir::ValueRange args) {
        mlir::IRMapping map;
        auto argOf = [&](mlir::Value buffer) -> mlir::Value {
          for (unsigned i = 0; i < inBuffers.size(); ++i)
            if (inBuffers[i] == buffer)
              return args[i];
          for (unsigned i = 0; i < outBuffers.size(); ++i)
            if (outBuffers[i] == buffer)
              return args[inBuffers.size() + i];
          return {};
        };
        // The index, for a body that uses it other than to index.
        if (llvm::any_of(iv.getUsers(), [](mlir::Operation *u) {
              return !mlir::isa<mlir::memref::LoadOp, mlir::memref::StoreOp>(u);
            })) {
          mlir::Value d = mlir::linalg::IndexOp::create(nb, loc, 0);
          map.map(iv, mlir::arith::AddIOp::create(nb, loc, d, lb));
        }
        llvm::SmallVector<mlir::Value> yields(outBuffers.size());
        for (mlir::Operation &op : body->without_terminator()) {
          if (auto load = mlir::dyn_cast<mlir::memref::LoadOp>(op)) {
            map.map(load.getResult(), argOf(load.getMemRef()));
            continue;
          }
          if (auto store = mlir::dyn_cast<mlir::memref::StoreOp>(op)) {
            for (unsigned i = 0; i < outBuffers.size(); ++i)
              if (outBuffers[i] == store.getMemRef())
                yields[i] = map.lookupOrDefault(store.getValueToStore());
            continue;
          }
          nb.clone(op, map);
        }
        mlir::linalg::YieldOp::create(nb, loc, yields);
      });
  rewriter.eraseOp(loop);
  return true;
}

} // namespace

unsigned raiseLoops(mlir::ModuleOp module) {
  mlir::MLIRContext *ctx = module.getContext();
  ctx->loadDialect<mlir::linalg::LinalgDialect, mlir::memref::MemRefDialect>();
  mlir::IRRewriter rewriter(ctx);
  unsigned count = 0;
  for (auto f : module.getOps<mlir::func::FuncOp>()) {
    llvm::SmallPtrSet<mlir::Value, 4> apart = apartArguments(f);
    if (apart.empty())
      continue;
    // Innermost loops only: an outer loop's body holds a loop, which is
    // not pure.
    llvm::SmallVector<mlir::scf::ForOp> loops;
    f.walk([&](mlir::scf::ForOp loop) {
      if (loop.getBody()->getOps<mlir::scf::ForOp>().empty())
        loops.push_back(loop);
    });
    for (mlir::scf::ForOp loop : loops) {
      // What the body computes the same way on every iteration, such as a
      // row's offset, moves before the loop, where an offset must be.
      mlir::moveLoopInvariantCode(
          mlir::cast<mlir::LoopLikeOpInterface>(loop.getOperation()));
      // Conditionals become selects first, on a loop that is otherwise a
      // map, so a loop that is not one is left as it was.
      bool onlyIfs = true;
      for (mlir::Operation &op : loop.getBody()->without_terminator())
        if (!mlir::isa<mlir::memref::LoadOp, mlir::memref::StoreOp,
                       mlir::scf::IfOp>(op) &&
            !speculatable(&op))
          onlyIfs = false;
      if (!onlyIfs)
        continue;
      bool hasIf = !loop.getBody()->getOps<mlir::scf::IfOp>().empty();
      if (hasIf) {
        // Check the arms before changing anything.
        bool pure = true;
        loop.getBody()->walk([&](mlir::scf::IfOp op) {
          if (op.getNumResults() == 0 || op.getElseRegion().empty())
            pure = false;
          for (mlir::Region &r : op->getRegions())
            for (mlir::Block &b : r)
              for (mlir::Operation &inner : b.without_terminator())
                if (!speculatable(&inner) && !mlir::isa<mlir::scf::IfOp>(inner))
                  pure = false;
        });
        if (!pure || !ifsToSelects(*loop.getBody(), rewriter))
          continue;
      }
      std::optional<Map> m = mapOf(loop, apart);
      if (m && raise(loop, *m, rewriter))
        ++count;
    }
  }
  return count;
}

} // namespace pia::codegen
