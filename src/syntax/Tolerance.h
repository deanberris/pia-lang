// The tolerance form `a ~= e within b` and the bounds derived for `a ~= e`
// (ADR 0038, section 1 and step 6).
#ifndef PIA_SYNTAX_TOLERANCE_H
#define PIA_SYNTAX_TOLERANCE_H

#include "syntax/Diagnostics.h"
#include "syntax/Syntax.h"

#include <optional>
#include <string>
#include <vector>

namespace pia::syntax {

// `finite a && to_real a - e <= b && e - to_real a <= b`, at `at`.
NodePtr toleranceNode(SourceLoc at, const Node &a, const Node &e, NodePtr b);

// The bound a function's body has against the exact value of its float
// expression, as a literal: forward, one rounding per operation, from the
// magnitudes its preconditions give its parameters (`x ~= c within r`).
// `names` are the parameters' names as `sigContracts`, an interface
// entry's, uses them, in order; empty keeps the definition's names.
// Returns no value, with `why`, for a body it cannot follow.
std::optional<std::string> deriveBound(const Node &fn,
                                       const std::vector<std::string> &names,
                                       const Node *sigContracts,
                                       std::string &why);

// The parameter names an interface entry gives, in order.
std::vector<std::string> sigParamNames(const Node &sigVal);

// Fills each `a ~= e` without `within` in a function's or an interface
// entry's postconditions with the bound derived from the function's body,
// and reports any elsewhere.
void deriveTolerances(Node &program, Diagnostics &diags);

} // namespace pia::syntax

#endif // PIA_SYNTAX_TOLERANCE_H
