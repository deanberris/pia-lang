// An ORC JIT engine for code compiled for the host, which the REPL's cells
// (ADR 0031) and metaprograms' compile-time calls (ADR 0097) both run in.

#ifndef PIA_COMPTIME_JIT_H
#define PIA_COMPTIME_JIT_H

#include <memory>
#include <string>
#include <vector>

#include "mlir/ExecutionEngine/ExecutionEngine.h"
#include "mlir/IR/BuiltinOps.h"
#include "syntax/Embeds.h"

namespace pia::comptime {

// Initialises LLVM's native target once per process.
void initHostTarget();

// Translates `module`, already lowered to the llvm dialect, for the host's
// triple and CPU, and loads it into a new engine. Every defined function
// gets a packed entry point (`invokePacked`). Null, with `error` set, when
// it cannot be translated or loaded.
std::unique_ptr<mlir::ExecutionEngine>
hostEngine(mlir::ModuleOp module, std::vector<syntax::EmbeddedBlob> embeds,
           std::string &error);

} // namespace pia::comptime

#endif // PIA_COMPTIME_JIT_H
