---
name: pia-hill-climb
description: Hill-climb one Pia compiler benchmark toward a target with tools/bench/goal.py, under /goal - measure, profile, one change at a time, keep or revert, log every try, open a PR per kept step, and never cheat the guardrails. Use when a session is given a /goal on goal.py, or asked to make a proof cost, codegen benchmark or kernel faster.
---

# Hill-climbing a benchmark

ADR 0099, section 8. You have one metric and one target. `tools/bench/goal.py` measures it, checks the guardrails, logs the try, and prints a verdict line that `/goal`'s evaluator reads. You climb by changing the compiler or the library on principle, one hypothesis at a time.

## Start

Dean or the coordinator starts you with something like:

```
/goal python3 tools/bench/goal.py codegen/nqueen/pia/instructions --ratio-le 1.0 codegen/nqueen/control/instructions --build prints MET, or 30 turns have passed
```

Metric ids are `suite/name/metric`: `proof/<corpus file>/cost` (Z3's resource count) or `codegen/<problem>/<program>/instructions` (cachegrind). Targets are `--le 800M`, `--by=-10%` (against the checked-in baseline at `--base`, default `origin/main`), or `--ratio-le R OTHER`.

1. Work on a branch of your own from `origin/main`.
2. Run the command once, unchanged, with `--note "start"`. That is the baseline row of the log (`bench/goals/<goal>.md`).
3. Read the [fast loop](../../../CLAUDE.md): a prebuilt piac (`tools/cloud/fetch-piac.sh`), narrow `bazel test --config=cloud` targets.

## The loop

1. **Profile.** Find where the metric goes before guessing. Hand the profile to the `pia-perf` agent so it stays out of your context:
   - proof cost: `piac --verify --verify-stats --goal-times --solver-rlimit=1200000000 <file>`; the costliest goals and what each assumes;
   - codegen instructions: `valgrind --tool=callgrind` on `bazel-bin/bench/codegen/<p>/<p>_pia` with the problem's `count_args` (bench/codegen/problems.json), against the same run of the C control or reference; then the IR (`piac --emit=llvm`) and the assembly of the hot loop, and `llvm-mca` on it.
2. **Hypothesis.** One sentence: what is slow, why, and what general change would fix it for every program of that shape.
3. **One change.** In a pass, a lowering, a library kernel, or a proof that gives the optimiser a fact (`noalias`, `nsw`, a range). Small enough to explain in one line.
4. **Measure.** Run the goal command with `--note "<hypothesis>"`. It builds (`--build`), measures, and checks the guardrails.
5. **Keep or revert.** Keep it if the value improved and the guardrails say OK. Otherwise `git checkout` the change, and keep the logged row anyway: a failed try is information.
6. **Ship a kept step.** When a kept change stands on its own, commit it with its log rows, push, and open a PR (draft) whose description gives the hypothesis, the before and after numbers, and `tools/precheck.sh`'s result. Then continue from it.

Stop when the verdict says MET, when the turn budget runs out, or after five tries in a row that did not improve the value. A plateau is a result: say what you tried and what you would try next.

## Guardrails (goal.py checks them; never work around them)

- **No weaker proofs.** No new `assume`, `@trusted`, `@allow`, `--allow-unproved` or trusted lowering. A faster program that proves less is not faster Pia.
- **Same answers.** Every program prints what it printed; the proof goal's file still proves.
- **On principle, never for the benchmark** (Dean, 2026-11-27). The change must not name the benchmark, its file or its inputs in `src/` or `lib/`, and must help every program with that shape. No flags, patterns, rules or library functions that exist for one benchmark. A codegen port may change only within ADR 0075's same-algorithm rules, and the log says why it is still the reference's algorithm.
- **Like-for-like work** (Dean, 2026-12-03). The Pia side frees what it allocates, does not presize, starts empty, and does everything the reference does. Skipping work the reference does is cheating, whatever the number says.
- **Nothing else gets worse.** No other metric of the suite regresses past its threshold in `tools/bench/gates.toml`. CI's quality gate checks the whole proof corpus on the PR.

If a guardrail blocks the only way forward, stop and say so; do not add a `perf-accept:` line to get past a goal.

## Report

The goal's log is the report. End with: start and end values, the tries (kept and reverted) with their numbers, the PRs opened, and the next idea.
