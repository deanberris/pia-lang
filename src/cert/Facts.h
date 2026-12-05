// The facts a `piac -g` build wrote into debug info (ADR 0098, section 6;
// docs/abi.md, "Facts in debug info"): `pia.fact` annotations of
// subprograms and parameters, and the `.debug_pia_facts` section's records
// for the facts no DIE holds, such as an op's. Read by `pia-cert facts`.

#ifndef PIA_CERT_FACTS_H
#define PIA_CERT_FACTS_H

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pia::cert {

// One fact, where it is and what it is about: "function", "param <name>"
// or "op". `address` is the first instruction at its location, from the
// line table, or the function's entry for a function's or a parameter's.
struct DebugFact {
  std::string function, file, about, text;
  unsigned line = 0, col = 0;
  std::optional<uint64_t> address;
};

// Adds the facts in an object, binary or `.dSYM`'s DWARF file to `facts`,
// sorted by place. Returns false and sets `error` when the file cannot be
// read or its facts section is of a version this reader does not know.
bool readFacts(const std::string &path, std::vector<DebugFact> &facts,
               std::string &error);

// A fact as `pia-cert facts` prints it: place, function, about, address,
// and the fact.
std::string format(const DebugFact &fact);

} // namespace pia::cert

#endif // PIA_CERT_FACTS_H
