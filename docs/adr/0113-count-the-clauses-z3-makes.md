# 113. Proof cost also counts the clauses Z3 makes, so goals that bit-blast slowly are seen

Date: 2026-12-03

Status: Accepted (Dean, 2026-12-04)

Amends [ADR 0099](0099-continuous-performance-and-quality-gates.md) (counters gate, clocks trend) and [ADR 0032](0032-parallel-sliced-cached-proving.md) (proof build time as a tracked benchmark).

## Context

The quality gate and the `costly_goal` lint judge a goal by Z3's resource count (`rlimit count`). It is deterministic, which is why it gates and wall time does not. But it does not count everything Z3 does. Z3's bit-vector theory makes a divider's circuit lazily, during the search, when it first needs the bits of a `bvsdiv` or `bvsrem` term, and that work adds clauses and variables without adding to the resource count.

On 2026-12-02 the critical path of every Bazel build that re-proved the library was one goal: the loop invariant at `Pia.Format.Safetensors` line 559, which quantified over every tensor and so instantiated `sized`, with its `b / 4` and `b % 4`, many times. It took 150 s in piac at 27 million resource units. The goal on the next line took a few seconds at 170 million. Nothing flagged the first one: by its counter it was cheap. PR #812 fixed it by stating `sized` with a shift and a mask, and nothing in CI would have found it.

The same two queries, dumped with `--dump-smt` and run in Z3 4.15.1 alone (one thread, both `unsat`):

| | line 559 (invariant) | line 560 (measure) |
| --- | --- | --- |
| time | 30.2 s | 25.9 s |
| `rlimit count` | 21.5 M | 121.5 M |
| `mk clause` | 18.5 M | 5.7 M |
| `mk bool var` | 9.1 M | 2.6 M |
| `num allocs` | 6.36 G | 6.81 G |

Their times are alike, and their resource counts differ almost six times, in the wrong direction. The clause count shows what the resource count hides: line 559 made three times the clauses of line 560 for a sixth of the resource count. `mk clause` was identical on two runs; `num allocs` tracks time best but moved by 0.07% between two runs, so it is not deterministic enough to gate.

## Decision

1. **piac records a second counter per goal, the clauses Z3 made** (`mk clause` from the solver's statistics, plus `sat mk clause 2ary`, `3ary` and `nary` for the goals Z3 sends to its SAT solver, beside `rlimit count` in `rlimitCount`). `--solver-cost` prints it, `--verify-stats` sums it as `clauses=`, and the proof cache stores it with the cost, so a cached goal reports the same numbers.
2. **The proof benchmark records it per file** (`proof/<file>/clauses`), and the quality gate gates it like cost: +10% per file, +2% in total, accepted with a `perf-accept:` line, and ratcheted by the nightly ratchet PR. Both counters gate; neither replaces the other, since a goal can be costly in either.
3. **`costly_goal` fires on either counter.** Its clause threshold is set from the corpus so that it flags roughly the same share of goals as the resource threshold does today (measured on the corpus: 20,000,000 clauses flags 3 of about 4,900 goals, the resource threshold 4), and the warning names the counter that tripped it, with the hint that a division or remainder under a quantifier is the usual cause.
4. **Determinism is checked as cost is.** The benchmark already fails when one thread and many give different reports; it compares clause counts the same way. If the clause count proves not to be deterministic across platforms or Z3 versions, it is reported and not gated, and this ADR is revisited.

## Consequences

- Slow goals with a low resource count, like Safetensors line 559, fail the gate on the PR that makes them, instead of being found by profiling a build.
- The baseline file grows by one number per proved file, and the first nightly run after this lands sets the clause baselines.
- Fixing such a goal stays a per-site decision. Encoding every power-of-two division as a shift across the verifier was tried in #812 and is a trade, not a win: int-blasting turns the bit operations back into divisions (`Pia.Math`'s square roots went from 5 s to over 20 minutes) and `Pia.Compress.Huffman`'s `hbits` got slower under a quantifier (one goal 13 s to 164 s). The counter finds the goal, and its owner chooses the fix.

## Alternatives considered

- **Gate on wall time.** CI runners vary too much, which is why ADR 0099 gates counters and trends clocks.
- **Gate on `num allocs`.** It tracks time best, but it moved between two identical runs.
- **Count bit-blasting with a Z3 patch** that charges `rlimit` for each gate a lazy circuit adds. It would keep one counter, but it means carrying a patch on Z3 and changes every baseline at once. The clause count needs no patch.
