//===- Affine.h - plain loop nests through MLIR's affine path --*- C++ -*-===//
//
// The optimisation plan's Part 1, #675: a nest of ordinary Pia loops whose
// subscripts and bounds are affine in its loop variables becomes an
// `affine.for` nest, which MLIR's super-vectoriser and unroll-and-jam
// take before LLVM sees it.
//
//===----------------------------------------------------------------------===//

#ifndef PIA_CODEGEN_AFFINE_H
#define PIA_CODEGEN_AFFINE_H

#include "mlir/IR/BuiltinOps.h"

namespace pia::codegen {

// Vectorises, at `vectorBits` bits a vector, the loop nests in `module`
// that fit the affine path, and returns how many loops it vectorised.
//
// A nest fits when every loop has step 1 and bounds that are affine in
// the loops around it and in values fixed for the whole function, every
// subscript is affine in the same way, every buffer it reads or writes is
// a parameter of rank one, every buffer it writes is proved apart from
// the function's other buffers (`pia.apart`, #644), and everything else
// in it only computes. Index arithmetic in Pia is checked, so a subscript
// such as `i * 16 + p` is a proved `nuw` sum, which is the affine
// expression. A loop variable times a value known only at run time, such
// as `i * n + j`, is not affine, so such a nest stays as it is.
//
// Adjacent nests over one range, the second reading what the first wrote
// at the same iterations and writing nothing the first touches, are fused
// into one first. In a nest that fits, the innermost loop that is
// parallel (no iteration reads what another writes), carries no value and
// touches each buffer contiguously or at one place is vectorised: its
// whole vectors first, and the iterations left over as a scalar loop that
// LLVM is told not to vectorise again. Each lane computes one iteration,
// in the iteration's own order, so floats round as written. When that
// loop holds a loop of its own, such as a matrix product's sum, the
// parallel loop around it is unrolled and jammed four ways, so the rows
// share what they read.
unsigned vectorizeAffine(mlir::ModuleOp module, unsigned vectorBits);

} // namespace pia::codegen

#endif // PIA_CODEGEN_AFFINE_H
