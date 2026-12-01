// What metaprograms cost during expansion, for `piac --meta-stats`
// (ADR 0097, section 7): per metaprogram, how often it ran, the steps it
// took and the time it spent, and, once metaprograms call compiled library
// code (ADR 0097, step 2), those calls and the time spent compiling them.
// It is measured first so each later step's effect can be seen.

#ifndef PIA_META_STATS_H
#define PIA_META_STATS_H

#include <cstdint>
#include <map>
#include <ostream>
#include <string>

namespace pia::meta {

struct MetaStats {
  struct Entry {
    // Times it was the first metaprogram of an expansion: a derive, a
    // top-level call, a theory builder, a lowering or a tactic.
    uint64_t runs = 0;
    // Times it was applied, from an expansion or from another metaprogram.
    uint64_t calls = 0;
    // Interpreter steps taken in its own body, not in the metaprograms it
    // called. They count against the step budget.
    uint64_t steps = 0;
    // The most steps of an expansion when one of its runs ended, all
    // metaprograms and their arguments included: how close it came to the
    // budget.
    uint64_t maxRunSteps = 0;
    // Wall time from entering it to leaving it, counted once however deeply
    // it recurses; it includes the metaprograms it called.
    uint64_t ns = 0;
    // Calls of compiled, proved library functions (ADR 0097, step 2), the
    // time spent running them and the time spent compiling them.
    uint64_t compiledCalls = 0;
    uint64_t compiledNs = 0;
    uint64_t compileNs = 0;
  };
  std::map<std::string, Entry> entries;
  // Wall time of every run from start to end, and the steps of all runs.
  uint64_t runNs = 0;
  uint64_t steps = 0;
  // The part of runNs spent in compile-time calls, compiling or running.
  uint64_t compiledInRunsNs = 0;
  // The functions compiled for compile-time calls, and how many of them
  // the compiled-code cache had (ADR 0097, section 4).
  uint64_t builtFunctions = 0;
  uint64_t cachedFunctions = 0;

  // Prints one `meta-stats:` line with the totals, then one
  // `meta-stats-meta:` line per metaprogram, most steps first, as
  // `--verify-stats` prints its lines: key=value pairs a tool can read.
  void print(std::ostream &os) const;
};

} // namespace pia::meta

#endif // PIA_META_STATS_H
