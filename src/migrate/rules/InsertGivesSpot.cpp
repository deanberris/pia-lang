// ADR 0103, section 4 (Dean, 2026-12-03): a map's `insert m k v` gave
// `result bool oom`, true when it added k; it now gives k's spot,
// `result Pia.Mem.Map.spot oom`, so that `let e = insert m k v ? in e <- y`
// writes again with no second search. `e.found` says whether k was there
// before, so the old bool is `e.found = false`.
//
// A map's insert takes three arguments and a set's two, so the rule looks
// at the syntax alone. Where the old result was read as a bool, it wraps
// the call: `insert m k v ?` becomes `((insert m k v ?).found = false)`,
// which keeps the old meaning, so `piac migrate` applies it. A result that
// was dropped, as in `let _ = insert m k v ? in` or `insert m k v ?; ...`,
// or a binding already read as a spot, through `e.found`, `e.at` or
// `e <- y`, is left alone. A `match insert m k v with | Ok b -> ...` whose
// arm reads b is reported, for b to become `e.found = false` by hand.

#include <string>

#include "migrate/rules/Rules.h"

namespace pia::migrate {

namespace {

using syntax::Node;
using syntax::NodeKind;
using syntax::NodePtr;

// Whether `n` is `insert m k v`, or `M.insert m k v` through a path.
bool oldInsert(const Node &n) {
  if (n.kind != NodeKind::Apply || n.kids.size() != 4)
    return false;
  const Node &fn = *n.kids[0];
  if (fn.kind == NodeKind::Name)
    return fn.text == "insert";
  return fn.kind == NodeKind::Field && fn.text == "insert";
}

// Where the call starts: the head of its function's path.
uint32_t startOf(const Node &call) {
  const Node *fn = call.kids[0].get();
  while (fn->kind == NodeKind::Field && !fn->kids.empty())
    fn = fn->kids[0].get();
  return fn->loc.offset;
}

// Whether `body` reads `name` as a spot: `name.found`, `name.at`, or
// `name <- y`.
bool usedAsSpot(const Node &body, const std::string &name) {
  bool spot = false;
  syntax::preorder(body, [&](const Node &n) {
    if (n.kind == NodeKind::Field && !n.kids.empty() &&
        n.kids[0]->kind == NodeKind::Name && n.kids[0]->text == name)
      spot = true;
    if (n.kind == NodeKind::Assign && !n.kids.empty() &&
        n.kids[0]->kind == NodeKind::Name && n.kids[0]->text == name)
      spot = true;
    return !spot;
  });
  return spot;
}

// Whether `body` names `name` at all.
bool uses(const Node &body, const std::string &name) {
  bool seen = false;
  syntax::preorder(body, [&](const Node &n) {
    if (n.kind == NodeKind::Name && n.text == name)
      seen = true;
    return !seen;
  });
  return seen;
}

void wrap(const Rule &rule, const Node &tryNode, bool parens,
          std::vector<syntax::Lint> &out) {
  const Node &call = *tryNode.kids[0];
  uint32_t start = startOf(call);
  uint32_t end = tryNode.loc.offset + 1; // just past the `?`
  syntax::Lint l;
  l.name = rule.id;
  l.loc = call.kids[0]->loc;
  l.loc.offset = start;
  l.end = end;
  l.message = "a map's 'insert m k v' gives k's spot since " + rule.adr +
              ", not a bool; 'e.found = false' is what it was, true when "
              "it added k";
  l.fixTitle = "Read the spot as the old bool: '.found = false'";
  l.edits.push_back({start, start, parens ? "((" : "("});
  l.edits.push_back(
      {end, end, parens ? ").found = false)" : ").found = false"});
  l.preferred = true;
  out.push_back(std::move(l));
}

// Looks at n's own children, so a preorder walk, which needs no recursion
// for a long chain of operators (#642), sees each call with its parent.
void visit(const Rule &rule, const Node &n, std::vector<syntax::Lint> &out) {
  // `match insert m k v with | Ok b -> ... b ...`.
  if (n.kind == NodeKind::Match && !n.kids.empty() && oldInsert(*n.kids[0])) {
    for (size_t i = 1; i < n.kids.size(); ++i) {
      const Node &arm = *n.kids[i];
      if (arm.kind != NodeKind::Arm || arm.kids.size() < 2)
        continue;
      const Node &p = *arm.kids[0];
      if (p.kind != NodeKind::PCtor || p.text != "Ok" || p.kids.empty() ||
          p.kids[0]->kind != NodeKind::PVar)
        continue;
      const std::string &b = p.kids[0]->text;
      if (b == "_" || !uses(*arm.kids[1], b) || usedAsSpot(*arm.kids[1], b))
        continue;
      syntax::Lint l;
      l.name = rule.id;
      l.loc = p.kids[0]->loc;
      l.end = p.kids[0]->loc.offset + static_cast<uint32_t>(b.size());
      l.message = "a map's 'insert m k v' gives k's spot since " + rule.adr +
                  ", not a bool, so '" + b + "' is a spot; write '" + b +
                  ".found = false' where it was read as true when it added k";
      out.push_back(std::move(l));
    }
  }
  for (size_t i = 0; i < n.kids.size(); ++i) {
    const Node &k = *n.kids[i];
    if (k.kind != NodeKind::Try || k.kids.empty() || !oldInsert(*k.kids[0]))
      continue;
    // `let b = insert m k v ? in body`: LetIn's value is kids[3].
    if (n.kind == NodeKind::LetIn && i == 3) {
      bool dropped = n.text == "_" || n.kids.size() < 5 ||
                     !uses(*n.kids[4], n.text) ||
                     usedAsSpot(*n.kids[4], n.text);
      if (!dropped)
        wrap(rule, k, /*parens=*/false, out);
    } else if (!(n.kind == NodeKind::Sequence && i == 0) &&
               n.kind != NodeKind::Field) {
      // Not a statement, which drops the result, nor the object of a field,
      // as in `(insert m k v ?).found`, which reads it as a spot already.
      wrap(rule, k, /*parens=*/true, out);
    }
  }
}

void find(const Rule &rule, const Node &program, std::string_view,
          std::vector<syntax::Lint> &out) {
  syntax::preorder(program, [&](const Node &n) {
    visit(rule, n, out);
    return true;
  });
}

} // namespace

Rule insertGivesSpot() {
  return {"insert-gives-spot",
          "0.0.0+940",
          "a map's `insert m k v` gives k's spot, `result spot oom`, not "
          "`result bool oom`; the old bool is `e.found = false`",
          "ADR 0103",
          /*inBuilds=*/false,
          find};
}

} // namespace pia::migrate
