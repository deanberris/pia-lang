// The meaning of a lowering's MLIR, written in Pia (ADR 0065, section 3):
// what each op does to the parameters' elements, as a postcondition over
// the parameters' names, which the refinement goal composes in place of
// the Pia body. piac gives a meaning to `linalg` ops, generalised to
// `linalg.generic`, over integer buffers viewed whole, with integer
// `arith` in their scalar bodies. A lowering that uses any other op has
// none, and stays a trusted item.
//
// Arithmetic wraps, as MLIR's does: each scalar body is a spec function
// marked `@overflow(wrap)`, and a reduction is a fold of it over the
// reduction dimension, in the order the loop nest runs.

#ifndef PIA_CODEGEN_MEANINGS_H
#define PIA_CODEGEN_MEANINGS_H

#include <string>
#include <vector>

#include "mlir/Dialect/Func/IR/FuncOps.h"
#include "llvm/ADT/StringRef.h"

namespace pia::codegen {

// What one op does, in Pia. In `ensures` and in the meaning's specs,
// `${a}` stands for the declaration of parameter `a` as an input, such
// as `(a : mat8)`, which the refinement goal writes from the source.
struct OpMeaning {
  std::string op;                 // the op as the lowering wrote it
  std::string writes;             // the parameter whose elements it writes
  std::vector<std::string> reads; // the parameters it reads, in order
  std::string ensures;            // the postcondition, over those names
  // For a reduction: the fold spec `ensures` calls, and its parameters in
  // order, each a name and a type (`${a}`'s for a parameter of the
  // function), its precondition and the dimension its measure counts.
  std::string fold;
  std::vector<std::pair<std::string, std::string>> foldParams;
  std::string foldRequires;
  std::string foldMeasure;
};

struct Meaning {
  // Empty when every op has a meaning; else why the lowering has none,
  // as in "piac has no meaning for 'math.sqrt' yet".
  std::string unknown;
  // Spec functions the postconditions call, as Pia text.
  std::vector<std::string> specs;
  std::vector<OpMeaning> ops;
};

// The meaning of `body`, the lowering of `f` after splicing and
// bufferisation, whose arguments are `f`'s. Spec functions are named
// `<prefix>body<k>` and `<prefix>fold<k>`.
Meaning meaningOf(mlir::func::FuncOp f, mlir::func::FuncOp body,
                  llvm::StringRef prefix);

} // namespace pia::codegen

#endif // PIA_CODEGEN_MEANINGS_H
