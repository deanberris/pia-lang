#include "comptime/Comptime.h"

#include <array>
#include <chrono>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <vector>

#include "codegen/Codegen.h"
#include "codegen/Lowerings.h"
#include "comptime/Jit.h"
#include "dialect/PiaDialect.h"
#include "irgen/IRGen.h"
#include "meta/Pure.h"
#include "mlir/Dialect/Func/IR/FuncOps.h"
#include "mlir/IR/Diagnostics.h"
#include "mlir/IR/MLIRContext.h"
#include "syntax/Interfaces.h"
#include "llvm/Support/Error.h"

namespace pia::comptime {

using meta::Interpreter;
using meta::MetaError;
using meta::MetaInt;
using meta::ValuePtr;
using syntax::Node;
using syntax::NodeKind;
using syntax::NodePtr;
using K = meta::Value::Kind;

namespace {

uint64_t nowNs() {
  return static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
}

MetaInt toMeta(const llvm::APInt &a) {
  llvm::APInt w = a.sextOrTrunc(128);
  const uint64_t *words = w.getRawData();
  return static_cast<MetaInt>((static_cast<unsigned __int128>(words[1]) << 64) |
                              words[0]);
}

// A value that crosses between a metaprogram and compiled code: an integer
// of a range, stored in `bytes` bytes, or a bool.
struct Crossing {
  bool isBool = false;
  MetaInt lo = 0, hi = 0;
  unsigned bytes = 0;
  bool isSigned = false;

  std::string spelling() const {
    if (isBool)
      return "bool";
    for (unsigned bits : {8u, 16u, 32u, 64u}) {
      MetaInt top = (MetaInt(1) << bits) - 1, half = MetaInt(1) << (bits - 1);
      if (lo == 0 && hi == top)
        return "u" + std::to_string(bits);
      if (lo == -half && hi == half - 1)
        return "i" + std::to_string(bits);
    }
    return "int{" + meta::decimal(lo) + ".." + meta::decimal(hi) + "}";
  }
};

std::optional<Crossing> crossingOf(mlir::Type t) {
  Crossing c;
  if (t.isInteger(1)) {
    c.isBool = true;
    c.bytes = 1;
    return c;
  }
  if (auto it = mlir::dyn_cast<IntType>(t)) {
    c.lo = toMeta(it.getLo());
    c.hi = toMeta(it.getHi());
    c.bytes = it.getStorageWidth() / 8;
    c.isSigned = it.isSigned();
    return c;
  }
  return std::nullopt;
}

std::string typeText(mlir::Type t) {
  std::string s;
  llvm::raw_string_ostream os(s);
  t.print(os);
  return s;
}

const Node &bodyOf(const Node &item) { return *item.kids[3]; }

bool isImported(const Node &item) {
  return item.flags.find("import") != std::string::npos;
}

bool isLemma(const Node &item) {
  return item.flags.find("lemma") != std::string::npos;
}

bool isExtern(const Node &item) {
  const Node &b = bodyOf(item);
  return b.kind == NodeKind::Apply && !b.kids.empty() &&
         b.kids[0]->kind == NodeKind::Name && b.kids[0]->text == "extern";
}

void visit(const Node &n, const std::function<void(const Node &)> &f) {
  f(n);
  for (const NodePtr &k : n.kids)
    visit(*k, f);
}

// What one compiled root reaches, and what it needs before a call.
struct Callee {
  std::string symbol; // the function's C entry point
  std::vector<std::string> params;
  std::vector<Crossing> paramTypes;
  Crossing result;
  // The function as expanded, whose contracts are checked at each call.
  NodePtr item;
  // `costs iterations` and `costs calls`, when stated.
  const Node *iterations = nullptr;
  const Node *calls = nullptr;
  // The calls it makes when nothing it reaches loops or recurses, so its
  // cost needs no clause.
  std::optional<uint64_t> staticCalls;
};

struct Compiled {
  std::unique_ptr<mlir::MLIRContext> ctx;
  std::unique_ptr<mlir::ExecutionEngine> engine;
  Callee callee;
};

class Host {
public:
  explicit Host(Options options) : options_(std::move(options)) {
    options_.meta.comptime = {};
    options_.meta.stats = nullptr;
    options_.verify.only.clear();
  }

