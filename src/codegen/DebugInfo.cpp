#include "codegen/DebugInfo.h"

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "dialect/PiaDialect.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/Dialect/LLVMIR/Transforms/Passes.h"
#include "mlir/IR/Builders.h"
#include "mlir/IR/BuiltinAttributes.h"
#include "mlir/IR/Location.h"
#include "mlir/Pass/PassManager.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/BinaryFormat/Dwarf.h"
#include "llvm/IR/DebugInfoMetadata.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/IR/Module.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Path.h"
#include "llvm/TargetParser/Triple.h"

namespace pia::codegen {

namespace {

// A function's Pia name from its symbol. A public function's body is
// `__pia_f`, or `__pia$M$f` in a module, whose C entry point has the source
// name (codegen.md, "C ABI", and abi.md).
llvm::StringRef piaName(llvm::StringRef symbol) {
  llvm::StringRef name = symbol;
  if (name.consume_front("__pia$")) {
    auto [module, function] = name.rsplit('$');
    return function.empty() ? module : function;
  }
  name.consume_front("__pia_");
  return name;
}

// The file and line a location names, looking through the wrappers
// lowering puts around IRGen's FileLineColLoc.
mlir::FileLineColLoc fileLoc(mlir::Location loc) {
  if (auto f = mlir::dyn_cast<mlir::FileLineColLoc>(loc))
    return f;
  if (auto n = mlir::dyn_cast<mlir::NameLoc>(loc))
    return fileLoc(n.getChildLoc());
  if (auto o = mlir::dyn_cast<mlir::OpaqueLoc>(loc))
    return fileLoc(o.getFallbackLocation());
  if (auto c = mlir::dyn_cast<mlir::CallSiteLoc>(loc))
    return fileLoc(c.getCaller());
  if (auto fused = mlir::dyn_cast<mlir::FusedLoc>(loc))
    for (mlir::Location l : fused.getLocations())
      if (mlir::FileLineColLoc f = fileLoc(l))
        return f;
  return {};
}

// A DWARF file as clang writes one: the path piac was given, relative to
// the directory it ran in. A debugger finds the source from the two.
mlir::LLVM::DIFileAttr diFile(mlir::MLIRContext *ctx, llvm::StringRef path) {
  llvm::SmallString<256> cwd;
  if (llvm::sys::path::is_absolute(path) || llvm::sys::fs::current_path(cwd))
    cwd.clear();
  return mlir::LLVM::DIFileAttr::get(ctx, path, cwd);
}

// The name IRGen gave a local's value (`debugName` in IRGen.cpp), and the
// metadata beside it: its Pia type and the type's text.
struct Local {
  mlir::NameLoc name;
  mlir::DictionaryAttr meta;
};

std::optional<Local> localOf(mlir::Location loc) {
  std::optional<Local> out;
  loc->walk([&](mlir::Location l) {
    auto n = mlir::dyn_cast<mlir::NameLoc>(l);
    if (!n)
      return mlir::WalkResult::advance();
    out = Local{n, {}};
    if (auto f = mlir::dyn_cast<mlir::FusedLoc>(n.getChildLoc()))
      out->meta = mlir::dyn_cast_or_null<mlir::DictionaryAttr>(f.getMetadata());
    return mlir::WalkResult::interrupt();
  });
  return out;
}

// A DWARF base type for a value of LLVM type `t`, named for its Pia type
// where IRGen recorded one: `int{0..99}` is an unsigned 8-bit integer
// named `int{0..99}`. Null for what is not a scalar yet (#658, step 3).
mlir::LLVM::DITypeAttr baseType(mlir::Type t, mlir::DictionaryAttr meta) {
  mlir::MLIRContext *ctx = t.getContext();
  std::string name;
  mlir::Type pia;
  if (meta) {
    if (auto n = meta.getAs<mlir::StringAttr>("name"))
      name = n.str();
    if (auto ty = meta.getAs<mlir::TypeAttr>("type"))
      pia = ty.getValue();
  }
  // A value lowering split out of an aggregate, such as a slice's length,
  // is not the local itself; step 3 of #658 describes aggregates whole.
  if (pia && !mlir::isa<pia::IntType, mlir::IntegerType, mlir::FloatType>(pia))
    return {};
  unsigned encoding = 0;
  uint64_t bits = 0;
  if (auto i = mlir::dyn_cast<mlir::IntegerType>(t)) {
    bits = i.getWidth();
    if (bits == 1)
      encoding = llvm::dwarf::DW_ATE_boolean;
    else if (auto range = mlir::dyn_cast_or_null<pia::IntType>(pia))
      encoding = range.isSigned() ? llvm::dwarf::DW_ATE_signed
                                  : llvm::dwarf::DW_ATE_unsigned;
    else
      encoding = llvm::dwarf::DW_ATE_signed;
    if (name.empty())
      name = bits == 1 ? "bool" : "i" + std::to_string(bits);
  } else if (auto f = mlir::dyn_cast<mlir::FloatType>(t)) {
    bits = f.getWidth();
    encoding = llvm::dwarf::DW_ATE_float;
    if (name.empty())
      name = "f" + std::to_string(bits);
  } else {
    return {};
  }
  // A DWARF boolean is a byte, as C's `bool` is.
  uint64_t size = bits == 1 ? 8 : bits;
  return mlir::LLVM::DIBasicTypeAttr::get(ctx, llvm::dwarf::DW_TAG_base_type,
                                          mlir::StringAttr::get(ctx, name),
                                          size, encoding);
}

// Describes each local and parameter IRGen named to the debugger. A
// variable is its name and Pia type within the function: Pia has no
// shadowing, so the name is unique while it is in scope, and each
// assignment of a `mutable` local is one more value of it.
//
// Optimised, each value gets an `llvm.intr.dbg.value` after the op that
// computes it, or at the top of the block whose argument carries it. Debug
// records are no uses to LLVM, so they change no code, and they are added
// after every MLIR pass for the same reason. At -O0, as clang does, each
// variable has a stack slot that every value of it is stored to, described
// by `llvm.intr.dbg.declare`, so it can be read anywhere in its function.
void addVariables(mlir::LLVM::LLVMFuncOp f, mlir::LLVM::DISubprogramAttr sub,
                  mlir::LLVM::DIFileAttr file, bool optimised) {
  mlir::MLIRContext *ctx = f.getContext();
  struct Def {
    mlir::Value value;
    mlir::Location at;
    mlir::Operation *after; // null for a block argument
  };
  struct Var {
    Local local;
    mlir::LLVM::DITypeAttr type;
    mlir::Type llvmType;
    unsigned line = 0, arg = 0;
    mlir::LLVM::DIFileAttr file;
    std::vector<Def> defs;
  };
  std::vector<Var> vars;
  std::map<std::pair<std::string, const void *>, size_t> byKey;
  auto add = [&](const Local &local, mlir::Value v, mlir::Location at,
                 mlir::Operation *after, unsigned arg) {
    mlir::LLVM::DITypeAttr type = baseType(v.getType(), local.meta);
    if (!type)
      return;
    auto key =
        std::make_pair(local.name.getName().str(), type.getAsOpaquePointer());
    auto [it, fresh] = byKey.emplace(key, vars.size());
    if (fresh)
      vars.push_back({local, type, v.getType(), 0, 0, file, {}});
    Var &var = vars[it->second];
    var.defs.push_back({v, at, after});
    var.arg = std::max(var.arg, arg);
    // The variable is declared where its first value is.
    if (mlir::FileLineColLoc where = fileLoc(at))
      if (var.line == 0 || where.getLine() < var.line) {
        var.line = where.getLine();
        var.file = diFile(ctx, where.getFilename().getValue());
      }
  };
  for (mlir::Block &block : f.getBody()) {
    for (mlir::BlockArgument a : block.getArguments())
      if (std::optional<Local> local = localOf(a.getLoc()))
        add(*local, a, a.getLoc(), nullptr,
            block.isEntryBlock() ? a.getArgNumber() + 1 : 0);
    // Lowering one Pia op may make several LLVM ops with its location; the
    // last of them in the block computes the value.
    llvm::MapVector<mlir::Location, mlir::Operation *> last;
    for (mlir::Operation &op : block)
      if (op.getNumResults() == 1 && localOf(op.getLoc()))
        last[op.getLoc()] = &op;
    for (auto &[loc, op] : last)
      add(*localOf(loc), op->getResult(0), loc, op, 0);
  }
  if (vars.empty())
    return;

  // A spread's body runs as a coroutine of MLIR's async runtime, whose
  // frame LLVM lays out when it splits it; a slot there is not the
  // variable's home, so a coroutine's values are described as they are.
  bool coroutine = false;
  if (auto passthrough = f.getPassthrough())
    for (mlir::Attribute a : *passthrough)
      if (auto s = mlir::dyn_cast<mlir::StringAttr>(a);
          s && s.getValue() == "presplitcoroutine")
        coroutine = true;
  mlir::OpBuilder b(ctx);
  mlir::Block &entry = f.getBody().front();
  mlir::Value one;
  // The slots and the parameters' stores are the function's prologue. They
  // have no line, as clang's have none, so LLVM puts `prologue_end` after
  // them, and a debugger that stops on the function, after its prologue,
  // finds every parameter in its slot. A declaration needs a line, and has
  // the function's.
  mlir::Location prologue = mlir::UnknownLoc::get(ctx);
  mlir::Location declared = f.getLoc();
  if (mlir::FileLineColLoc where = fileLoc(declared))
    declared = where;
  for (Var &v : vars) {
    auto info = mlir::LLVM::DILocalVariableAttr::get(
        ctx, sub, v.local.name.getName(), v.file, v.line, v.arg,
        /*alignInBits=*/0, v.type, mlir::LLVM::DIFlags::Zero);
    auto at = [&](const Def &d) {
      if (d.after)
        b.setInsertionPointAfter(d.after);
      else
        b.setInsertionPointToStart(mlir::Value(d.value).getParentBlock());
    };
    if (optimised || coroutine) {
      for (const Def &d : v.defs) {
        at(d);
        mlir::LLVM::DbgValueOp::create(b, d.at, d.value, info);
      }
      continue;
    }
    // The slot is made at the top of the entry block, after the arguments'
    // own stores, so it dominates every store.
    b.setInsertionPointToStart(&entry);
    mlir::Location declAt = prologue;
    if (!one)
      one = mlir::LLVM::ConstantOp::create(b, declAt, b.getI64Type(),
                                           b.getI64IntegerAttr(1));
    else
      b.setInsertionPointAfter(one.getDefiningOp());
    auto slot = mlir::LLVM::AllocaOp::create(
        b, declAt, mlir::LLVM::LLVMPointerType::get(ctx), v.llvmType, one);
    mlir::LLVM::DbgDeclareOp::create(b, declared, slot, info);
    for (const Def &d : v.defs) {
      at(d);
      // A block argument's store comes after the slot when both are at
      // the top of the entry block.
      bool param = !d.after && mlir::Value(d.value).getParentBlock() == &entry;
      if (param)
        b.setInsertionPointAfter(slot);
      mlir::LLVM::StoreOp::create(b, param ? prologue : d.at, d.value, slot);
    }
  }
}

// The compile unit's producer. gdb trusts the line table's
// `prologue_end` to skip a function's prologue only for a producer that
// starts "clang " (`producer_is_llvm`), and otherwise reads the machine
// code, which at -O0 stops before the parameters are stored. rustc names
// itself "clang LLVM (rustc version ...)" for the same reason.
constexpr llvm::StringLiteral kProducer = "clang LLVM (piac)";

} // namespace

void addDebugScopes(mlir::ModuleOp module, bool optimised) {
  mlir::MLIRContext *ctx = module.getContext();
  mlir::FileLineColLoc moduleLoc = fileLoc(module.getLoc());
  mlir::LLVM::DIFileAttr file =
      diFile(ctx, moduleLoc ? moduleLoc.getFilename().getValue() : "<stdin>");
  // DWARF has no code for Pia. C is the language both gdb and lldb print
  // values in without a plugin, and step 3 names Pia's types.
  auto unit = mlir::LLVM::DICompileUnitAttr::get(
      mlir::DistinctAttr::create(mlir::UnitAttr::get(ctx)),
      llvm::dwarf::DW_LANG_C11, file, mlir::StringAttr::get(ctx, kProducer),
      optimised, mlir::LLVM::DIEmissionKind::Full);
  module->setLoc(mlir::FusedLoc::get(ctx, {module.getLoc()}, unit));

  auto noType =
      mlir::LLVM::DISubroutineTypeAttr::get(ctx, llvm::dwarf::DW_CC_normal, {});
  for (auto f : module.getOps<mlir::LLVM::LLVMFuncOp>()) {
    if (f.isExternal())
      continue;
    // A function lowering made, such as an entry point's wrapper, has the
    // location of the Pia function it wraps; one with none is the file's.
    mlir::FileLineColLoc at = fileLoc(f.getLoc());
    mlir::LLVM::DIFileAttr where =
        at ? diFile(ctx, at.getFilename().getValue()) : file;
    unsigned line = at ? at.getLine() : 0;
    llvm::StringRef symbol = f.getSymName();
    llvm::StringRef name = piaName(symbol);
    auto flags = mlir::LLVM::DISubprogramFlags::Definition;
    if (optimised)
      flags = flags | mlir::LLVM::DISubprogramFlags::Optimized;
    if (f.getLinkage() == mlir::LLVM::Linkage::Internal ||
        f.getLinkage() == mlir::LLVM::Linkage::Private)
      flags = flags | mlir::LLVM::DISubprogramFlags::LocalToUnit;
    auto sub = mlir::LLVM::DISubprogramAttr::get(
        ctx, mlir::DistinctAttr::create(mlir::UnitAttr::get(ctx)), unit, file,
        mlir::StringAttr::get(ctx, name),
        name == symbol ? mlir::StringAttr()
                       : mlir::StringAttr::get(ctx, symbol),
        where, line, line, flags, noType, /*retainedNodes=*/{},
        /*annotations=*/{});
    f->setLoc(mlir::FusedLoc::get(ctx, {f.getLoc()}, sub));
    addVariables(f, sub, file, optimised);
  }
  // MLIR's own pass scopes what is left: an op from another file (a
  // library function instantiated here) gets a lexical block for its file,
  // and an inlined op its call site. It keeps the subprograms made above.
  mlir::PassManager pm(ctx);
  mlir::LLVM::DIScopeForLLVMFuncOpPassOptions options;
  options.emissionKind = mlir::LLVM::DIEmissionKind::Full;
  pm.addPass(mlir::LLVM::createDIScopeForLLVMFuncOpPass(options));
  (void)pm.run(module);
}

void finishDebugInfo(llvm::Module &module, const llvm::Triple &triple) {
  if (module.debug_compile_units().empty())
    return;
  // Apple's tools (dsymutil, lldb) and clang on Darwin default to DWARF 4;
  // Linux to 5, as clang does.
  if (!module.getModuleFlag("Dwarf Version"))
    module.addModuleFlag(llvm::Module::Max, "Dwarf Version",
                         triple.isOSDarwin() ? 4 : 5);
  for (llvm::Function &f : module) {
    llvm::DISubprogram *sub = f.getSubprogram();
    if (!sub)
      continue;
    for (llvm::Instruction &i : llvm::instructions(f))
      if (llvm::isa<llvm::CallBase>(i) && !i.getDebugLoc())
        i.setDebugLoc(llvm::DILocation::get(module.getContext(), 0, 0, sub));
  }
}

} // namespace pia::codegen
