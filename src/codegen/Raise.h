//===- Raise.h - proved loops to linalg.generic ----------------*- C++ -*-===//
//
// The optimisation plan's Part 1, #676: an ordinary Pia loop that is an
// elementwise map is raised to `linalg.generic`, so the vectoriser of
// src/codegen/Vectorize.h applies to the code people write, not only to
// `@lower` bodies.
//
//===----------------------------------------------------------------------===//

#ifndef PIA_CODEGEN_RAISE_H
#define PIA_CODEGEN_RAISE_H

#include "mlir/Dialect/Func/IR/FuncOps.h"
#include "mlir/IR/BuiltinOps.h"
#include "llvm/ADT/SmallPtrSet.h"

namespace pia::codegen {

// Raises each `scf.for` in `module` that is an elementwise map to a
// `linalg.generic` over views of its buffers, and returns how many it
// raised. A map is a loop of step 1 whose body reads and writes buffers
// only at the loop's index, writes each buffer at most once, and is
// otherwise pure, with conditionals whose arms are pure becoming selects.
// Every buffer it writes must be a parameter proved apart from the
// function's other buffers (`pia.apart`, #644), and every buffer it reads
// a parameter, so no write can reach a read at another index. The
// generic does what the loop did, element by element and in the same
// order for each element, so floats keep their rounding.
unsigned raiseLoops(mlir::ModuleOp module);

// The parameters of `f` that every call proved apart from its other
// buffers (#644, the `pia.apart` mark), read before codegen erases it.
llvm::SmallPtrSet<mlir::Value, 4> apartArguments(mlir::func::FuncOp f);

} // namespace pia::codegen

#endif // PIA_CODEGEN_RAISE_H
