# Matching llama2.c's speed

Dean set the gate for 0.1.0 on 2026-11-30 (ADR 0080, section 3): no tag until the proved `stories` command runs within 3% of llama2.c's `run.c`, built with `-O3 -ffast-math`, on his Apple M3, for both stories260K and stories15M, and generates the same text. When work on the gate started, Pia ran at 0.53 of `run.c` on stories260K and 0.71 on stories15M. At the end of the day it ran at 1.29 and 1.01, by median. This page covers how we measured, what changed along the way, and why the two programs now run at the speeds they do.

No change was made for the benchmark. Each one is a general optimisation, or a kernel written the way its maths allows, and every one is proved. The proofs did not get weaker: every activation is still proved finite and within its bound, and the weights are still checked when they load.

## How we measured

**The script.** `tools/llm/bench_stories.sh` fetches `run.c` at a pinned commit (`350e04fe`) and builds it with `cc -O3 -ffast-math`. Both programs then run greedily (`-t 0`) from the prompt "Once upon a time" for 256 steps. The script checks that the two texts are identical before it reports a speed, and the text matched in every round on this page. The commands are in [llm.md](llm.md#speed-against-llama2c).

**What is timed.** Both rates count the same span: the tokens after the first, over the time after the first token. `run.c` starts its clock after its first forward pass, so it leaves out reading the checkpoint. `stories` times a one-step run first, which loads and checks the weights, encodes the prompt and computes the first token. Its rate leaves out that run. Before commit `bd89d24a`, `stories` timed the whole run, loading included. So part of the change between the first two rounds below comes from measuring the same span as `run.c`, not from speed.

**Noise.** The two programs' runs alternate, so a change in the machine's load falls on both. The script reports each program's best and median rate, and Pia's best over `run.c`'s best, with the median ratio in brackets. One run of stories15M takes about 0.3 s, but one of stories260K takes about 10 ms, and `run.c` reads its clock in whole milliseconds. So one stories260K run can only tell 10 ms from 11 ms, about 10%. Because of that, stories260K gets ten times as many runs as the `--runs` setting and stories15M three times. With `--runs 7`, that is 70 runs of each program on stories260K and 21 on stories15M. `run.c`'s best on stories260K is often a lone 25,500 tokens/s, which is a run its millisecond clock rounded down. So stories260K's median is the ratio to read.

**Machines.** The gate is on Dean's M3, an iMac with macOS 27. There, both binaries use 128-bit NEON vectors, the only vector width the M3 has. Each round was run on the iMac, building the branch with `bazel build -c opt //examples/llm:stories`; from round 6 on, the runs waited for the 1-minute load average to fall below 5 after the build. Spotlight and photo analysis were often running, so absolute rates move between rounds by a few percent on both sides.

We also ran a 4-core Intel Xeon cloud container between rounds, to check each change before it went to the M3. Its numbers are noisier, and it does not compare like with like: plain `cc -O3` on x86-64 uses only 128-bit SSE, and the Pia binary uses 256-bit AVX2. At the last commit, Pia's Xeon medians were 1.23 of `run.c` on stories260K and 1.42 on stories15M. Against `run.c` built with `-march=x86-64-v3`, which has the same vectors, they were 1.16 and 0.96, from 30 and 9 alternating runs. Only the M3 counts for the gate.

## How we got there

These are the M3 rounds, in order. Each cell is Pia's rate over `run.c`'s, best and, from round 5, median in brackets. The early rounds took the best of five runs, with no median.

| Round | Commit | What changed since the last round | stories260K | stories15M |
| --- | --- | --- | --- | --- |
| 0 | `f340d82b` | The starting point. | 0.53 | 0.71 |
| 1 | `73df4637`, `bd89d24a` | -O3 by default; MLIR folding and unrolling before LLVM; the program linked and optimised as one unit; a value cache laid out by coordinate; one `1/sqrt` a head; the timer over `run.c`'s span. | 0.73 | 0.82 |
| 2 to 4 | up to `1de58188` | A stronger inlining threshold in the linked unit, and the LLVM pipeline run through `PassBuilder` with its tuning options set. | 0.67 to 0.82 | 0.87 to 0.99 |
| 5 | `05bdbc86`, `c6983fda` | RoPE's angles once a layer, not once a head; the benchmark alternates runs and reports medians. | 0.70 (0.86) | 0.98 (1.00) |
| 6 | `d1a977cd` | Softmax's maximum as four independent chains. | 0.69 (0.96) | 0.97 (0.95) |
| 7 | `1ce9ce06` | Attention scores column by column, over a key cache laid out by coordinate. | 0.97 (0.95) | 0.98 (0.96) |
| 8 | `c47c90f6` | `exp` scales by 2⁻ⁿ with one multiplication; `noalias`, `nsw` and `nuw` from proofs (#647, merged from main). | 0.93 (1.29) | 1.01 (1.01) |

Rounds 2 to 4 measured the same work at three points while it was in progress, so their range is given, not each step. Round 4, at `1de58188`, reached 0.99 on stories15M.

### Round 1: the program as one unit

A callgrind profile at round 0, on stories260K, counted 429 million instructions for Pia against 276 million for `run.c`. The hot loop was not the problem: Pia's dot product already compiled to the same four-accumulator FMA loop that clang gives `run.c`. The extra instructions were at the boundaries between modules. `exp` took 28% of the time, at about 75 instructions a call, because it sat in another module and could not inline into softmax and vectorise there. Attention called `dot` 1.4 million times on 8-wide rows, where the call cost more than the work. And matvec called `dot` once per row, across a module boundary.

So `piac` now optimises a program as one unit, cross-module LTO done inside `piac`. Each Pia module compiles to LLVM bitcode (`piac --bitcode`), `piac --link` links the program's modules into one module, and LLVM optimises that at -O3 before code generation (`pia_link` in Bazel). This is step 6 of ADR 0076, which Dean had approved. The proofs do not change, since each module was proved against its imports' contracts before it was linked. -O3 is the default. Before LLVM, MLIR canonicalises, propagates constants (SCCP), eliminates common subexpressions, hoists loop invariants and fully unrolls small loops of known trip count (`optimiseBeforeLLVM`, skipped at -O0). [codegen.md](codegen.md) describes the pipeline.

The value cache moved to a coordinate-major layout, so the weighted sum over timesteps reads contiguous memory. And attention scales its scores by one `1/sqrt(head_size)` a head, not a division per score.

### Rounds 2 to 4: inlining

LLVM's default inlining threshold left the per-row `dot` and some small helpers as calls in the linked unit. `piac` now runs the LLVM pipeline through `PassBuilder` with `PipelineTuningOptions` and an inline threshold of 1000. After that, almost all of the `forward` pass is one function in both programs, as it is in `run.c`. On stories15M, matrix-vector products are 93% of `run.c`'s instructions, and there Pia's inner loop matches clang's instruction for instruction. That is why stories15M got to 0.99 here, and stayed near 1.0 from then on.

### Round 5: RoPE once a layer

`run.c` computes RoPE's frequency, cosine and sine for every pair of every head at every position: a `powf`, a `cosf` and a `sinf` for each. The angle depends only on the position and the pair's index within a head, so `rope_t` in `Pia.Float.Attention` computes each angle's cosine and sine once a layer and applies them to every head. Its bounds are proved, like the per-head version's.

### Round 6: softmax's maximum in four chains

Softmax first finds its input's maximum. Written as one running maximum, each comparison waits for the last, so the loop runs at the latency of a compare and select. `max_index` in `Pia.Float.Nn` keeps four running maxima over interleaved lanes and combines them at the end, so the four chains overlap. Its invariant says the result is a maximum of the lanes seen so far, and it needs the input to be finite, which softmax's contract already says.

### Round 7: attention scores by column

stories260K's heads are 8 wide. `run.c` computes each score as an 8-element dot product of the query with one timestep's key, and the compiler cannot do much with 8 elements. `head_scores` in `Pia.Float.Attention` turns the loop around. The key cache is laid out by coordinate, so one coordinate of every timestep is contiguous, and the scores are built as one `axpy` per coordinate: `scores[t] += q[c] * key[c][t]` over all timesteps `t`. That inner loop is as long as the sequence and vectorises fully.

The proof needed care. Each pass adds at most `1.02 p + 2` to every score's bound, where `p` is the product of the query's and the keys' bounds. The loop invariant carries `real c * b` after `c` coordinates, and two small lemmas move it from `c` to `c + 1`: one over machine integers (`real_succ`) and one over reals only (`acc_succ`).

### Round 8: exp in one multiplication

`exp` reduces `x` by `n ln 2`, evaluates a degree-7 polynomial in f64, and scales the result by 2⁻ⁿ. It used to scale by one multiplication per bit of `n`, eight dependent multiplications, because the verifier could not prove the value of a float built from its bits. After round 7, `exp` was about 20% of stories260K's time. Issue #650 fixed the verifier: `from_bits u` with a zero fraction and a normal exponent is now known to be exactly the power of two it encodes. `pow2neg` builds 2⁻ⁿ as the f64 whose exponent field is `1023 - n`, and `scale` multiplies once. The proof of `Pia.Float.Exp` went from 7.9 s to 2.4 s, and [verifier.md](verifier.md#floats-as-reals) has the details.

The same merge brought in #647 from main: `noalias` on buffer arguments that every call proves are apart, and `nsw` and `nuw` on additions, subtractions, multiplications and shifts proved not to overflow. Together they lifted stories260K's median from 0.95 to 1.29 and stories15M's to 1.01. The two changes reached the M3 together, so this round does not split the gain between them.

One more change in this round makes proofs faster, not the program. The proof benchmark had flagged `Pia.Float.Attention` 185% costlier after round 7. Most of that was one lemma, and the cause was in the verifier: every query declared every spec function of each theory the module imported, used or not, and one unused symbol of sort `Real` made Z3 treat a bit-vector goal as a goal over reals. `real (c + 1) = real c + 1.0` on a `usize` cost 33.7 million rlimit units in Attention and 3 thousand on its own. Queries now declare only the symbols they use. Attention's proof cost fell from 66 million to 32 million and `Pia.Float.Nn`'s from 92 million to 55 million.

## Where the differences come from

These are callgrind profiles of the two programs at round 8, on the Xeon, over a whole 256-step run, loading included. The instruction counts are not comparable across programs on x86, because of the vector widths above, but where each one spends its time is.

**stories15M is matrix-vector products.** 93% of `run.c`'s instructions are the inner loop of `matmul`. Pia's `matvec` compiles to the same loop on the M3, four 4-lane FMA accumulators over the row, so the two run at the same speed: 1.01 by best and by median. Attention, softmax and RoPE are each under 1% of `run.c`'s time at this size, so improving them hardly moves this ratio.

**stories260K is everything around the products.** At 64 wide, `run.c`'s matrix-vector products are only 48% of its instructions. Attention's two 8-wide loops, the score dot product and the weighted sum, take 27%, and `exp` takes 7% on Linux, where glibc's `libmvec` gives `run.c` a 4-lane `expf`. Pia is faster at every step of that remainder:

- **Scores:** Pia's scores are one long vectorised loop per coordinate, where `run.c` has an 8-wide dot product per timestep (round 7).
- **RoPE:** Pia computes the angles once a layer, where `run.c` computes them once a head with `powf`, `cosf` and `sinf` (round 5).
- **exp:** Pia's `exp` inlines into softmax and vectorises with it. It costs one polynomial and one multiplication, where `run.c` calls `expf` once per element. macOS has no `libmvec`, so on the M3 that call is a scalar one.
- **Softmax's maximum:** four overlapping chains in Pia, one in `run.c` (round 6).

That is how Pia's median is 1.29 of `run.c`'s on stories260K while the products alone run at the same speed.

**What Pia still pays for.**

- **Startup:** loading and checking the weights, and encoding the prompt, cost more in Pia than in `run.c`. Pia checks every tensor's shape, that every weight is finite, and that `|w| <= 100.0`. Its tokenizer's `encode` took 6% of the whole stories15M run on the Xeon. Neither rate counts this, since both start the clock after the first token, but `stories` prints the whole run's time as well.
- **Softmax:** softmax finds the maximum's index, not just its value, because its proof uses the index.

None of these touches the per-token rate enough to show at the 3% gate.

**What we did not do.** No change uses fast-math flags beyond the `@fp` licences the kernels already had. `-ffast-math` lets clang assume `run.c` never sees a NaN or an infinity, and reorder any float operation. Pia's kernels only reassociate the sums and fuse the products their licences name, and they prove finiteness instead of assuming it. MLIR vectorisation, a per-target cost model, and the GPU path for a whole token are 0.2.0 work (ADR 0080).
