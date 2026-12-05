// The B+ tree benchmark's workload (#666) on std::map: n inserts of key
// key(i) with value i, n hits, n misses, a walk in key order, and erases of
// every even i, printing the same six numbers as the Pia port.

#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>

static uint32_t key(uint64_t i) { return (uint32_t)(i * 2654435761u); }

int main(int argc, char **argv) {
  long n = argc > 1 ? atol(argv[1]) : 1000;
  if (n < 1 || n > 10000000)
    abort();
  std::map<uint32_t, uint64_t> m;
  for (long i = 0; i < n; i++)
    m.emplace(key(i), (uint64_t)i);
  uint64_t hits = 0, misses = 0, seen = 0, sum = 0, erased = 0;
  for (long i = 0; i < n; i++) {
    auto it = m.find(key(i));
    if (it != m.end())
      hits += it->second;
  }
  for (long i = 0; i < n; i++)
    misses += m.count(key(i + n));
  for (const auto &[k, v] : m) {
    seen++;
    sum += k;
  }
  for (long i = 0; i < n; i += 2)
    erased += m.erase(key(i));
  printf("size %zu\nhits %" PRIu64 "\nmisses %" PRIu64 "\nseen %" PRIu64
         "\nsum %" PRIu64 "\nerased %" PRIu64 "\n",
         m.size(), hits, misses, seen, sum, erased);
  return 0;
}
