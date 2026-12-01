#include "comptime/Jit.h"

#include <mutex>

#include "codegen/Codegen.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/IR/Module.h"
#include "llvm/Support/Error.h"
#include "llvm/Support/TargetSelect.h"
#include "llvm/TargetParser/Host.h"

namespace pia::comptime {

void initHostTarget() {
  static std::once_flag once;
  std::call_once(once, [] {
    llvm::InitializeNativeTarget();
    llvm::InitializeNativeTargetAsmPrinter();
  });
}

std::unique_ptr<mlir::ExecutionEngine>
hostEngine(mlir::ModuleOp module, std::vector<syntax::EmbeddedBlob> embeds,
           std::string &error) {
  initHostTarget();
  codegen::Options cg;
  cg.triple = llvm::sys::getProcessTriple();
  cg.cpu = llvm::sys::getHostCPUName().str();
  cg.embeds = std::move(embeds);
  std::string translateError;
  mlir::ExecutionEngineOptions eo;
  eo.llvmModuleBuilder = [&](mlir::Operation *op, llvm::LLVMContext &ctx) {
    return codegen::translate(mlir::cast<mlir::ModuleOp>(op), ctx, cg,
                              translateError);
  };
  // translate has optimised the module already.
  eo.transformer = [](llvm::Module *) { return llvm::Error::success(); };
  eo.enableGDBNotificationListener = false;
  eo.enablePerfNotificationListener = false;
  llvm::Expected<std::unique_ptr<mlir::ExecutionEngine>> created =
      mlir::ExecutionEngine::create(module, eo);
  if (!created) {
    std::string why = llvm::toString(created.takeError());
    error = "JIT: " + (translateError.empty() ? why : translateError);
    return nullptr;
  }
  return std::move(*created);
}

} // namespace pia::comptime
