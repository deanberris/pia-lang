// Test mode: `@test` items and run cases (ADR 0056, ADR 0093). See
// TestMode.h.

#include "TestMode.h"

#include <cstdint>
#include <map>
#include <sstream>

namespace pia::testmode {
namespace {

using syntax::Node;
using syntax::NodeKind;
using syntax::NodePtr;

// The attributes on a let item's return annotation, where `@case` is.
const Node *attrsOf(const Node &item) {
  if (item.kind != NodeKind::LetItem || item.kids.size() < 2)
    return nullptr;
  const Node &ret = *item.kids[1];
  if (ret.kind != NodeKind::RetAnnot)
    return nullptr;
  for (const NodePtr &k : ret.kids)
    if (k->kind == NodeKind::Attrs)
      return k.get();
  return nullptr;
}

Node *runAttribute(const Node &item) {
  const Node *attrs = attrsOf(item);
  if (!attrs)
    return nullptr;
  for (const NodePtr &a : attrs->kids)
    if (a->text == "case" && a->kids.size() >= 3 &&
        a->kids[0]->kind == NodeKind::Name && a->kids[0]->text == "run")
      return a.get();
  return nullptr;
}

const Node *typeOf(const Node &param) {
  for (const NodePtr &k : param.kids)
    if (k->kind == NodeKind::Annot && k->kids.size() >= 2)
      return k->kids[1].get();
  return nullptr;
}

bool literal(const Node &n, __int128 &v) {
  if (n.kind == NodeKind::IntLit) {
    v = 0;
    for (char c : n.text) {
      if (c == '_')
        continue;
      if (c < '0' || c > '9')
        return false;
      v = v * 10 + (c - '0');
    }
    return true;
  }
  if (n.kind == NodeKind::Neg && n.kids.size() == 1 && literal(*n.kids[0], v)) {
    v = -v;
    return true;
  }
  return false;
}

std::string text128(__int128 v) {
  if (v == 0)
    return "0";
  bool neg = v < 0;
  unsigned __int128 u = neg ? -static_cast<unsigned __int128>(v)
                            : static_cast<unsigned __int128>(v);
  std::string s;
  while (u) {
    s.insert(s.begin(), char('0' + int(u % 10)));
    u /= 10;
  }
  return neg ? "-" + s : s;
}

// The storage of an integer range, as IntType::getStorageWidth chooses it:
// the narrowest of 8, 16, 32 and 64 bits, signed when the range is.
CType storage(__int128 lo, __int128 hi) {
  CType t;
  t.isSigned = lo < 0;
  for (int bits : {8, 16, 32, 64}) {
    __int128 min = t.isSigned ? -(static_cast<__int128>(1) << (bits - 1)) : 0;
    __int128 max = t.isSigned ? (static_cast<__int128>(1) << (bits - 1)) - 1
                              : (static_cast<__int128>(1) << bits) - 1;
    if (min <= lo && hi <= max) {
      t.name = std::string(t.isSigned ? "int" : "uint") + std::to_string(bits) +
               "_t";
      return t;
    }
  }
  t.name = t.isSigned ? "int64_t" : "uint64_t";
  return t;
}

class Types {
public:
  explicit Types(const Node &program) {
    for (const NodePtr &item : program.kids)
      if (item->kind == NodeKind::LetItem && !item->kids.empty() &&
          item->kids.back()->kind == NodeKind::TypeValue)
        aliases_[item->text] = item->kids.back().get();
  }

