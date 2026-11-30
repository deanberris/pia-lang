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

#include "mlir/IR/BuiltinOps.h"

namespace pia::codegen {

// Vectorises each `linalg` op in `module` whose shapes are static and whose
// operands are buffers of integers, at `vectorBits` bits a vector (the
// `Target` model's `vector_bits`). A reduction dimension is never split, so
// every sum is added in the op's own order. An op that does not fit is left
// as it is, for `convert-linalg-to-loops`. Returns how many ops were
// vectorised.
unsigned vectorizeLinalg(mlir::ModuleOp module, unsigned vectorBits);

} // namespace pia::codegen

#endif // PIA_CODEGEN_VECTORIZE_H
