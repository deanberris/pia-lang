// DWARF debug info for `piac -g` (#658).
//
// A compile unit for the Pia file, a subprogram for each function, and the
// Pia `FileLineColLoc` IRGen gave every op, kept through lowering, as each
// instruction's line (step 1); each parameter and local IRGen named as a
// variable (step 2), with its Pia type as a DWARF type (step 3).

#ifndef PIA_CODEGEN_DEBUGINFO_H
#define PIA_CODEGEN_DEBUGINFO_H

#include "mlir/IR/BuiltinOps.h"

namespace llvm {
class Module;
class Triple;
} // namespace llvm

namespace pia::codegen {

// Gives the module a compile unit and every LLVM function a subprogram,
// named by its Pia name with its symbol as the linkage name. Runs on the
// llvm dialect, after lowerToLLVM, so that translation emits a line for
// each op from its location.
void addDebugScopes(mlir::ModuleOp module, bool optimised);

// Finishes the translated module's debug info: the DWARF version the
// platform's debugger expects, and line 0 for any call that lowering left
// without a location, since LLVM requires a location on every inlinable
// call in a function that has a subprogram.
void finishDebugInfo(llvm::Module &module, const llvm::Triple &triple);

} // namespace pia::codegen

#endif // PIA_CODEGEN_DEBUGINFO_H