  ValuePtr call(Interpreter &in, const Node &fn,
                const std::vector<ValuePtr> &args, uint64_t &compileNs) {
    const std::string &name = fn.text;
    auto found = compiled_.find(name);
    if (found == compiled_.end()) {
      if (building_.count(name))
        throw MetaError{in.site(), "'" + name +
                                       "' is called at compile time while "
                                       "it is being compiled"};
      building_.insert(name);
      uint64_t start = nowNs();
      std::string error;
      std::unique_ptr<Compiled> c = build(in, name, error);
      compileNs += nowNs() - start;
      building_.erase(name);
      if (!c)
        throw MetaError{in.site(), error};
      found = compiled_.emplace(name, std::move(c)).first;
    }
    return run(in, *found->second, args, compileNs);
  }

private:
  // The ordinary function `name` of the current pass, or null.
  static const Node *itemNamed(const Interpreter &in, const std::string &name) {
    for (const Node *item : in.listing())
      if (item->kind == NodeKind::LetItem && item->text == name &&
          item->flags.find("meta") == std::string::npos)
        return item;
    return nullptr;
  }

  ValuePtr run(Interpreter &in, Compiled &c, const std::vector<ValuePtr> &args,
               uint64_t &compileNs) {
    const Callee &f = c.callee;
    const std::string &name = f.item->text;
    std::map<std::string, ValuePtr> vars;
    for (size_t i = 0; i < args.size(); ++i) {
      const Crossing &t = f.paramTypes[i];
      const ValuePtr &a = args[i];
      bool fits = t.isBool ? a->kind == K::Bool
                           : a->kind == K::Int && a->i >= t.lo && a->i <= t.hi;
      if (!fits)
        throw MetaError{in.site(), "'" + name + "' takes " + f.params[i] +
                                       " : " + t.spelling() + ", which " +
                                       describe(a) + " is not"};
      vars[f.params[i]] = a;
    }

    // A call inside a contract runs compiled too.
    meta::PureCall nested = [&](const std::string &callee,
                                const std::vector<ValuePtr> &xs) {
      const Node *item = itemNamed(in, callee);
      if (!item || !Interpreter::isOrdinaryFunction(*item))
        throw meta::PureUnknown{"it calls '" + callee +
                                "', which is not an ordinary function of "
                                "the program"};
      if (xs.size() != item->kids[0]->kids.size())
        throw meta::PureUnknown{"it calls '" + callee + "' partially"};
      return call(in, *item, xs, compileNs);
    };
    auto pure = [&](const Node &e, const std::string &what) {
      try {
        return meta::evalPure(e, vars, nested);
      } catch (const meta::PureUnknown &u) {
        throw MetaError{in.site(),
                        what + " of '" + name +
                            "' has no value at compile time: " + u.why};
      }
    };

    for (const NodePtr &k : f.item->kids[2]->kids) {
      if (k->kind != NodeKind::Requires)
        continue;
      ValuePtr holds = pure(*k->kids[0], "the precondition");
      if (holds->kind != K::Bool || !holds->b)
        throw MetaError{in.site(),
                        "'" + name + "' is called with " + listArgs(f, args) +
                            ", where its precondition at line " +
                            std::to_string(k->loc.line) + " does not hold"};
    }

    // The bound is charged before anything runs, so a call that could
    // exceed the budget fails here, with the bound (ADR 0097, section 2).
    uint64_t cost = 1;
    auto addBound = [&](const Node *bound, const std::string &counter) {
      ValuePtr v = pure(*bound, "the bound 'costs " + counter + "'");
      if (v->kind != K::Int || v->i < 0)
        throw MetaError{in.site(), "the bound 'costs " + counter + "' of '" +
                                       name + "' is not a count"};
      if (v->i > static_cast<MetaInt>(Interpreter::kStepBudget))
        cost += Interpreter::kStepBudget + 1;
      else
        cost += static_cast<uint64_t>(v->i);
    };
    if (f.iterations)
      addBound(f.iterations, "iterations");
    if (f.calls)
      addBound(f.calls, "calls");
    else if (f.staticCalls)
      cost += *f.staticCalls;
    in.charge(cost, "the call of '" + name + "' at " + listArgs(f, args) +
                        ", by its cost bound,");

    // Each argument in its own 16 bytes, as its storage type in memory
    // (little endian, as on every target Pia has), then the result's.
    std::vector<std::array<unsigned char, 16>> slots(args.size() + 1);
    std::vector<void *> packed;
    for (size_t i = 0; i < args.size(); ++i) {
      slots[i].fill(0);
      if (f.paramTypes[i].isBool) {
        slots[i][0] = args[i]->b ? 1 : 0;
      } else {
        MetaInt v = args[i]->i;
        std::memcpy(slots[i].data(), &v, f.paramTypes[i].bytes);
      }
      packed.push_back(slots[i].data());
    }
    slots.back().fill(0);
    packed.push_back(slots.back().data());
    if (llvm::Error e = c.engine->invokePacked(f.symbol, packed))
      throw MetaError{in.site(),
                      "cannot call '" + name +
                          "' at compile time: " + llvm::toString(std::move(e))};
    const unsigned char *r = slots.back().data();
    if (f.result.isBool)
      return Interpreter::boolValue((r[0] & 1) != 0);
    uint64_t u = 0;
    std::memcpy(&u, r, f.result.bytes);
    unsigned bits = f.result.bytes * 8;
    MetaInt v;
    if (f.result.isSigned)
      v = bits == 64 ? static_cast<int64_t>(u)
                     : static_cast<int64_t>(u << (64 - bits)) >> (64 - bits);
    else
      v = static_cast<MetaInt>(u);
    return Interpreter::intValue(v);
  }

