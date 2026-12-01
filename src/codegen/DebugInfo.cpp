#include "codegen/DebugInfo.h"

#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/Dialect/LLVMIR/Transforms/Passes.h"
#include "mlir/IR/Location.h"
#include "mlir/Pass/PassManager.h"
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
      llvm::dwarf::DW_LANG_C11, file, mlir::StringAttr::get(ctx, "piac"),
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
