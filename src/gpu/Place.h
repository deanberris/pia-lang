// Spreads placed on the GPU (ADR 0068, step 3): each `scf.for` that IRGen
// marked `pia.place = "gpu"` becomes a Metal kernel, compiled while piac
// runs and embedded in the object, and a call of the Metal shim that runs
// it.

#ifndef PIA_GPU_PLACE_H
#define PIA_GPU_PLACE_H

#include <cstdint>
#include <string>
#include <vector>

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/Location.h"
#include "mlir/Support/LogicalResult.h"
#include "llvm/ADT/ArrayRef.h"

namespace pia::gpu {

// The symbol of the status IRGen leaves after a placed spread, which this
// lowering replaces with the run's status.
inline constexpr const char *kStatusSymbol = "pia$gpu$status";

// The function that pre-warms the module's kernels: it calls the shim's
// `pia_gpu_warm` for each one. Codegen makes it a load-time constructor.
inline constexpr const char *kWarmSymbol = "pia$gpu$warm";

// Replaces each placed spread in `module`, which is in core MLIR (arith,
// memref, scf and func), with a call of `pia_gpu_run` from the Metal shim:
//
// - the calls in its body are inlined, and the body must then use only
//   integer arithmetic, f32 +, -, * and comparisons, loads and stores of
//   buffers of them and structured control flow (the device rules of ADR
//   0068, section 1, and the float model of section 7);
// - the body becomes a gpu.func, one thread per iteration, lowered to
//   SPIR-V, translated to the Metal Shading Language by SPIRV-Cross and
//   compiled by Xcode's Metal toolchain (`xcrun metal`, fast math off);
// - the .metallib and the kernel's name become constants of the module,
//   and the run's status replaces the status IRGen left after the loop;
// - `kWarmSymbol` asks the shim to build every kernel's pipeline in the
//   background when the program loads.
mlir::LogicalResult lowerPlacedSpreads(mlir::ModuleOp module);

// With a sink, kernels are not compiled for Metal: each one's MSL is
// appended to it, after a `// kernel <name>` line (`piac --emit=msl`).
void collectMsl(std::string *sink);

// Whether the target being compiled for runs kernels through Metal, which
// is the default. Where it does not, each placed loop is still checked and
// lowered to MSL, and then evaluates to the error Gpu_unavailable: Linux
// has no GPU backend yet (ADR 0068, section 5).
void setTargetHasMetal(bool has);

// Whether kernels carry their Pia lines (`piac -g`): the SPIR-V keeps each
// op's line, the MSL has a `#line` for it, and Metal compiles the kernel
// with a line table and its source, so Xcode's shader debugger and GPU
// profiler show the `.pia` line each instruction came from.
void setKernelDebugInfo(bool on);

// The loops of `module` placed on the GPU whose bodies, or the functions
// they call, compute with floats. Their proofs rest on the device's float
// model (ADR 0068, section 7), which is measured and not proved, so the
// trust report lists each one. `module` is as IRGen left it.
std::vector<mlir::Location> placedFloatLoops(mlir::ModuleOp module);

// Compiles MSL to a .metallib with xcrun. False with `error` set if the
// toolchain is missing or the compiler fails.
bool compileMetal(const std::string &msl, std::vector<uint8_t> &metallib,
                  std::string &error, bool debugInfo = false);

} // namespace pia::gpu

#endif
