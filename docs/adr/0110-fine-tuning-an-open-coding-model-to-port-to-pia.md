# 110. Fine-tune an open coding model to port C, C++ and Rust to Pia, checked by piac and by differential tests

Date: 2026-12-03

Status: Accepted (Dean, 2026-12-04)

Release: 0.5.x (Dean, 2026-12-03), as a series demo beside the solver, not a gate of the 0.5.0 tag ([ADR 0084](0084-release-0-5-0-gates.md), amendment of 2026-12-03).

Builds on [ADR 0031](0031-verified-repl-and-live-environment.md) (the REPL and `pia mcp`), [ADR 0056](0056-tests-generated-from-contracts-and-theories.md) (tests from contracts), [ADR 0067](0067-release-0-1-0-a-proved-small-llm.md) (the llama2.c port and its differential test), [ADR 0101](0101-property-based-tests.md) (property-based tests) and [ADR 0109](0109-a-relaxation-model-trained-on-pia-and-run-by-pia.md) (a model trained from the verifier's verdicts). The porting guide is the `pia-porting` skill.

## Context

Dean proposed (2026-12-03) fine-tuning an existing coding model so that it knows Pia, and using it to port existing C, C++ and Rust programs to equivalent Pia without a large frontier model.

Today a port is done by a frontier model with the skill pack: `pia-porting` maps each construct, `pia-mcp` proves function by function in a REPL, and `pia-contracts` turns each failed goal into a fix. That works, but it needs a large model with a long context to hold the skills, and Pia appears in no base model's training data, so the model relearns the language from the skills on every port.

Three things make a smaller, fine-tuned model plausible:

- **Open coding models exist under permissive licences.** Several current open-weight coding models of tens of billions of parameters or fewer are published under Apache 2.0 or MIT, which allow fine-tuning and publishing the result. Which one is best changes from month to month, so this ADR fixes the rules for choosing, not the model.
- **Every port gets an exact verdict for free.** piac says whether the port proves, which goals failed and why. A differential test says whether it computes what the original computes on the original's tests. Neither needs a human label, and neither can be gamed by the model.
- **Ports are a known path.** The llama2.c port (ADR 0067) is the pattern: the Pia program proves its contracts, and a differential test (`examples/llm/llama_diff_test.c`) runs it beside the original and checks they agree.

What is missing is Pia in the model: its syntax, its contracts, and how a C idiom becomes a Pia one that proves.

## Decision

### 1. Equivalence means proved contracts and a passing differential test, and the report says which

A port is accepted when both hold:

- **It proves.** piac proves every goal of the Pia program, with no goal accepted as unproved, or with each one listed in the trust report.
- **It agrees with the original.** The Pia program, compiled to objects with the original's C ABI (`piac-build`), is linked into a harness beside the original and run on the original's own tests, on tests generated from the port's contracts (ADR 0056) and, once they land, on property-based tests (ADR 0101). Every result must match: exactly for integers and bytes, within a stated tolerance for floats, as the llama2.c test does.

A differential test samples behaviour; it does not prove equivalence. So the port's report says what was proved (the Pia contracts) and what was only tested (agreement with the original), and never calls a port "proved equivalent". A failed goal often is the point of porting: an overflow or out-of-bounds access the original had. Those are reported as findings with the input that shows them (`pia-proof-debugging`), and the port keeps Pia's behaviour, so the differential test excludes exactly those inputs and says so.

Proving equivalence itself needs a formal model of C, C++ or Rust semantics, which Pia does not have. It is not part of this ADR.

### 2. The base model is chosen by licence first, then by measurement

A base model is eligible only if:

- its weights are published under Apache 2.0, MIT or BSD, with no clause that restricts use or the licence of derivatives (no GPL, no custom licence with use restrictions);
- its model card states what it was trained on well enough to record;
- it runs on one developer workstation after quantisation, because the point is to port without a frontier model or a data centre.

Among eligible models, the one shipped is the smallest that meets the bar of section 6. The licence, model card and version of the chosen base are recorded beside the weights, and checked again whenever the base changes.

### 3. The data: Pia first, then ports, then the verifier's verdicts

Training is in three stages, each on data with recorded provenance:

1. **Pia itself.** Continued training on Pia source and prose: the standard library, the examples, `tests/verify`, the docs and the skills. Every `ocaml` block in the docs is proved, so this text is correct Pia by construction.
2. **Ports.** Pairs of an original function or module and its accepted Pia port (section 1). They come from the ports already in this repository (llama2.c, the case studies), and from runs of a frontier model with the skill pack over permissively licensed C, C++ and Rust code, keeping only accepted ports. Failed attempts are kept with their failed goal and the fix that followed, so the model learns repair, not only translation.
3. **Verifier rounds.** The fine-tuned model ports many functions, piac and the differential test judge each attempt, and the accepted ones are added to the next round's data, as in ADR 0109's self-improvement rounds. The verifier and the tests stay the only judges.

Source code in the training data is permissively licensed only, with its licence recorded per file. GPL code is excluded, in keeping with the project's rule against depending on GPL. Frontier-model outputs are used only where that model's terms allow training on them.

### 4. Training stays outside Pia, as in ADR 0109

Fine-tuning uses PyTorch (BSD-3) and Hugging Face Transformers and PEFT (Apache 2.0), with parameter-efficient adapters (LoRA) where they meet the bar, and full fine-tuning only if they do not. The code lives beside ADR 0109's in a training directory outside the compiler and its build, and shares its dataset format and provenance records. Weights, or adapters for a base whose licence allows redistributing them, are published as release assets, not committed.

### 5. It runs as an agent over `pia mcp`, not inside the compiler

The model ports through the same tools a frontier model uses (section 8 says how the REPL is used): it is served locally by any OpenAI-compatible server (for example llama.cpp, MIT, or vLLM, Apache 2.0) and drives `pia mcp`, proving one function at a time in the REPL, with a short form of `pia-porting` as its instructions. Because it was trained on Pia, those instructions can be much shorter than the full skill pack.

A small driver, `pia port`, runs the loop for a whole file or module: split the original into functions in call order, ask the model for each port, prove it in the REPL, repair from the failed goals, then, outside the session, build the differential harness and run it (section 8). Like `pia-relax` (ADR 0108), it is written in Pia, sits outside piac, and treats the model as an untrusted backend behind the same `Suggest` concept, so the same backends (`command`, `http`, `agent`) apply. Running the porting model inside Pia, through `Pia.Llm`, is possible only if the chosen base is in an architecture `Pia.Llm` runs at a size it allows; that is a library change with its own proofs and its own PR, not a requirement here.

### 6. When it ships

The fine-tuned model replaces a frontier model as the documented way to port when, on a held-out benchmark of C, C++ and Rust code from projects not in its training data, with tests:

- **Acceptance:** its rate of accepted ports (section 1) per function, with the same number of attempts, is within a margin Dean sets once the frontier baseline is measured;
- **Honesty of findings:** it reports at least the same set of real defects in the originals as the frontier baseline does;
- **Cost:** it runs on one developer workstation.

The benchmark, the baseline and the numbers are published with the weights, beside the build times of the ports, as every comparison with another language does.

### 7. Trust

The model is untrusted, as every backend is. A port it writes is trusted exactly as far as piac proves it and the differential test checks it: a wrong port fails a goal or a test, or, where it passes both, differs from the original only on inputs the tests did not reach, which the report states. The model needs no proof of its own behaviour.

### 8. The REPL is where the model tests incrementally; the runner compares with the original (Dean, 2026-12-03)

Dean asked (2026-12-03) how the REPL is used, and then settled its role: the REPL is there so the model can be trained to test incrementally, one cell at a time, without driving the whole external toolchain. It already gives what that needs: a proof verdict per cell, counterexamples as data (JSON lines), cheap incremental proving, redefinition that re-proves every caller, and sessions that replay as tests. Nothing is added to the REPL for porting.

- **The porting workspace.** `pia port` drives one session per module. It ports in call order, so each function is defined before its callers, and each cell proves only its own goals against what is already in the environment. When a callee needs a stronger contract to make a caller prove, `:redef` changes it and re-proves every caller that relied on the old one, refusing the change if one breaks, which is exactly the question a port keeps asking. Counterexamples arrive as `proof` events with input values, which the model reads without parsing prose.
- **The comparison with the original stays outside the REPL** (Dean, 2026-12-03). The A/B test of section 1, the original beside the port on the same inputs, is run by `pia port` from outside the session: it compiles the proved port with piac, links it with the original into the generated harness, and feeds the results back to the model as data. The REPL gains no commands for this, and in particular never loads the original's objects or libraries into a session: code loaded on the fly from `extern`s would sit in a proved environment with nothing proved about it, which is a trust and safety cost the REPL should not take on for one use. A disagreement found by the runner comes back to the model as a failing input, which it can turn into a cell (a `requires`, or a test value it evaluates) in the session.
- **The training environment.** A training episode is a REPL session: the model's actions are cells, its observations are the session's JSON events, and its reward comes from the verdicts: the session's (proved, failed with a counterexample) for each cell, and the runner's (agreed, disagreed with the original) for each function it hands over. The same holds for ADR 0109's relaxation model, whose episodes are `:relax` sessions in `pia mcp` (ADR 0108, section 7). Until the embeddable REPL of 0.2.0, each episode is a `pia repl` process; with it, one trainer process hosts many isolated sessions, which is what makes many rollouts per step affordable.
- **The dataset is sessions.** An accepted port is stored as the session that produced it, failed cells and repairs included, as a `pia repl` file. Replaying it checks it: when piac changes, the whole dataset is replayed, examples that no longer prove are migrated with `piac migrate` or dropped, and so the model is never trained on Pia that the current compiler rejects. The held-out benchmark of section 6 is replayed the same way, so its numbers can be reproduced by anyone with the toolchain.
- **A person can take over.** Because the port is a live session, a person can attach through `pia mcp`, look at the environment with `:env` and `:type`, fix a cell the model is stuck on, and hand back. That fix is a high-value training example, recorded like any other.

## Consequences

- Porting to Pia no longer needs a frontier model or a network connection, which lowers the cost of bringing existing code to Pia, the step most users take first.
- Every port, by a person or a model, adds to the data, and the porting benchmark becomes a measure of the language's own usability: a construct the model keeps failing to port is a construct the porting guide or the language should improve.
- The training directory, datasets with provenance, and weights as release assets, introduced by ADR 0109, gain a second model, with the same rules.
- The port's report separates proved from tested, so no port is sold as more than it is.
- Scheduling it for 0.5.x puts it after what it leans on: the embeddable REPL of 0.2.0, with many isolated sessions in one process for training rollouts (section 8), and the C++ interoperability of 0.4.0, which lets the differential harness call C++ originals directly rather than through `extern "C"` wrappers.

## Steps

Sized by complexity (S a contained change, M a new piece of design or a broad change in one area, L unknown until measured):

1. **The porting benchmark** (M): held-out, permissively licensed C, C++ and Rust code with tests, the differential harness generator, and the frontier baseline with the skill pack.
2. **`pia port`** (M): the driver in Pia, one REPL session per module for proving, and the differential harness run outside it, with the `Suggest` backends from ADR 0108, saving each session and the harness's verdicts for the dataset. No change to the REPL.
3. **The Pia corpus and the base model's choice** (M): the corpus with provenance, and the eligible bases measured on the benchmark before any fine-tuning.
4. **The first fine-tune** (L): stages 1 and 2 of section 3, and its numbers on the benchmark.
5. **Verifier rounds** (L): stage 3, until section 6's bar is met or the rounds stop improving.
6. **Publishing** (S): weights or adapters, the benchmark and its numbers, and `docs/porting.md` and the `pia-porting` skill naming the model as the default.

## Open questions

1. **The acceptance margin** in section 6, set once the frontier baseline is measured.
2. **One model or two.** Whether the porting model and ADR 0109's relaxation model should be one fine-tune with two tasks, or the relaxation model distilled from the porting model.
3. **Granularity.** Whether to port function by function, as the REPL encourages, or a module at a time, which keeps types and invariants consistent; measured on the benchmark.
