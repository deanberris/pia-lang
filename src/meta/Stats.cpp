#include "meta/Stats.h"

#include <algorithm>
#include <cstdio>
#include <vector>

namespace pia::meta {

namespace {

// Milliseconds with three decimals: expansions of a few microseconds still
// show.
std::string ms(uint64_t ns) {
  char buf[32];
  std::snprintf(buf, sizeof buf, "%.3f", static_cast<double>(ns) / 1e6);
  return buf;
}

} // namespace

void MetaStats::print(std::ostream &os) const {
  uint64_t runs = 0, maxRun = 0, compiledCalls = 0, compiledNs = 0,
           compileNs = 0;
  for (const auto &[name, e] : entries) {
    runs += e.runs;
    maxRun = std::max(maxRun, e.maxRunSteps);
    compiledCalls += e.compiledCalls;
    compiledNs += e.compiledNs;
    compileNs += e.compileNs;
  }
  // What is left of the runs' time once their compile-time calls are taken
  // out is the interpreter's.
  uint64_t interpNs = runNs > compiledInRunsNs ? runNs - compiledInRunsNs : 0;
  os << "meta-stats: metaprograms=" << entries.size() << " runs=" << runs
     << " steps=" << steps << " max_run_steps=" << maxRun
     << " interp_ms=" << ms(interpNs) << " compiled_calls=" << compiledCalls
     << " compiled_ms=" << ms(compiledNs) << " compile_ms=" << ms(compileNs)
     << " compiled_functions=" << builtFunctions
     << " cached=" << cachedFunctions << "\n";
  std::vector<const std::pair<const std::string, Entry> *> order;
  for (const auto &kv : entries)
    order.push_back(&kv);
  std::stable_sort(order.begin(), order.end(), [](auto *a, auto *b) {
    return a->second.steps > b->second.steps;
  });
  for (const auto *kv : order) {
    const Entry &e = kv->second;
    os << "meta-stats-meta: " << kv->first << " runs=" << e.runs
       << " calls=" << e.calls << " steps=" << e.steps
       << " max_run_steps=" << e.maxRunSteps << " ms=" << ms(e.ns)
       << " compiled_calls=" << e.compiledCalls
       << " compiled_ms=" << ms(e.compiledNs)
       << " compile_ms=" << ms(e.compileNs) << "\n";
  }
}

} // namespace pia::meta
