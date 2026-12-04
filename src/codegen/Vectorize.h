//===- Vectorize.h - linalg ops to vector code in MLIR ---------*- C++ -*-===//
//
// The first step of vectorising in MLIR, before LLVM (the optimisation
// plan's Part 1): a `linalg` op that a lowering wrote (ADR 0065), such as
// one of `Pia.Linalg`'s (ADR 0090), is tiled to the target's vector width
// and vectorised with linalg's vectoriser, instead of becoming scalar loops
// that LLVM has to vectorise again.
//
//===----------------------------------------------------------------------===//

#ifndef PIA_CODEGEN_VECTORIZE_H
#define PIA_CODEGEN_VECTORIZE_H

#include "mlir/Dialect/Func/IR/FuncOps.h"
#include "mlir/IR/BuiltinOps.h"
#include "llvm/ADT/StringRef.h"

namespace pia::codegen {

// The `@fp` licence (ADR 0012) of the function a linalg op's lowering came
// from, as `#arith.fastmath<...>` flags on the op.
constexpr llvm::StringLiteral kLinalgLicence = "pia.fp";

// Vectorises each `linalg` op in `module` whose shapes are static and whose
// operands are buffers of integers or floats, at `vectorBits` bits a vector
// (the `Target` model's `vector_bits`). A reduction dimension is never
// split, so every sum is added in the op's own order. A float contraction
// fuses its multiply and add only under `@fp(contract)`; without it each
// lane rounds the product and then the sum, as the scalar loop does, so
// the result is the same bit for bit. An op that does not fit is left as
// it is, for `convert-linalg-to-loops`, with its licence on its body's ops
// for LLVM (which is how a reduction along the contiguous dimension is
// split, under `@fp(reassoc)`). An extent no vector width divides is split
// into whole vectors and a remainder, which is a narrower vector, a masked
// one where the target masks lanes of `maskedBits` or wider (the `Target`
// model's `masked_bits`, 0 for none), or scalar loops. Returns how many
// ops were vectorised.
unsigned vectorizeLinalg(mlir::ModuleOp module, unsigned vectorBits,
                         unsigned maskedBits = 0);

// Takes the vector code in `func` down to what ConvertVectorToLLVM takes,
// once reads and writes that every iteration repeats have moved out of
// their loops. vectorizeLinalg calls it on each function it changed, and
// the affine path (src/codegen/Affine.h) on each of its own.
void finishVectors(mlir::func::FuncOp func);

} // namespace pia::codegen

#endif // PIA_CODEGEN_VECTORIZE_H
