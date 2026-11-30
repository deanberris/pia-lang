// The refinement goal of a lowering (ADR 0065, section 3), as Pia: for
// each function whose lowering's ops all have a meaning, a function with
// the same parameters and contract whose body calls one contract-only
// function per op, whose postcondition is that op's meaning. Proving it
// proves that the MLIR form meets the function's contract.
//
// The text is appended to the source and the program compiled again, so
// it reads the module's own spec functions and types as the function
// does. Its goals are reported at the `@lower` attribute.

#ifndef PIA_TOOLS_PIAC_REFINE_H
#define PIA_TOOLS_PIAC_REFINE_H

#include <string>
#include <vector>

#include "codegen/Lowerings.h"
#include "syntax/Syntax.h"

namespace pia::piac {

struct Refinement {
  std::string function; // the lowered function's symbol
  std::string name;     // a function or lemma of its refinement goal
  std::string where;    // the attribute, as file:line:col
};

struct RefinementSource {
  // Appended to the source: every line of it is past `firstLine - 1`.
  std::string text;
  unsigned firstLine = 0;
  std::vector<Refinement> refinements;
  // Text to insert into the source, each at an offset, in no order: an
  // `@opaque` on a user's spec that a reduction's fold is proved equal to,
  // so the refinement goal composes the ops' meanings without unfolding
  // it. None holds a newline, so lines stay where they were.
  std::vector<std::pair<uint32_t, std::string>> inserts;
  // The lowerings that stay trusted, each with why.
  std::vector<std::pair<std::string, std::string>> trusted;
};

// The refinement goals of `lowerings`, a program's, as text to append to
// `source`, whose syntax tree is `tree`. A lowering whose MLIR has no
// meaning, or whose function piac cannot restate, stays trusted.
RefinementSource
refinementSource(const std::vector<codegen::Lowering> &lowerings,
                 const syntax::Node &tree, const std::string &source);

} // namespace pia::piac

#endif // PIA_TOOLS_PIAC_REFINE_H
