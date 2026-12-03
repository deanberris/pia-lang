# 108. Relaxation hints come from a separate tool written in Pia; piac only checks them

Date: 2026-12-03

Status: Accepted (Dean, 2026-12-03)

Release: 0.3.x (Dean, 2026-12-03), with ADR 0107, so that its logs exist when the 0.5.x model of [ADR 0109](0109-a-relaxation-model-trained-on-pia-and-run-by-pia.md) is trained; the `http` backend uses 0.2.0's HTTP/2 and TLS. Not a gate of the 0.3.0 tag ([ADR 0082](0082-release-0-3-0-gates.md), amendment of 2026-12-03).

Builds on [ADR 0107](0107-relaxing-a-callee-to-its-callers-contract.md) (relaxing a callee at one caller through a proved clone), [ADR 0032](0032-parallel-sliced-cached-proving.md) (the proof cache), [ADR 0045](0045-json-derived-codecs-and-conforming-dom.md) (JSON), [ADR 0057](0057-posix-module-per-target-behind-one-interface.md) (`Pia.Sys.Posix`), [ADR 0061](0061-lean-proved-facts.md) (proofs checked outside the edit loop) and [ADR 0099](0099-continuous-performance-and-quality-gates.md) (counters gate, clocks trend). The design page is [Relaxing a callee to what its caller needs](../relaxation.md).

## Context

ADR 0107 proves that it does not matter who proposes a relaxation: a pipeline that keeps only what a sound oracle accepts keeps every contract, whatever was suggested (`oracle_sound` in `tests/lean/Relax.lean`). The compiler's own candidates (a licensed clone, a context clone) are cheap and few. The interesting ones, such as a cheaper algorithm for a weaker contract, a different loop structure, or code a person would write once they knew what the caller needed, come from search, and the best searcher available today is a language model.

Dean asked (2026-12-03) how costly it would be to put that in compilation. The two halves of the oracle cost very different amounts:

- **Checking a candidate** is proving: the goals after the relaxed call in the caller, and the clone's own goals, under a budget like #685's probes (rlimit 20,000 a query cost about 3.7% of the goals' own solver time on the sample corpus). The proof cache keeps the result, so only the first build and a change to either function pay.
- **Suggesting a candidate** with a model takes seconds per call site, more than the proof by orders of magnitude, and is not deterministic.

Dean decided (2026-12-03): the cost model and the suggester get their own ADR, and the tool that generates hints is separate from the compiler, written in Pia.

## Decision

### 1. Two programs, two roles

- **`pia-relax`** is the suggester. It is a program written in Pia, in `tools/pia-relax`, built with `pia_binary` like any Pia program. It reads what piac says about each call site, asks a backend for candidates, has piac check each one, and writes the accepted ones as hints. It runs outside the edit loop: on demand, nightly, or before a release.
- **piac** is the oracle. It never runs a model and never runs `pia-relax`. It reads hints, proves each one as an ADR 0107 candidate, and uses it only if its goals prove. A hint that no longer proves is dropped with a warning, and the call goes back to the compiler's own candidates and finally to the callee itself.

Because soundness never rests on the suggester, `pia-relax` is the safest place in the toolchain for Pia to host itself: a bug in it can cost an optimisation, never a proof. It can use unproved goals, externs and model output freely.

### 2. What piac gives the tool: relaxation sites

`piac --emit=relax-sites` writes one record per call that ADR 0107 could relax (pure callee, outside a recursive group, proved premises only), as JSON lines:

- the caller and callee, with source locations and their contracts as Pia text;
- the caller's context at the call (its proved facts there, as Pia text, where the verifier has them);
- the demand, as Pia text where it can be written as a contract, and otherwise the goals after the call that depend on the result;
- the candidates piac tried, and for each one whether it proved, and if not, the failed goal;
- the callee's body as Pia text, and the cost of its goals and of the caller's goals after the call.

Calls ADR 0107 rules out (effects no contract models, properties over many runs, unproved premises) are never listed, so a suggester is never asked to relax them.

### 3. What the tool gives piac: hints are Pia source

A hint is a Pia function in a hint file next to the module: the clone, with its contract `D` and its body, marked with the call it relaxes:

```text
\ score.relax.pia, written by pia-relax, checked by piac
@relaxes(score, dot)
let dot'score (xs : [f32]) (ys : [f32]) : f32 @fp(reassoc, contract)
  requires len xs = len ys && len xs <= 4096 && ...
  ensures abs (to_real result - dot_r xs ys (len xs)) <= 0.0005
= ...
```

The example is a float hint because it is short; a hint is any alternative in ADR 0107's sense (section 5), such as an order-free scan under a `group by` or a sampling `pick`. A hint names its caller, `@relaxes(score, dot)`; the same marker without a caller, `@relaxes(dot)`, is an alternative a library or a DSL declares for every caller, so hints and library alternatives are one mechanism.

Hints are Pia source, not a new format, so they are read, reviewed and diffed like code, and a person can write one by hand. piac reads them with `--relax-hints=<dir>` (and `pia_library(relax_hints = ...)` in Bazel), and tries them before its own candidates, under the same budget and the same cache. Each hint is an ordinary clone in ADR 0107's sense: the caller must prove with `D` at that call (the subsumption goal), and the clone must prove `D` with the callee's rank and measure.

A hint may call only functions whose contracts are proved, and the trusted items the callee itself already rests on (so a coalescing writer may call the same socket binding the flushing one does): no other `extern`, no `assume`, no new `@trusted` code, and no `trusting` import, whatever the build's `--optimise-from` says. Otherwise a model could bring in an `extern` with a convenient contract, and the oracle would check the hint against a premise nobody proved. A hint that breaks this rule is an error, not a dropped hint, because it can only come from a suggester that is wrong about the rules.

### 4. Inside the tool

`pia-relax` is a loop over sites, written in Pia:

1. Read the sites file (`Pia.Text.Json`).
2. For each site, write a request for the backend: the site, the rules of section 3, and the failed goals of earlier attempts.
3. Ask the backend (section 5) for candidates: Pia functions, as source.
4. Write each candidate to a scratch hint file and run piac on it, `--verify-only` the caller and the clone, with the proof cache.
5. Keep a candidate that proves, then measure it: build with and without it and compare ADR 0099's counters for the caller (instructions retired on its benchmark, or the codegen bench's counters where it has one). Keep it only if a counter improves. A hint that proves but does not help is dropped.
6. Feed failed goals and counters back to the backend for the next round, up to a round limit per site.

