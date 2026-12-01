// Compile-time calls (ADR 0097): a metaprogram that applies an ordinary
// function of the program runs it compiled, through ORC.
//
// The first call of a function takes the items it reaches from the
// program as the expansion sees it, expands and generates them on their
// own, proves them, and compiles them for the host into a JIT engine. A
// function is callable only when everything it reaches is proved, has a
// body to compile (no extern, and of imported code only what an interface
// shows the body of, such as a generic function), free of `assume`, and its
// cost has a bound: a `costs` clause, or none needed because nothing it
// reaches loops or recurses. Each call then checks the argument types and
// the `requires`, charges the bound at the arguments to the expansion's
// step budget, and runs the code. Lowerings are never used: the proved
// Pia body runs.
//
// Integers, `bool`, slices and arrays of them, and records of those cross
// the boundary as the C entry point takes them; a mutable slice parameter
// takes `arena`, fresh memory mapped for that call alone (ADR 0097,
// section 3).

#ifndef PIA_COMPTIME_COMPTIME_H
#define PIA_COMPTIME_COMPTIME_H

#include <string>

#include "meta/Expand.h"
#include "verify/Verifier.h"

namespace pia::comptime {

struct Options {
  // The file and its text, for IRGen's diagnostics and boxes (ADR 0046).
  std::string file;
  std::string source;
  // How the callees are proved: the solver's limits, threads and proof
  // cache. `only` is ignored: every function a call reaches is proved.
  verify::Options verify;
  // How the callees' own metaprograms expand: the target, embeds. A
  // compile-time call while expanding them is an error.
  meta::Options meta;
  // The size of the arena a call that allocates gets (`--meta-memory`,
  // ADR 0097, section 3).
  uint64_t memoryMiB = 256;
};

// A host for meta::Options::comptime. Its engines live as long as the
// host (copies share them).
meta::ComptimeHost makeHost(Options options);

} // namespace pia::comptime

#endif // PIA_COMPTIME_COMPTIME_H