  bool scalar(const Node *t, CType &out, int depth = 0) const {
    if (!t || depth > 16)
      return false;
    if (t->kind == NodeKind::TypeValue && !t->kids.empty())
      return scalar(t->kids[0].get(), out, depth + 1);
    if (t->kind == NodeKind::RangeType && t->kids.size() == 2) {
      __int128 lo, hi;
      if (!literal(*t->kids[0], lo) || !literal(*t->kids[1], hi))
        return false;
      out = storage(lo, hi);
      return true;
    }
    if (t->kind != NodeKind::TypeName)
      return false;
    static const std::map<std::string, CType> builtins = {
        {"u8", {"uint8_t", false, false}},
        {"u16", {"uint16_t", false, false}},
        {"u32", {"uint32_t", false, false}},
        {"u64", {"uint64_t", false, false}},
        {"usize", {"uint64_t", false, false}},
        {"i8", {"int8_t", true, false}},
        {"i16", {"int16_t", true, false}},
        {"i32", {"int32_t", true, false}},
        {"i64", {"int64_t", true, false}},
        {"isize", {"int64_t", true, false}},
        {"bool", {"bool", false, true}}};
    auto b = builtins.find(t->text);
    if (b != builtins.end()) {
      out = b->second;
      return true;
    }
    auto a = aliases_.find(t->text);
    return a != aliases_.end() && scalar(a->second, out, depth + 1);
  }

private:
  std::map<std::string, const Node *> aliases_;
};

// `p = v` for each parameter p in a requires, after expansion: `eq p v`.
void pins(const Node &e, std::map<std::string, const Node *> &out) {
  if (e.kind == NodeKind::Apply && e.kids.size() == 3 &&
      e.kids[0]->kind == NodeKind::Name && e.kids[0]->text == "eq" &&
      e.kids[1]->kind == NodeKind::Name) {
    out.emplace(e.kids[1]->text, e.kids[2].get());
    return;
  }
  if (e.kind == NodeKind::Apply && !e.kids.empty() &&
      e.kids[0]->kind == NodeKind::Name && e.kids[0]->text == "and")
    for (size_t i = 1; i < e.kids.size(); ++i)
      pins(*e.kids[i], out);
}

// The C literal of a pinned input.
bool cLiteral(const Node &v, const CType &t, std::string &out) {
  if (t.isBool) {
    if (v.kind != NodeKind::BoolLit)
      return false;
    out = v.text == "true" ? "true" : "false";
    return true;
  }
  __int128 x;
  if (!literal(v, x))
    return false;
  if (t.isSigned && x == -(static_cast<__int128>(1) << 63))
    out = "(-9223372036854775807LL - 1)";
  else
    out = "(" + t.name + ")" + text128(x) + (t.isSigned ? "LL" : "ULL");
  return true;
}

const Node *externSymbol(const Node &fn) {
  if (fn.kids.empty())
    return nullptr;
  const Node &body = *fn.kids.back();
  if (body.kind == NodeKind::Apply && body.kids.size() == 2 &&
      body.kids[0]->kind == NodeKind::Name && body.kids[0]->text == "extern" &&
      body.kids[1]->kind == NodeKind::StringLit)
    return body.kids[1].get();
  return nullptr;
}

// An ensures after expansion, as a C expression. Integers are __int128,
// and arithmetic goes through the harness's checked helpers, so a contract
// read over unbounded integers gives the same answer in code unless a value
// leaves 128 bits, which the run reports as an overflow rather than a
// verdict. Booleans are C's. Returns false, with the reason, for anything
// with no meaning in code.
bool toC(const Node &e, const std::map<std::string, std::string> &vars,
         std::string &out, std::string &why) {
  switch (e.kind) {
  case NodeKind::IntLit: {
    __int128 v;
    if (!literal(e, v) || v > static_cast<__int128>(UINT64_MAX)) {
      why = "the literal " + e.text + " does not fit in 64 bits";
      return false;
    }
    out = "((__int128)" + text128(v) + "ULL)";
    return true;
  }
  case NodeKind::BoolLit:
    out = e.text == "true" ? "true" : "false";
    return true;
  case NodeKind::Name: {
    auto v = vars.find(e.text);
    if (v == vars.end()) {
      why = "it names '" + e.text + "', which a run case cannot evaluate";
      return false;
    }
    out = v->second;
    return true;
  }
  case NodeKind::Neg: {
    std::string a;
    if (e.kids.size() != 1 || !toC(*e.kids[0], vars, a, why))
      return false;
    out = "pia_sub((__int128)0, " + a + ")";
    return true;
  }
  case NodeKind::Apply: {
    if (e.kids.empty() || e.kids[0]->kind != NodeKind::Name)
      break;
    const std::string &f = e.kids[0]->text;
    std::vector<std::string> args;
    for (size_t i = 1; i < e.kids.size(); ++i) {
      std::string a;
      if (!toC(*e.kids[i], vars, a, why))
        return false;
      args.push_back(a);
    }
    static const std::map<std::string, std::string> binary = {
        {"and", "&&"}, {"or", "||"}, {"eq", "=="}, {"ne", "!="}, {"lt", "<"},
        {"le", "<="},  {"gt", ">"},  {"ge", ">="}, {"iff", "=="}};
    static const std::map<std::string, std::string> checked = {
        {"add", "pia_add"},
        {"sub", "pia_sub"},
        {"mul", "pia_mul"},
        {"div", "pia_div"},
        {"rem", "pia_rem"}};
    if (args.size() == 2) {
      auto b = binary.find(f);
      if (b != binary.end()) {
        out = "(" + args[0] + " " + b->second + " " + args[1] + ")";
        return true;
      }
      auto c = checked.find(f);
      if (c != checked.end()) {
        out = c->second + "(" + args[0] + ", " + args[1] + ")";
        return true;
      }
      if (f == "implies") {
        out = "(!(" + args[0] + ") || " + args[1] + ")";
        return true;
      }
    }
    if (args.size() == 1 && f == "not") {
      out = "(!" + args[0] + ")";
      return true;
    }
    if (args.size() == 1 && f == "neg") {
      out = "pia_sub((__int128)0, " + args[0] + ")";
      return true;
    }
    why = "it calls '" + f + "', which has no run-time check yet";
    return false;
  }
  default:
    break;
  }
  why = "a " + std::string(syntax::nodeKindName(e.kind)) +
        " has no run-time check yet";
  return false;
}

} // namespace

void applyTestItems(Node &program, bool testMode) {
  std::vector<NodePtr> kept;
  for (NodePtr &item : program.kids) {
    if (item->kind == NodeKind::FileAttr && item->text == "test") {
      if (testMode)
        for (NodePtr &k : item->kids)
          kept.push_back(std::move(k));
      continue;
    }
    kept.push_back(std::move(item));
  }
  program.kids = std::move(kept);
}

std::vector<RunCase> runCases(const Node &program, syntax::Diagnostics &diags) {
  std::map<std::string, const Node *> functions;
  for (const NodePtr &item : program.kids)
    if (item->kind == NodeKind::LetItem)
      functions[item->text] = item.get();
  Types types(program);
  std::vector<RunCase> cases;
  for (const NodePtr &item : program.kids) {
    Node *a = runAttribute(*item);
    if (!a)
      continue;
    RunCase c;
    c.loc = item->loc;
    c.function = a->kids[1]->text;
    __int128 k;
    if (!literal(*a->kids[2], k)) {
      diags.error(a->loc, "@case(run, f, k) needs the case's number");
      continue;
    }
    c.number = static_cast<int>(k);
    auto f = functions.find(c.function);
    const Node *sym = f == functions.end() ? nullptr : externSymbol(*f->second);
    if (!sym) {
      diags.error(a->loc, "a run case calls an extern, and '" + c.function +
                              "' is not one");
      continue;
    }
    c.symbol = sym->text.substr(1, sym->text.size() - 2);
    const Node &fn = *f->second;
    std::map<std::string, const Node *> pinned;
    const Node &contracts = *item->kids[2];
    for (const NodePtr &cl : contracts.kids)
      if (cl->kind == NodeKind::Requires && !cl->kids.empty())
        pins(*cl->kids[0], pinned);
    bool ok = true;
    for (const NodePtr &p : fn.kids[0]->kids) {
      CType t;
      if (!types.scalar(typeOf(*p), t)) {
        diags.error(a->loc, "case " + std::to_string(c.number) + " of '" +
                                c.function + "' cannot be run: the type of '" +
                                p->text +
                                "' is not an integer or a bool, which is all "
                                "a run case passes yet");
        ok = false;
        break;
      }
      auto v = pinned.find(p->text);
      std::string lit;
      if (v == pinned.end() || !cLiteral(*v->second, t, lit)) {
        diags.error(a->loc, "case " + std::to_string(c.number) + " of '" +
                                c.function + "' does not pin '" + p->text +
                                "' to a value");
        ok = false;
        break;
      }
      c.params.push_back(p->text);
      c.paramTypes.push_back(t);
      c.inputs.push_back(lit);
    }
    if (!ok)
      continue;
    const Node *ret = nullptr;
    if (fn.kids.size() > 1 && fn.kids[1]->kind == NodeKind::RetAnnot &&
        !fn.kids[1]->kids.empty() &&
        fn.kids[1]->kids[0]->kind == NodeKind::Annot &&
        fn.kids[1]->kids[0]->kids.size() >= 2)
      ret = fn.kids[1]->kids[0]->kids[1].get();
    if (!types.scalar(ret, c.result)) {
      diags.error(a->loc, "case " + std::to_string(c.number) + " of '" +
                              c.function +
                              "' cannot be run: its result is not an integer "
                              "or a bool, which is all a run case reads yet");
      continue;
    }
    // The ensures, with f's parameters and its result (the lemma's last
    // parameter) as the harness's locals.
    std::map<std::string, std::string> vars;
    for (const std::string &p : c.params)
      vars[p] = "((__int128)v_" + p + ")";
    const Node &lps = *item->kids[0];
    if (!lps.kids.empty())
      vars[lps.kids.back()->text] = "((__int128)v_result)";
    std::vector<std::string> clauses;
    for (const NodePtr &cl : contracts.kids) {
      if (cl->kind != NodeKind::Ensures || cl->kids.empty())
        continue;
      std::string e;
      if (!toC(*cl->kids[0], vars, e, c.unrunnable))
        break;
      clauses.push_back(e);
    }
    if (c.unrunnable.empty()) {
      c.check = clauses.empty() ? "true" : clauses[0];
      for (size_t i = 1; i < clauses.size(); ++i)
        c.check = "(" + c.check + " && " + clauses[i] + ")";
    }
    cases.push_back(std::move(c));
  }
  return cases;
}

size_t dropRunCases(Node &program) {
  size_t before = program.kids.size();
  std::vector<NodePtr> kept;
  for (NodePtr &item : program.kids)
    if (!runAttribute(*item))
      kept.push_back(std::move(item));
  program.kids = std::move(kept);
  return before - program.kids.size();
}

std::string harness(const std::vector<RunCase> &cases) {
  std::ostringstream os;
  os << "/* Generated by piac --test (ADR 0093): calls each run case's\n"
        "   extern, checks its ensures over 128-bit integers, and prints\n"
        "   `f k pass|fail|overflow result`. */\n"
        "#include <stdbool.h>\n#include <stdint.h>\n#include <stdio.h>\n\n"
        "static bool pia_ovf;\n"
        "static __int128 pia_add(__int128 a, __int128 b) {\n"
        "  __int128 r; if (__builtin_add_overflow(a, b, &r)) pia_ovf = true;\n"
        "  return r;\n}\n"
        "static __int128 pia_sub(__int128 a, __int128 b) {\n"
        "  __int128 r; if (__builtin_sub_overflow(a, b, &r)) pia_ovf = true;\n"
        "  return r;\n}\n"
        "static __int128 pia_mul(__int128 a, __int128 b) {\n"
        "  __int128 r; if (__builtin_mul_overflow(a, b, &r)) pia_ovf = true;\n"
        "  return r;\n}\n"
        "/* Pia's / and % on contracts are SMT's: zero when b is zero is not\n"
        "   a value a run can trust, so it is an overflow here. */\n"
        "static __int128 pia_div(__int128 a, __int128 b) {\n"
        "  if (b == 0) { pia_ovf = true; return 0; }\n  return a / b;\n}\n"
        "static __int128 pia_rem(__int128 a, __int128 b) {\n"
        "  if (b == 0) { pia_ovf = true; return 0; }\n  return a % b;\n}\n\n";
  std::map<std::string, bool> declared;
  for (const RunCase &c : cases) {
    if (!c.unrunnable.empty() || declared[c.symbol])
      continue;
    declared[c.symbol] = true;
    os << c.result.name << " " << c.symbol << "(";
    for (size_t i = 0; i < c.paramTypes.size(); ++i)
      os << (i ? ", " : "") << c.paramTypes[i].name;
    if (c.paramTypes.empty())
      os << "void";
    os << ");\n";
  }
  os << "\nint main(void) {\n";
  for (const RunCase &c : cases) {
    if (!c.unrunnable.empty())
      continue;
    os << "  {\n";
    for (size_t i = 0; i < c.params.size(); ++i)
      os << "    " << c.paramTypes[i].name << " v_" << c.params[i] << " = "
         << c.inputs[i] << ";\n";
    os << "    " << c.result.name << " v_result = " << c.symbol << "(";
    for (size_t i = 0; i < c.params.size(); ++i)
      os << (i ? ", " : "") << "v_" << c.params[i];
    os << ");\n    pia_ovf = false;\n    bool ok = " << c.check << ";\n";
    os << "    printf(\"" << c.function << " " << c.number << " %s "
       << (c.result.isSigned ? "%lld" : "%llu")
       << "\\n\", pia_ovf ? \"overflow\" : ok ? \"pass\" : \"fail\", ("
       << (c.result.isSigned ? "long long" : "unsigned long long")
       << ")v_result);\n    fflush(stdout);\n  }\n";
  }
  os << "  return 0;\n}\n";
  return os.str();
}

size_t readVerdicts(std::vector<RunCase> &cases, const std::string &output) {
  std::map<std::pair<std::string, int>, std::pair<std::string, std::string>>
      seen;
  std::istringstream in(output);
  std::string f, verdict, value;
  int k;
  while (in >> f >> k >> verdict >> value)
    seen[{f, k}] = {verdict, value};
  size_t missing = 0;
  for (RunCase &c : cases) {
    if (!c.unrunnable.empty())
      continue;
    auto v = seen.find({c.function, c.number});
    if (v == seen.end()) {
      ++missing;
      continue;
    }
    c.verdict = v->second.first;
    c.observed = v->second.second;
    if (c.result.isBool)
      c.observed = c.observed == "0" ? "false" : "true";
  }
  return missing;
}

std::string describe(const RunCase &c) {
  std::string s;
  for (size_t i = 0; i < c.params.size(); ++i) {
    std::string v = c.inputs[i];
    // Show the value, not its C spelling.
    if (!v.empty() && v[0] == '(') {
      size_t close = v.find(')');
      v = v.substr(close + 1);
      while (!v.empty() && (v.back() == 'L' || v.back() == 'U'))
        v.pop_back();
    }
    s += (i ? ", " : "") + c.params[i] + " = " + v;
  }
  return s.empty() ? "no inputs" : s;
}

} // namespace pia::testmode
