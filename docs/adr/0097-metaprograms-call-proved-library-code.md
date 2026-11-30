# 97. Metaprograms call proved, compiled library code, run through ORC in a per-expansion arena

Date: 2026-11-30

Status: Proposed

Builds on [ADR 0007](0007-metaprogramming-fixed-point-expansion.md) (metaprograms, expanded to a fixed point), [ADR 0035](0035-substitution-failure-and-total-constraints.md) (total metaprograms), [ADR 0026](0026-memory-manager.md) and [ADR 0041](0041-allocator-semantics-as-a-theory.md) (explicit, fallible allocators), [ADR 0031](0031-verified-repl-and-live-environment.md) (the REPL, which already runs compiled cells through ORC), [ADR 0062](0062-cost-bounds-in-contracts.md) (cost bounds) and [ADR 0092](0092-maps-and-sets.md) (maps and sets).

## Context

Metaprograms run in a tree-walking interpreter (`src/meta/Interpreter.cpp`) over meta values: syntax, integers, strings, booleans, closures and immutable lists. Each run has a budget of 1,000,000 steps, which is how expansion is guaranteed to stop.

The test generators of [ADR 0093](0093-theory-case-spaces-covering-arrays-and-sampling.md) showed the limit. A greedy t-wise covering array written as a metaprogram ran out of steps at five parameters with four values each, because the only collection is a list: `concat` copies it, and membership is a linear `filter`. ADR 0093 proposed `cover` and `sample` as C++ interpreter builtins. That works, but each heavy algorithm then needs its own builtin, written in C++ and not proved, which goes against the rule that new operations are Pia ([#487](https://github.com/deanberris/pia-lang/issues/487)).

Dean asked on 2026-11-30 why metaprograms would be slow, whether they could be JIT-compiled with ORC, and then whether making `Pia.Mem` work in a metaprogram would give it everything a library needs. It would, if a metaprogram can call ordinary Pia: `Pia.Mem`'s `vec`, ADR 0092's B-tree sets and maps, and any proved library function, which then gives `Pia.Test.Gen` hashed and ordered collections written and proved in Pia. Dean agreed to this direction the same day.

Two ways get there:

1. **Extend the interpreter to run all of Pia**: records, buffers, mutation, allocators, loops. It is a second implementation of the language's semantics, and it stays a tree-walker.
2. **Compile the library code a metaprogram calls, and call it.** piac already compiles proved Pia to native code, and the REPL already runs compiled cells in-process through LLVM's ORC JIT (`src/repl/Session.cpp`). A metaprogram's calls of ordinary functions go to the same compiled code a program would run.

This ADR takes the second.

## Decision

### 1. A metaprogram may call a proved, ordinary function

A `let meta` body may call an ordinary (non-meta) function that piac can compile and has proved, and every function it reaches is the same. These are **compile-time calls**. The arguments are converted from meta values, the function runs compiled, and its result is converted back.

- **What crosses.** Integers of any Pia integer type (from the interpreter's 128-bit integers, checked against the parameter's range), `bool`, strings as `[u8]` slices, arrays and slices of these, and records of these. Syntax, closures and types do not cross, and no pointer, buffer or allocator handle comes back: a result is copied out into meta values before the call returns. A call with an argument that does not fit its parameter's type is an expansion error at the call.
- **Proved only.** The function and everything it calls must be proved in the current build, or come from an interface whose certificate says so ([ADR 0024](0024-published-proof-certificates.md)). An `extern`, a trusted `assume`, a `@trusted` lowering or a goal accepted with `--allow-unproved` makes a function unusable at compile time, and the error names the first such fact. So expansion never runs code the proof does not vouch for, and two machines expand a program the same way.
- **Its preconditions are checked.** The call's `requires` is checked on the converted arguments before the call: a compile-time call is code running on values the verifier has not seen, as a run case is ([ADR 0093](0093-theory-case-spaces-covering-arrays-and-sampling.md), section 1).

### 2. It terminates because its proof says so

The step budget cannot see inside compiled code, so totality comes from proofs instead:

- Every loop and recursion in a compile-time function has a proved `decreases` measure, as [ADR 0035](0035-substitution-failure-and-total-constraints.md) asks of total metaprograms. A function without one is not callable at compile time.
- When the function has a cost bound ([ADR 0062](0062-cost-bounds-in-contracts.md)), the bound at the call's arguments is charged to the metaprogram's step budget before the call, so a run that would exceed the budget fails at the call with the bound, rather than after it.
- Without a cost bound, the call is charged one step per call, and a wall-clock limit per expansion (default 60 seconds, `--meta-time=S`) is the backstop. Reaching it is an expansion error that names the call.

A metaprogram that makes compile-time calls stays total in the sense of ADR 0035, so it may be used in a type, a `where` predicate, a theory builder or a tactic.

### 3. Memory: one arena per expansion

Each top-level expansion (a derive, a top-level call, a theory builder) gets a fresh arena allocator from `Pia.Mem`, of 256 MiB by default (`--meta-memory=MiB`). Compile-time calls that allocate take it as their allocator, through the `Allocator` concept, as any caller would pass one. Allocation can fail, as it can at run time ([ADR 0026](0026-memory-manager.md)); a failure the function propagates becomes an expansion error at the call. The arena is freed when the expansion returns, and since nothing allocated crosses back (section 1), nothing outlives it.

### 4. Compiling and caching

- piac compiles a compile-time function, and its callees, the first time a metaprogram calls it, through the same pipeline as `--emit=obj` for the host, and loads the object into an ORC `LLJIT` owned by the expansion session. The REPL's JIT setup (`src/repl/Session.cpp`) is the model, and the two share it.
- Library functions from imported interfaces are linked from their compiled objects when the build has them (`pia_library` outputs) and compiled from their interface's bodies otherwise.
- Compiled code is cached by the hash of its source and the compiler version, beside the proof cache ([ADR 0032](0032-parallel-sliced-cached-proving.md)), so an incremental build does not compile it again.
- The order of proving changes: a function a metaprogram calls must be proved before the expansion that calls it. piac proves those functions first, in a pre-pass over the items they reach.

### 5. Builds without LLVM

The front end also builds with `-DPIA_NO_MLIR`, which has no code generator and no JIT. There, a metaprogram that makes a compile-time call fails with "this needs piac built with MLIR" at the call. The language server, which is built that way, reports the same and does not expand those calls. An interpreter for ordinary Pia is not part of this decision: it would be a second semantics to keep in step with the compiler's.

### 6. What it replaces

- ADR 0093's `cover` and `sample` (its question 3) are written in Pia in `Pia.Test.Gen` as ordinary proved functions over ADR 0092's sets and maps, and called from the generators. They need no new interpreter builtins. `hash` is an ordinary function too.
- The list builtins of ADR 0056, step 1 (`nth`, `zip`, `product` and the rest) stay, since they work on syntax, which does not cross.
- Theory builders (`machine`) and derives may move their heavy parts to compile-time calls where profiles show it helps.

### 7. Measuring first

`piac --meta-stats` prints, for each metaprogram, the number of runs, steps, compile-time calls, time interpreting, time in compiled code and time compiling. It lands with step 1, so the effect of each step is measured, and a JIT for the meta-language itself (compiling metaprograms, not the library code they call) is left to a later ADR, if a profile shows the interpreter's own steps dominate once collections are compiled.

## Implementation steps

Each is one issue labelled `release: 0.1.1` and P1, and one PR with tests, docs and skills.

1. **`--meta-stats`**, and the profile of today's generators, derives and theory builders.
2. **Compile-time calls of integer and `bool` functions**: the proved-only and `decreases` checks, the precondition check, ORC loading shared with the REPL, the step charge, `--meta-time`, and the `PIA_NO_MLIR` error. Tests in `tests/meta`.
3. **Slices, arrays and records across the boundary, and the per-expansion arena** with `--meta-memory`, so `Pia.Mem`'s `vec` works at compile time.
4. **Cost bounds charged at the call** (ADR 0062), and the compiled-code cache.
5. **`cover`, `sample` and `hash` in `Pia.Test.Gen`** on ADR 0092's sets once they land, replacing ADR 0093's builtins (ADR 0093, step 3).

## Consequences

- Metaprograms get the standard library's data structures at native speed, written and proved once, and each heavy generator needs no C++ builtin.
- Expansion can run compiled code, but only code that is proved, terminates by its proof, and keeps no memory past the expansion, so expansion stays deterministic and total.
- Expansion now depends on proofs of the functions it calls, which moves some proving earlier in the build.
- The JIT is shared with the REPL, so improvements to one help the other.
- Builds without LLVM cannot expand compile-time calls.

## Questions for Dean

1. **Unproved code at compile time.** Refuse any compile-time call that reaches an `extern` or a trusted fact (recommended), or allow trusted code in a file marked `@trusted`?
2. **The fallback without a cost bound.** A wall-clock limit per expansion, 60 seconds by default (recommended), or require a cost bound on every function a metaprogram calls?

## Prior art

- C++ `constexpr` and `consteval`, and Zig's `comptime`: ordinary functions run at compile time, by an interpreter in the compiler.
- Lean 4, which compiles definitions and runs them natively when elaborating and in tactics.
- Template Haskell and Rust's procedural macros, which run compiled code during compilation, without proofs of termination.
- Terra and Racket, where a compiler stage calls compiled code of the language being compiled.
