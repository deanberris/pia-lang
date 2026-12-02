#include "Stats.h"

#include <fstream>
#include <iostream>
#include <utility>
#include <vector>

#include <sys/resource.h>

namespace pia::piac::stats {
namespace {

struct State {
  bool on = false;
  bool written = false;
  std::string path;
  std::chrono::steady_clock::time_point start;
  // In first-seen order, so the file reads as the pipeline runs.
  std::vector<std::pair<std::string, double>> phases;
  std::vector<std::pair<std::string, uint64_t>> counts;
};

State &state() {
  static State s;
  return s;
}

template <typename T>
T &slot(std::vector<std::pair<std::string, T>> &v, const std::string &name) {
  for (auto &[k, x] : v)
    if (k == name)
      return x;
  v.emplace_back(name, T());
  return v.back().second;
}

// Peak resident set in KiB: getrusage reports KiB on Linux and bytes on
// macOS.
uint64_t peakRssKib() {
  struct rusage u {};
  if (getrusage(RUSAGE_SELF, &u) != 0)
    return 0;
#ifdef __APPLE__
  return static_cast<uint64_t>(u.ru_maxrss) / 1024;
#else
  return static_cast<uint64_t>(u.ru_maxrss);
#endif
}

} // namespace

void enable(const std::string &path) {
  State &s = state();
  s.on = true;
  s.path = path;
  s.start = std::chrono::steady_clock::now();
}

bool enabled() { return state().on; }

void count(const std::string &name, uint64_t value) {
  if (state().on)
    slot(state().counts, name) = value;
}

void add(const std::string &name, uint64_t value) {
  if (state().on)
    slot(state().counts, name) += value;
}

Phase::Phase(const char *name)
    : name(name), start(std::chrono::steady_clock::now()) {}

Phase::~Phase() {
  if (!state().on)
    return;
  std::chrono::duration<double, std::milli> ms =
      std::chrono::steady_clock::now() - start;
  slot(state().phases, name) += ms.count();
}

bool write() {
  State &s = state();
  if (!s.on || s.written)
    return true;
  s.written = true;
  std::chrono::duration<double, std::milli> total =
      std::chrono::steady_clock::now() - s.start;
  std::ofstream out(s.path);
  out << "{\n  \"phases_ms\": {";
  const char *sep = "";
  for (const auto &[name, ms] : s.phases) {
    out << sep << "\n    \"" << name << "\": " << ms;
    sep = ",";
  }
  out << "\n  },\n  \"counts\": {";
  sep = "";
  for (const auto &[name, n] : s.counts) {
    out << sep << "\n    \"" << name << "\": " << n;
    sep = ",";
  }
  out << "\n  },\n  \"total_ms\": " << total.count()
      << ",\n  \"peak_rss_kib\": " << peakRssKib() << "\n}\n";
  if (!out) {
    std::cerr << "piac: cannot write " << s.path << "\n";
    return false;
  }
  return true;
}

} // namespace pia::piac::stats