  static std::string describe(const ValuePtr &v) {
    if (v->kind == K::Int)
      return meta::decimal(v->i);
    if (v->kind == K::Bool)
      return v->b ? "true" : "false";
    return std::string("a ") + Interpreter::kindName(v->kind);
  }

  static std::string listArgs(const Callee &f,
                              const std::vector<ValuePtr> &args) {
    std::string s;
    for (size_t i = 0; i < args.size(); ++i)
      s += (i ? ", " : "") + f.params[i] + " = " + describe(args[i]);
    return s;
  }

  // Compiles `root` and what it reaches, or says why it cannot be called
  // at compile time.
  std::unique_ptr<Compiled> build(const Interpreter &in,
                                  const std::string &root, std::string &error) {
    auto fail = [&](std::string why) {
      error = std::move(why);
      return nullptr;
    };
    std::map<std::string, const Node *> lets;
    for (const Node *item : in.listing())
      if (item->kind == NodeKind::LetItem)
        lets.emplace(item->text, item);

    // Everything the root's code and contracts name, transitively: the
    // functions, constants, spec functions and lemmas its proof needs.
    std::set<std::string> keep;
    std::vector<std::string> work = {root};
    while (!work.empty()) {
      std::string n = work.back();
      work.pop_back();
      if (!keep.insert(n).second)
        continue;
      auto it = lets.find(n);
      if (it == lets.end())
        continue;
      visit(*it->second, [&](const Node &x) {
        if (x.kind == NodeKind::Name && lets.count(x.text) &&
            !keep.count(x.text))
          work.push_back(x.text);
      });
    }

    // The program without its expansions, and with only the `let`s the
    // root needs, expanded and generated on its own.
    auto program = syntax::makeNode(NodeKind::Program, in.site());
    for (const Node *item : in.listing()) {
      if (item->kind == NodeKind::ExprItem ||
          (item->kind == NodeKind::Theory && item->flags == "call"))
        continue;
      if (item->kind == NodeKind::LetItem &&
          item->flags.find("meta") == std::string::npos &&
          !keep.count(item->text))
        continue;
      program->add(syntax::clone(*item));
    }
    syntax::Diagnostics diags;
    meta::expand(*program, diags, options_.meta);
    if (!diags.hasErrors())
      syntax::inheritInterfaceContracts(*program, diags);
    if (diags.hasErrors())
      return fail(firstError(root, diags));

    // The code it runs: its body's calls, transitively, not its contracts'
    // and not a lemma's, which is a fact and compiles to nothing.
    std::map<std::string, const Node *> expanded;
    for (const NodePtr &item : program->kids)
      if (item->kind == NodeKind::LetItem)
        expanded.emplace(item->text, item.get());
    auto rootItem = expanded.find(root);
    if (rootItem == expanded.end())
      return fail("'" + root + "' is not a function of the program");
    std::map<std::string, std::set<std::string>> callsOf;
    std::vector<std::string> code;
    std::set<std::string> seen;
    work = {root};
    while (!work.empty()) {
      std::string n = work.back();
      work.pop_back();
      if (!seen.insert(n).second)
        continue;
      code.push_back(n);
      const Node &item = *expanded.at(n);
      if (isImported(item))
        return fail(reaches(root, n,
                            "imported: a compile-time call reaches only "
                            "functions defined in the program so far (ADR "
                            "0097, step 3 adds imported library code)"));
      if (isExtern(item))
        return fail(reaches(root, n,
                            "an extern, and a compile-time call runs only "
                            "proved code (ADR 0097)"));
      std::string bad;
      visit(bodyOf(item), [&](const Node &x) {
        if (x.kind == NodeKind::Assume && bad.empty())
          bad = "an 'assume' at line " + std::to_string(x.loc.line);
        if (x.kind == NodeKind::Apply && x.kids[0]->kind == NodeKind::Name) {
          auto callee = expanded.find(x.kids[0]->text);
          if (callee != expanded.end() && !isLemma(*callee->second) &&
              Interpreter::isOrdinaryFunction(*callee->second)) {
            callsOf[n].insert(callee->first);
            work.push_back(callee->first);
          }
        }
      });
      if (!bad.empty())
        return fail(reaches(root, n,
                            "trusted: it has " + bad +
                                ", and a compile-time call runs only proved "
                                "code (ADR 0097)"));
    }

    // Loops and recursion need a stated bound; otherwise the bound is the
    // number of calls, each counted once along every path.
    std::string loopIn, recursive;
    for (const std::string &n : code) {
      visit(bodyOf(*expanded.at(n)), [&](const Node &x) {
        if (loopIn.empty() &&
            (x.kind == NodeKind::For || x.kind == NodeKind::While ||
             x.kind == NodeKind::Spread))
          loopIn = n;
      });
      if (recursive.empty() && onCycle(n, callsOf))
        recursive = n;
    }
    Callee f;
    for (const NodePtr &k : rootItem->second->kids[2]->kids)
      if (k->kind == NodeKind::Costs) {
        if (k->text == "iterations")
          f.iterations = k->kids[0].get();
        if (k->text == "calls")
          f.calls = k->kids[0].get();
      }
    bool anyCall = false;
    for (const auto &[n, cs] : callsOf)
      anyCall |= !cs.empty();
    if (!loopIn.empty() && !f.iterations)
      return fail(needsBound(root, loopIn, "loops", "iterations"));
    if (!recursive.empty() && !f.calls)
      return fail(needsBound(root, recursive, "recurses", "calls"));
    if (!loopIn.empty() && anyCall && !f.calls)
      return fail(needsBound(root, loopIn, "loops and calls", "calls"));
    if (loopIn.empty() && recursive.empty()) {
      std::map<std::string, uint64_t> memo;
      std::function<uint64_t(const std::string &)> count =
          [&](const std::string &n) -> uint64_t {
        auto m = memo.find(n);
        if (m != memo.end())
          return m->second;
        uint64_t total = 0;
        visit(bodyOf(*expanded.at(n)), [&](const Node &x) {
          if (x.kind == NodeKind::Apply && x.kids[0]->kind == NodeKind::Name &&
              callsOf[n].count(x.kids[0]->text))
            total += 1 + count(x.kids[0]->text);
        });
        return memo[n] = total;
      };
      f.staticCalls = count(root);
    }

    auto c = std::make_unique<Compiled>();
    c->ctx = std::make_unique<mlir::MLIRContext>();
    irgen::loadDialects(*c->ctx);
    codegen::loadDialects(*c->ctx);
    std::string mlirError;
    mlir::ScopedDiagnosticHandler quiet(c->ctx.get(), [&](mlir::Diagnostic &d) {
      if (mlirError.empty())
        mlirError = d.str();
      return mlir::success();
    });
    irgen::Options io;
    io.source = options_.source;
    io.embeds = options_.meta.embeds;
    std::vector<syntax::EmbeddedBlob> embeds;
    io.resolvedEmbeds = &embeds;
    mlir::OwningOpRef<mlir::ModuleOp> module =
        irgen::generate(*program, options_.file, *c->ctx, diags, io);
    if (diags.hasErrors())
      return fail(firstError(root, diags));
    if (!module)
      return fail("'" + root +
                  "' cannot be compiled at compile time: " + mlirError);

    // Its signature, before codegen turns it into machine types.
    auto func = module->lookupSymbol<mlir::func::FuncOp>(root);
    if (!func)
      return fail("'" + root +
                  "' is generic or overloaded, and a "
                  "compile-time call takes a function of one signature");
    f.symbol = root;
    mlir::FunctionType ft = func.getFunctionType();
    const Node &params = *rootItem->second->kids[0];
    for (size_t i = 0; i < ft.getNumInputs(); ++i) {
      std::optional<Crossing> t = crossingOf(ft.getInput(i));
      std::string pname =
          i < params.kids.size() ? params.kids[i]->text : std::to_string(i);
      if (!t)
        return fail("'" + root + "' takes " + pname + " : " +
                    typeText(ft.getInput(i)) +
                    ", and only integers and bool cross between a "
                    "metaprogram and compiled code so far (ADR 0097, step 3 "
                    "adds slices, arrays and records)");
      f.params.push_back(pname);
      f.paramTypes.push_back(*t);
    }
    std::optional<Crossing> result =
        ft.getNumResults() == 1 ? crossingOf(ft.getResult(0)) : std::nullopt;
    if (!result)
      return fail("'" + root + "' returns " +
                  (ft.getNumResults() == 1 ? typeText(ft.getResult(0))
                                           : std::string("unit")) +
                  ", and only integers and bool cross between compiled code "
                  "and a metaprogram so far (ADR 0097, step 3 adds slices, "
                  "arrays and records)");
    f.result = *result;

    // Proved first: every goal of what it reaches.
    verify::Options vo = options_.verify;
    if (mlir::failed(verify::resolveOverloads(*module, vo)))
      return fail("'" + root +
                  "' cannot be compiled at compile time: " + mlirError);
    for (const verify::Outcome &o : verify::verifyModule(*module, vo)) {
      if (o.status == verify::Status::Proved)
        continue;
      return fail(reaches(
          root, o.function,
          std::string(o.status == verify::Status::Failed
                          ? "not proved"
                          : "not proved (skipped)") +
              ": " + o.where + ": " + o.claim +
              "; a compile-time call runs only proved code (ADR 0097)"));
    }

    // The proved Pia bodies run, never a lowering's MLIR.
    codegen::eraseContracts(*module);
    if (mlir::failed(codegen::lowerToCore(*module)) ||
        mlir::failed(codegen::applyLowerings(*module, /*enabled=*/false)) ||
        mlir::failed(codegen::lowerToLLVM(*module)))
      return fail("'" + root +
                  "' cannot be compiled at compile time: " + mlirError);
    std::string jitError;
    c->engine = hostEngine(*module, std::move(embeds), jitError);
    if (!c->engine)
      return fail("'" + root +
                  "' cannot be compiled at compile time: " + jitError);
    // ORC compiles on the first lookup; do it now, so the time counts as
    // compiling.
    if (llvm::Expected<void (*)(void **)> fn = c->engine->lookupPacked(root);
        !fn)
      return fail("'" + root + "' cannot be compiled at compile time: " +
                  llvm::toString(fn.takeError()));
    f.item = syntax::clone(*rootItem->second);
    // The bounds point into the clone.
    f.iterations = f.calls = nullptr;
    for (const NodePtr &k : f.item->kids[2]->kids)
      if (k->kind == NodeKind::Costs) {
        if (k->text == "iterations")
          f.iterations = k->kids[0].get();
        if (k->text == "calls")
          f.calls = k->kids[0].get();
      }
    c->callee = std::move(f);
    return c;
  }

