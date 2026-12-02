// `piac --stats=<file>` (ADR 0099, section 3): what one run of piac cost,
// written as JSON when it exits. Each phase's wall time (parse, expand,
// irgen, verify, lower, llvm, emit) goes to the trend tier, since it
// depends on the machine; the counts (MLIR ops after IRGen and after
// lowering, goals, Z3's resource count, LLVM instructions, object bytes)
// and peak RSS are what tools/bench/compiler_bench.py gates.
//
// Collection costs a clock read per phase, so the hooks stay in when the
// flag is off: `Phase` and `count` do nothing until `enable` is called.

#ifndef PIA_TOOLS_PIAC_STATS_H
#define PIA_TOOLS_PIAC_STATS_H

#include <chrono>
#include <cstdint>
#include <string>

namespace pia::piac::stats {

// Turns collection on; `write` sends it to `path`.
void enable(const std::string &path);
bool enabled();

// Sets a counter, or adds to it.
void count(const std::string &name, uint64_t value);
void add(const std::string &name, uint64_t value);

// Times a phase from construction to destruction. A phase entered twice
// (the refinement goals of lowerings parse and expand again) adds up.
class Phase {
public:
  explicit Phase(const char *name);
  ~Phase();
  Phase(const Phase &) = delete;
  Phase &operator=(const Phase &) = delete;

private:
  const char *name;
  std::chrono::steady_clock::time_point start;
};

// Writes the JSON file, with the total time since `enable` and the peak
// RSS. Returns false when the file cannot be written.
bool write();

// Writes on destruction, so every return from main leaves the file.
struct Writer {
  ~Writer() { write(); }
};

} // namespace pia::piac::stats

#endif // PIA_TOOLS_PIAC_STATS_H
