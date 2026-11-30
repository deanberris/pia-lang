// Test mode (ADR 0056, section 4; ADR 0093, section 1): `@test` items, and
// the run cases that `Pia.Test.Gen` writes for an extern.
//
// A run case is a lemma marked `@case(run, f, k)`, written by
// `Pia.Test.Gen` for an extern f: its requires pins f's parameters to the
// case's inputs, it takes f's result as its last parameter, and its ensures
// is f's ensures of that result. piac --test writes a C harness that calls
// f at each case's inputs and checks the ensures at run time, over 128-bit
// integers with every operation checked for overflow, and prints one line
// per case:
//
//   f k pass|fail|overflow value
//
// A contract with no meaning in code (a quantifier, a real, a call of
// another function) leaves its case unrunnable, and the report says why.
// Everything here is syntax: it runs before IRGen, and builds without MLIR.

#ifndef PIA_TOOLS_PIAC_TESTMODE_H
#define PIA_TOOLS_PIAC_TESTMODE_H

#include <string>
#include <vector>

#include "syntax/Diagnostics.h"
#include "syntax/Syntax.h"

namespace pia::testmode {

// Replaces each `@test item` with the item in test mode, and removes it
// otherwise, so an ordinary build never sees it (ADR 0056, section 4).
void applyTestItems(syntax::Node &program, bool testMode);

// A C scalar type that a run case can pass or print.
struct CType {
  std::string name; // "uint8_t", "int64_t", "bool"
  bool isSigned = false;
  bool isBool = false;
};

struct RunCase {
  std::string function; // f
  std::string symbol;   // the extern's C symbol
  int number = 0;       // k
  std::vector<std::string> params;
  std::vector<std::string> inputs; // C literals, in parameter order
  std::vector<CType> paramTypes;
  CType result;
  std::string check;      // the ensures as a C expression, over v_<param>
  std::string unrunnable; // why the ensures has no C form, if it has none
  syntax::SourceLoc loc;
  // What the run printed: "pass", "fail" or "overflow", and the result.
  std::string verdict, observed;
};

// The run cases of the expanded program. A case whose function's types have
// no C scalar, or whose inputs are not all pinned, is reported as an error.
std::vector<RunCase> runCases(const syntax::Node &program,
                              syntax::Diagnostics &diags);

// Removes the run cases, which are checked by running and never proved.
// Returns how many it removed.
size_t dropRunCases(syntax::Node &program);

// The C program that calls each runnable case's function, checks its
// ensures and prints `f k verdict value`.
std::string harness(const std::vector<RunCase> &cases);

// Reads the harness's output into the cases. Returns how many runnable
// cases printed no line, because the run stopped before them.
size_t readVerdicts(std::vector<RunCase> &cases, const std::string &output);

// The case's inputs, as `a = 255, b = 254`.
std::string describe(const RunCase &c);

} // namespace pia::testmode

#endif // PIA_TOOLS_PIAC_TESTMODE_H
