# How the compiler is measured

Pia's compiler is held to the same standard as the programs it proves: it should be fast, frugal with memory, and correct, and every change should show what it did to each of those. This page says what is measured on every pull request today, what is measured nightly, and what is designed but not built yet. The design is [ADR 0099](adr/0099-continuous-performance-and-quality-gates.md).

## Counters gate, clocks trend

A shared CI machine's wall clock varies by several percent from one run to the next, which is more than most regressions worth catching. So a pull request is gated only on numbers that do not depend on the machine:

- **Z3's resource count** for every proved file. It counts the solver's work, not its time, so the same proof costs the same on any machine ([ADR 0032](adr/0032-parallel-sliced-cached-proving.md)).
- **Instructions retired**, counted by cachegrind on Linux, for the [codegen benchmarks](codegen.md) against C, C++, Rust and Zig ([ADR 0075](adr/0075-codegen-benchmarks-against-c-cpp-rust-zig.md)).

Wall times are still recorded, and compared only between runs on the same kind of machine. The speed of the [llama2.c model](llm-speed.md) against `run.c` is measured on an Apple M3 by hand, because that is the number published.

## What runs on every pull request today

| Check | What it measures | Fails the pull request when |
| --- | --- | --- |
| `bazel test` on Linux x86_64 and macOS arm64 | builds the compiler, the library and every test, and proves every library module and example | anything fails |
| `proof benchmark (Linux)` | Z3's resource count and the wall times for every file in the proof corpus, in three shards, when the change can move them | a file's cost grows by more than 10%, the corpus's total by more than 2%, or one thread and many disagree. The shards report and one quality gate decides, so a pull request can accept a regression it means, with a `perf-accept:` line in its description that names the metric and says why |
| codegen benchmark | instructions and wall time for each benchmark program in Pia, C, C++, Rust and Zig | a program prints the wrong answer (the instruction counts are reported, not gated, until the first set of problems is ported) |
| `git clang-format` | the format of the C++ lines the change touched | a changed line is not formatted |
| docs, skills, codemap, migrations | that every keyword, flag and feature is taught, every example proves, and every breaking change ships a migration | any of them is missing |

The proof benchmark also runs nightly on main, on Linux and macOS, with one solver thread as well as many.

## Hill-climbing one benchmark

A benchmark can also be a target. `tools/bench/goal.py` measures one metric, such as a codegen benchmark's instructions or a proved file's solver cost, against a target, and checks that nothing was cheated to reach it: no proof got weaker, every program prints the same answer, no other benchmark got worse, and the compiler change does not name the benchmark, because a speed-up has to help every program of that shape. An agent session given that check as its goal climbs toward the target one measured change at a time, and logs every try, kept or not, in `bench/goals/`.

## Designed, not built yet

ADR 0099 adds, in steps:

- **The compiler's own cost.** `piac --stats` writes each phase's time, the IR each phase makes, and peak memory. A compiler benchmark counts instructions per phase on stress inputs (thousands of statements, deep nesting, heavy metaprograms), and gates them, with piac's startup, size and peak memory.
- **Micro and end-to-end benchmarks.** Library kernels (matrix-vector products, softmax, RMSNorm, `exp`, sort, inflate) counted alone and against plain C loops, and the small llama2.c model counted end to end on Linux.
- **Correctness signals.** clang-tidy and the clang static analyzer on changed lines; the compiler's tests under AddressSanitizer, UndefinedBehaviorSanitizer and ThreadSanitizer; fuzzing of everything piac reads from outside (source, module interfaces, proof certificates, the language server's messages); generated programs compiled by Pia and C and compared; and verifier mutation testing, which breaks proved code on purpose and expects a goal to fail.
- **History and trends.** Every run on main is recorded, baselines follow main so improvements are locked in, and a sustained change in a wall time opens an issue.
- **Build times in every comparison.** Every table comparing Pia with another language shows how long each program takes to prove, compile and link, beside how fast it runs.
- **Charts on this page**, drawn from the recorded history when the site is built.
