# 109. A model trained to relax Pia contracts, from the verifier's own verdicts, and run by Pia

Date: 2026-12-03

Status: Accepted (Dean, 2026-12-03)

Release: 0.5.x (Dean, 2026-12-03), beside the porting model of [ADR 0110](0110-fine-tuning-an-open-coding-model-to-port-to-pia.md), whose training directory, dataset format and REPL episodes it shares; a series demo, not a gate of the 0.5.0 tag ([ADR 0084](0084-release-0-5-0-gates.md), amendment of 2026-12-03). It needs `pia-relax` (ADR 0108) and its logs, which come in 0.3.x, so that the bootstrap dataset exists when training starts.

Builds on [ADR 0067](0067-release-0-1-0-a-proved-small-llm.md) (`Pia.Llm`, a Llama-architecture model run by Pia), [ADR 0099](0099-continuous-performance-and-quality-gates.md) (counters), [ADR 0107](0107-relaxing-a-callee-to-its-callers-contract.md) (relaxing a callee to one caller's contract) and [ADR 0108](0108-relaxation-hints-from-a-tool-written-in-pia.md) (`pia-relax`, its backends, and hints checked by piac). The design page is [Relaxing a callee to what its caller needs](../relaxation.md).

## Context

ADR 0108 gives `pia-relax` a `local` backend, a model run in the same process by `Pia.Llm`, but leaves open which model. Dean proposed (2026-12-03) training one: a transformer that knows how to relax Pia's contracts, trained on what Pia knows, and hosted by Pia itself, as the Llama port is.

The problem suits a small, specialised model better than most code tasks do:

- **Every candidate gets an exact verdict, at no labelling cost.** piac says whether a candidate proves, the failed goals say why not, and `pia-relax measure` says how much faster it is. The signal is free, cannot be gamed by the model, and has no human noise in it. Learning from a verifier's verdicts is how theorem-proving models are trained.
- **The task is narrow.** The input is a relaxation site (ADR 0108, section 2): two contracts, a body, the caller's context, the demand, and earlier failures. The output is one small Pia function. A model for one narrow input and output shape can be much smaller than a general code model.
- **A wrong output costs nothing but time.** `oracle_sound` (ADR 0107) means no suggestion can make a program wrong, so the model needs no safety argument of its own, and can be tried on anything.
- **Pia's parser is at hand during decoding.** The model runs inside a Pia program that has the grammar, so sampling can be constrained to text that parses, and every sample is a real candidate.

What is missing is data. Pia's own corpus (the standard library, demos, tests and docs) is small, and no relaxation sites exist until ADR 0107's first step emits them.

## Decision

### 1. The data comes from the oracle loop

The dataset is the log of `pia-relax` runs: for each site, every candidate tried, the verdict, the failed goals, and the counter change of the ones that proved. It is built in three rounds, each feeding the next:

1. **Bootstrap with a large model.** `pia-relax` runs over the repository with a frontier model as its `command` or `agent` backend (ADR 0108, sections 5 and 7). Accepted hints are positive examples; candidates that fail with a near miss (one goal failed) are kept with their failed goal, so the model learns from repair, not only from success.
2. **Widen with the compiler's own candidates.** Licensed and context clones (ADR 0107, section 5), which piac tries anyway, and their verdicts.
3. **Self-improvement.** Once a small model exists, it samples many candidates per site, piac and `measure` keep the good ones, and those are added to the next round's data. The verifier stays the only judge in every round.

The sites come from Pia code only: this repository, and any project that runs `pia-relax` and chooses to share its log. Prompts and outputs of the bootstrap model are kept only where its terms allow training on them. Each dataset records where its examples came from.

### 2. The model is in Llama's architecture, so `Pia.Llm` runs it as it is

The model is a decoder in the architecture `Pia.Llm` already runs and proves (ADR 0067): RMSNorm, rotary embeddings, SwiGLU, grouped-query attention, and the `valid_config` limits in `lib/Pia/Llm/Llama.pia`. Its tokenizer is a byte-pair encoding trained on Pia source, written in llama2.c's tokenizer format, which `Pia.Llm.Tokenizer` reads and has proved round trip for. Its weights are exported to safetensors by `tools/llm/export.py`, which `Pia.Format.Safetensors` loads with its checks.

So running the model needs no change to Pia's libraries, and every proof about `Pia.Llm` (shapes, bounds, no NaN or infinity, the tokenizer round trip) holds for it. A size that `valid_config` does not allow, or a layer the architecture lacks, is a change to `Pia.Llm` and its proofs first, in its own PR.

### 3. Training stays outside Pia

Pia has no automatic differentiation, and building it is a project of its own, not this one. Training uses PyTorch (BSD-3) and the tokenizer is trained with SentencePiece (Apache 2.0); nothing GPL is used. The training code lives in `tools/relax-model/`, outside the compiler and its build, with its configuration and dataset version recorded beside each set of weights. Weights are published as release assets, not committed, as stories15M's are.

The model's size is found by measurement, not chosen in advance. The smallest size whose acceptance rate (candidates that prove) and speed-up rate (candidates that prove and improve a counter) meet the bar of section 5 is the one shipped, because `pia-relax` runs it on a developer's machine.

### 4. Decoding is constrained by Pia's grammar

`pia-relax`'s `local` backend samples with a mask: at each step, only tokens that keep the output a prefix of a parseable Pia function (a `let` with its contracts and body) are allowed. The mask comes from the reference grammar and the parser, not from the model. It cuts the samples that would fail before reaching the verifier, so the budget goes to candidates that can prove. Whether the mask also enforces the hint rules of ADR 0108, section 3 (calls only to proved code) or leaves them to piac is measured; piac checks them in any case.

### 5. When it ships

The `local` backend uses the trained model when it meets both:

- **Acceptance**: on a held-out set of sites from modules not in its training data, its acceptance rate per site is at least the bootstrap model's through the `command` backend, with the same number of samples per site.
- **Usefulness**: the hints it produces that prove give a counter improvement on at least as many sites as the bootstrap model's.

Both are measured by `pia-relax` itself, and the numbers are published with the weights. Until then, `local` can still run any model in `Pia.Llm`'s architecture that a user provides.

### 6. Episodes are REPL sessions

Each training and evaluation episode is a `pia mcp` session driven through `:relax` (ADR 0108, section 7): the site is loaded, the model's candidates are cells, and the session's JSON events (proved, failed goal with its counterexample, counter change) are the verdicts. Every example in the dataset is stored as a replayable session, so a new piac replays the dataset and drops or migrates what no longer proves. [ADR 0110](0110-fine-tuning-an-open-coding-model-to-port-to-pia.md), section 8, gives the same rule for porting, and how many isolated sessions in one process (0.2.0) make rollouts cheap.

### 7. Trust

The model, its weights and its training are on the untrusted side, as every backend is (ADR 0108, section 5). A program built with hints from it trusts nothing new: each hint is proved by piac. So the model needs no proof of its own behaviour. What `Pia.Llm` proves about running it (bounds, no NaN, shapes) protects `pia-relax` from crashing, which is all it needs.

## Consequences

- A Pia toolchain can propose its own optimisations with no network access and no external service, from a model it runs and partly proves.
- The verifier's verdicts become a lasting asset: every run of `pia-relax` makes the next model's data.
- `Pia.Llm` gets a second, real workload beyond the 0.1.0 demo, and any architecture change the model needs is a library improvement with its proofs.
- Training is a new kind of artefact in the repository: code outside the build, datasets with provenance, weights as release assets. Their licences are recorded with them.
- If a small model does not meet section 5's bar, the `local` backend still runs other models, and ADR 0108's other backends are unaffected.

## Steps

Sized by complexity (S a contained change, M a new piece of design or a broad change in one area, L unknown until measured):

1. **Logging in `pia-relax`** (S): every candidate, verdict, failed goal and counter change, with its source, in a dataset format. Needs ADR 0108 step 3.
2. **The bootstrap dataset** (M): `pia-relax run` over the repository with a frontier model, and the dataset's provenance record.
3. **The tokenizer and the first model** (L): train the tokenizer on Pia source and a small model on the dataset, export both, and load them in `Pia.Llm`.
4. **Constrained decoding** (M): the grammar mask in the `local` backend, and its measured effect on acceptance.
5. **Self-improvement rounds** (L): sample, verify, measure, retrain, until section 5's bar is met or the rounds stop improving.
6. **Publishing** (S): weights, tokenizer and numbers as release assets, and the `local` backend's default.

Each step updates `docs/relaxation.md`; step 6 also `docs/library.md` if `Pia.Llm` changes.

## Open questions

1. **Sharing logs.** Whether projects other than this repository should be invited to contribute `pia-relax` logs, and under what terms.
2. **One model or more.** Whether one model covers every kind of relaxation, or float relaxations and context clones are better served by separate, smaller ones.