  static bool onCycle(const std::string &n,
                      std::map<std::string, std::set<std::string>> &callsOf) {
    std::set<std::string> seen;
    std::vector<std::string> work(callsOf[n].begin(), callsOf[n].end());
    while (!work.empty()) {
      std::string m = work.back();
      work.pop_back();
      if (m == n)
        return true;
      if (!seen.insert(m).second)
        continue;
      for (const std::string &k : callsOf[m])
        work.push_back(k);
    }
    return false;
  }

  // "'f' is called at compile time, but it is <what>", or "but it reaches
  // 'g', which is <what>".
  static std::string reaches(const std::string &root, const std::string &n,
                             const std::string &what) {
    return "'" + root + "' is called at compile time, but " +
           (n == root ? "it is " : "it reaches '" + n + "', which is ") + what;
  }

  static std::string needsBound(const std::string &root, const std::string &n,
                                const std::string &what,
                                const std::string &counter) {
    return "'" + root + "' is called at compile time, and " +
           (n == root ? "it " : "'" + n + "', which it reaches, ") + what +
           ", so it needs a proved bound 'costs " + counter +
           " <= e' to be charged to the expansion's step budget before it "
           "runs (ADR 0097, section 2)";
  }

  static std::string firstError(const std::string &root,
                                const syntax::Diagnostics &diags) {
    const syntax::Diagnostic &d = diags.errors()[0];
    return "'" + root + "' cannot be compiled at compile time: line " +
           std::to_string(d.loc.line) + ": " + d.message;
  }

  Options options_;
  std::map<std::string, std::unique_ptr<Compiled>> compiled_;
  std::set<std::string> building_;
};

} // namespace

meta::ComptimeHost makeHost(Options options) {
  auto host = std::make_shared<Host>(std::move(options));
  meta::ComptimeHost h;
  h.call = [host](Interpreter &in, const Node &fn,
                  const std::vector<ValuePtr> &args, uint64_t &compileNs) {
    return host->call(in, fn, args, compileNs);
  };
  return h;
}

} // namespace pia::comptime