Running a command and talking to it through pipes needs `posix_spawn`, `pipe`, `waitpid` and `close` in `Pia.Sys.Posix`, with contracts (ADR 0057's overlay). They are the first step, and are useful beyond this tool.

### 5. Backends: a command, a remote model, or a local one (Dean, 2026-12-03)

Dean asked (2026-12-03) for the tool to drive a local model or a remote call, or any other tool that can generate hints. A backend is a value of a `Suggest` concept in `pia-relax`: given a request (the site, the rules of section 3, and the failed goals and counters of earlier rounds) it returns candidate Pia functions as source. A flag, or a configuration file written as Pia values, names the backend, and each kind is a different implementation of the concept:

| Backend | How it runs | Needs | When |
| --- | --- | --- | --- |
| `command` | any program that reads a request on standard input and writes candidates on standard output: a model's CLI, a search, a script | process control in `Pia.Sys.Posix` (step 1) | first |
| `http` | a remote model service, called directly over HTTP with the request as JSON | the HTTP/2 client and TLS through BoringSSL that 0.2.0 brings (roadmap), and `Pia.Text.Json` | with 0.2.0 |
| `local` | a model run in the same process by `Pia.Llm`, the Llama-architecture inference that ships the 0.1.0 demo, from weights in safetensors | a model that writes code well enough at a size that runs locally, and whatever it needs that `Pia.Llm` lacks (its tokenizer, grouped-query attention or another architecture), each a library change of its own | when such a model fits |
| `agent` | no backend: an agent drives the steps itself through `pia relax` or `:relax` in `pia mcp` (section 7) | nothing more | first |

A remote backend's keys come from the environment, never from a hint, a site or the configuration in the repository. A backend that is a search, not a model, fits every row, so the tool is not tied to LLMs.

The backends sit entirely on the untrusted side. A local model running inside `pia-relax`, a remote service, an extern TLS library: none of it can make a wrong hint pass, because only piac's proof of each hint decides (`oracle_sound`). So `pia-relax` may use trusted externs and unproved code where it needs them, and the trust report of a program built with hints lists nothing from the tool.

The `local` row is the one that makes the loop Pia all the way down: a model run by Pia, proposing Pia, proved by piac. [ADR 0109](0109-a-relaxation-model-trained-on-pia-and-run-by-pia.md) proposes the model: one trained on piac's own verdicts, in the architecture `Pia.Llm` already runs.

### 6. Where hints live and when they run

- Hints are checked in next to their module, as `<module>.relax.pia`, so a build is deterministic and a release is reproducible from the repository alone. The model's nondeterminism ends at the hint file.
- Searching for hints happens offline, as a campaign, the way fuzzing does (Dean, 2026-12-03). The next section says how.
- An ordinary build never pays for suggestion. It pays for checking each hint once, and nothing after that while the caller, the callee and the hint are unchanged.

### 6a. Searching offline, like fuzzing (Dean, 2026-12-03)

Finding hints is open-ended search with an exact judge, which is what fuzzing is: a fuzzer tries inputs and the sanitizer says which ones crash; `pia-relax` tries candidates and piac says which ones prove, and the counters say which ones help. So it runs the way ADR 0099 runs fuzzing, offline and off the critical path, and never inside a build or a PR's checks.

- **A campaign, not a pass.** `pia relax run --campaign <dir> --for <duration>` searches until its time or its budget runs out, and can be stopped and resumed at any point. It runs wherever there is spare capacity: CI's nightly schedule, a developer's machine overnight, a machine with a GPU for the `local` backend, or a cloud box. Nothing about the result depends on where it ran, because every kept hint is proved and measured again by piac before it lands.
- **A corpus kept between runs.** The campaign directory holds, per site, every candidate tried, its verdict, its failed goals and its counter change, as a fuzzer keeps its corpus. A run starts from where the last one stopped, seeded by the checked-in hints, the compiler's own candidates (ADR 0107, section 5) and earlier near misses. The corpus is not checked in; CI keeps it as a cache between nightly runs, as it does the fuzz corpus. The same records are the dataset of ADR 0109.
- **Sites chosen by expected gain**, as a fuzzer chooses by coverage: first sites on paths the benchmarks spend time in (ADR 0099's counters, or a profile the user gives), then sites whose caller, callee or contract changed since the last run, then near misses where one goal failed, then the rest. A site that keeps failing is tried less often, and again when its code changes.
- **Findings, as a fuzzer reports crashes.** A campaign produces three kinds: a hint that proves and improves a counter, which is minimised (the smallest clone that keeps the gain) and written as a hint file; a relaxation that would prove only as a visible one the caller has not opted into, reported as a `relax_candidate` suggestion and never applied (ADR 0107, section 8); and a callee whose exact contract no caller needs, reported as `exact_contract`.
- **Results land by review.** The nightly CI campaign opens one PR with new and dropped hints, each with its counter change, like the ratchet PR (ADR 0099), and a person merges it. A campaign on a developer's machine writes the same hint files into their tree, to commit like any change. A PR never runs a search: it only checks the hints it carries, with the proof cache.
- **Stale hints go back to the campaign.** When a change makes a hint fail, piac drops it with a warning, the build carries on without it, and the next campaign puts that site at the front of its queue.
- **Stats, as a fuzzer prints them.** Each run reports sites tried, candidates per verdict (proved, failed, timed out, refused by the rules of section 3), hints kept and dropped, counter changes, and the backend's cost in time and tokens, so a campaign's yield can be compared across backends and over time.

### 7. The same steps as a command and through `pia mcp` (Dean, 2026-12-03)

Dean asked (2026-12-03) for this to be a command that is also available through the MCP server, so that an LLM can drive it and generate the candidates itself. The loop in section 4 then runs with the agent as the backend: instead of `pia-relax` calling a model, the model calls `pia-relax`, one step at a time.

`pia-relax` has one subcommand per step, and runs the whole loop only when asked to:

| Subcommand | What it does | Returns |
| --- | --- | --- |
| `sites <module>` | runs `piac --emit=relax-sites` | the sites of section 2 |
| `check <site> <file>` | proves a candidate, as a hint file, against the site: the subsumption goal and the clone's goals, with the proof cache | proved, or each failed goal with its counterexample |
| `measure <site> <file>` | builds with and without the hint and compares ADR 0099's counters | the counters' change |
| `keep <site> <file>` | adds a proved hint to `<module>.relax.pia` | the hint file's diff |
| `drop <site>` | removes a site's hint | the hint file's diff |
| `run <module> [--campaign <dir> --for <duration>]` | the loop of section 4, with a backend of section 5; with a campaign, the offline search of section 6a | the hints kept and dropped |

The `pia` tool exposes them two ways, both running the same `pia-relax`:

- **On the command line**, `pia relax <subcommand> ...`.
- **Through `pia mcp`**, as `:relax <subcommand> ...` commands sent with `execute`, like `:help`. The server keeps its two tools, `execute` and `poll` (ADR 0031): a command is a cell, so `measure`, which builds twice, returns a job that `poll` waits for. A candidate goes in as Pia source in the command, and a result comes back as the text the command prints, or as JSON with `json: true`. Failed goals come back as errors with counterexamples and `:help` hints, as a failed cell does, so the agent can fix the candidate and try again. A session can also try a candidate's contract and body as ordinary cells first, and only send it to `check` when it proves there.

`keep` refuses a hint that `check` has not proved in this session against the current sources, so an agent cannot write a hint without the oracle's yes; piac checks it again at every build in any case. The `pia-mcp` skill gets a section on relaxing a call, with the loop an agent should follow: `sites`, then for each site candidates through `check`, then `measure`, then `keep`.

### 8. Cost

| Part | When | Cost |
| --- | --- | --- |
| Suggestion | `pia-relax` campaigns, offline: nightly in CI or on any machine with spare time | Seconds per call site per round for a model; bounded by a round limit and a site limit per run |
| Checking a hint | piac, first build after a change | The caller's goals after the call plus the clone's goals, under the probe budget; at worst about one more proof of the caller and one of the callee per hint |
| Checking a cached hint | piac, every other build | A cache lookup per goal |
| Measuring a hint | `pia-relax` only | One build and benchmark run with and one without |

`--verify-stats` reports hints tried, kept and dropped, and their solver cost, beside the probes. The proof benchmark counts them, so a hint that makes proving slower is visible in the gate like any other change.

## Consequences

- Model-written optimisations reach Pia programs with no effect on what is proved, and every one of them is a reviewed, checked-in Pia function.
- The compiler stays free of network access, model APIs and nondeterminism. A build with hints is as reproducible as one without.
- `pia-relax` is a real Pia program that does I/O, JSON, processes and orchestration, which the language has not had yet, and its bugs cannot cost soundness.
- Hints can go stale. A change to the caller, the callee or a contract can make a hint fail, which only costs its speed-up, and the next campaign puts that site first.
- The suggester can be swapped without touching the compiler or the proofs: a command today, a remote model with 0.2.0, a model run by Pia itself later.
- `Pia.Sys.Posix` grows process control, with contracts, which other tools will use.

## Steps

1. **Process control in `Pia.Sys.Posix`**: `posix_spawn`, `pipe`, `waitpid`, `close`, with contracts and tests on both targets.
2. **`piac --emit=relax-sites`** and **`--relax-hints`**, with `@relaxes` and the hint rules of section 3. Needs ADR 0107 steps 1 and 2. Tests: a hand-written hint is used; a stale hint is dropped with a warning; a hint calling an `extern` is an error.
3. **`pia-relax`** in Pia, with the subcommands of section 7, the `Suggest` concept, the `command` backend, and a search backend for tests that needs no model.
4. **`pia relax` and `:relax` in `pia mcp`** (section 7), with the `pia-mcp` skill's section and `tests/repl/mcp_test.py` cases: a candidate that proves is kept, one that fails returns its goals as an error, and `keep` refuses an unchecked hint.
5. **Campaigns** (section 6a): `pia relax run --campaign`, the corpus, site priority, minimisation, stats, and the nightly CI campaign that opens a PR with the hints and their counter changes, with its corpus cached like the fuzz corpus.
6. **The `http` backend**, with 0.2.0's HTTP/2 client and TLS.
7. **The `local` backend** on `Pia.Llm`, once a code model that runs locally is chosen, with the library changes it needs.

Each step updates `docs/relaxation.md`, the `piac-build` skill (the flags), `docs/repl.md` and the `pia-mcp` skill (step 4), and, for step 3, `docs/library.md` if it adds library modules.

## Open questions

1. **The marker's spelling**: `@relaxes(caller, callee)` on the clone, as proposed, or a hint file whose name and layout say which call each function relaxes.
2. **Measuring**: whether a hint must improve a counter to be kept (proposed), or whether proving is enough and measurement only orders hints.
