# 107. A callee may be relaxed, at one caller, to what that caller's contract needs: a proved clone, never the callee itself

Date: 2026-12-03

Status: Proposed

Release: 0.3.x (Dean, 2026-12-03), beside the SQL DSL, whose queries are the boundaries section 8 is about; a series item, not a gate of the 0.3.0 tag ([ADR 0082](0082-release-0-3-0-gates.md), amendment of 2026-12-03).

Builds on [ADR 0004](0004-strongest-guarantee-by-default.md) (the strongest guarantee is the default), [ADR 0012](0012-floating-point-reassociation.md) and [ADR 0038](0038-float-kernels-against-real-theories.md) (float licences and tolerance contracts), [ADR 0069](0069-pure-and-impure-functions.md) (computed purity), [ADR 0076](0076-transparent-exports.md) (transparent exports and the whole-program mode) and [ADR 0098](0098-optimising-from-proved-facts.md) (the optimiser uses only proved facts). The design, the definitions and the Lean proofs are on [Relaxing a callee to what its caller needs](../relaxation.md).

## Context

Dean asked (2026-12-03) whether a caller's contract, which decides what is observable through it, lets the compiler relax the guarantees of the functions it calls:

```text
let a (x) (y) : z ensures ...
let b (x) : y requires ... ensures ...
= a x x
```

> It seems b's post-conditions trump a's postconditions, and therefore we can be more aggressive with optimisations in the body of b. In fact, we should be able to relax most of the constraints to allow for more aggressive optimisations.

Today the optimiser uses what a proof established (ADR 0098), but every function is compiled once, to its own contract, for all its callers. A strict `dot` stays strict inside a caller whose contract is only a tolerance, because `dot`'s other callers need its exact result. `@fp` on `dot` would vectorise it for every caller and weaken it for every caller. Inlining does not help: after inlining, LLVM sees no contracts, and reassociating across a call between licensed functions is the unsoundness #627 reports.

`tests/lean/Relax.lean` models the verifier's call rule, as `CallRule.lean` does, and proves when a relaxation is sound, when it can be seen, and what it costs. The theorems are listed on the design page.

## Decision

### 1. A relaxation is a clone checked by two kinds of goal

For a call from `b` to `a`, a relaxation is a contract `D` that `a`'s contract refines where `b` calls: `D` may require more (what `b` knows at the call) and ensure less. It is used only when both hold:

- **The subsumption goal:** `b` proves its own contract with `D` in place of `a`'s contract at that call. Only the goals after the call depend on its result, so only those are proved again, and the proof cache keeps them.
- **The clone's goals:** a fresh private function, the clone, proves `D`, with `a`'s rank in the call graph and `a`'s `decreases` measure, so it terminates.

`b` then calls the clone. `a` is unchanged, and so is every other caller of `a`: relaxing `a` in place breaks them (`in_place_unsound`). `relax_verified` proves the result is a verified program with every original contract kept, so relaxations compose one call edge at a time. `identity_relaxes` proves `a`'s own body is always a valid clone, so the check never makes a build fail: if no candidate proves, `b` calls `a`.

### 2. What may not be relaxed

- **Effects outside the caller's contract.** A call that does I/O, calls an `extern`, touches an atomic or module state, or writes memory `b`'s `ensures` does not describe exactly keeps `a`'s postcondition. Its precondition may still be strengthened.
- **Calls within a recursive group,** at first. The theorem allows them, but `D` for a cycle is a fixed point and nothing needs it yet.
- **Anything resting on a trusted or unproved goal.** A relaxation is a fact in ADR 0098's sense, resting on the subsumption goal and the clone's goals by id, and follows ADR 0098's policy: proved only by default, trusted under `--optimise-from=trusted`, unproved never.
- **Contracts anyone else can see.** `b`'s interface and ABI are unchanged, and so are `a`'s.

### 3. Facts at a relaxed call are the clone's

The clone's result need not meet `a`'s `ensures` (`stale_fact`). So the facts codegen emits after the call, from #684 and ADR 0076 section 6, come from `D`, and every ADR 0098 fact in `b` that rests on a goal proved again names the new goal. An `llvm.assume` of `a`'s `ensures` after a call to the clone would be undefined behaviour.

### 4. Invisible relaxations are on by default; visible ones need `@relax` on the caller (Dean, 2026-12-03)

Two kinds of relaxation change nothing anyone can observe:

- **Context clones.** `a`'s body with `b`'s facts at the call as extra `requires`, and `a`'s `ensures`. It computes what `a` computes on every argument `b` passes. ADR 0098's facts and #685's probes then work inside it with `b`'s knowledge.
- **Relaxations under a functional caller.** When `b`'s contract determines its result, the relaxed `b` returns what the original did (`functional_invisible`). At first a functional caller is recognised only by the form `ensures result = e`.

These are optimisations in the ordinary sense and are on at `-O1` and above.

Any other relaxation can change what `b` returns, within its contract (`relax_visible`). For floats that is the usual case: a reassociated sum has other bits. ADR 0004 makes strict IEEE the default and requires a weaker guarantee to be asked for in the source. So a visible relaxation needs an opt-in. Dean chose (2026-12-03) a new attribute on the caller: **`@relax` on `b` lets the compiler use relaxed clones of `b`'s callees at `b`'s calls**, wherever `b`'s proof still holds. It is separate from `@fp`: `@relax` changes only the callees' clones, and `b`'s own operations stay strict unless `b` also carries `@fp`. A licensed clone is compiled under `@fp(reassoc, contract)`, because `@relax` on its caller allows it, not because the caller is licensed. `dot` stays strict for its strict callers, and vectorises inside a `score` marked `@relax`. Like `@fp`, the attribute goes after the result type, and it is shown in `b`'s interface, because it says `b`'s results may differ between builds within its contract; it is not part of what callers prove against, so it does not change the interface hash's meaning for them.

### 5. Candidates are tried in a fixed order, and the first that proves is kept

For each call, in program order, the compiler tries candidate clones, cheapest first, and keeps the first whose goals prove, under a probe budget like #685's:

1. a licensed clone, allowed by the caller's `@relax`, compiled under `@fp(reassoc, contract)` and with the context clone's `requires`, whose `D` replaces each float `ensures` with the bound the verifier derives for the licensed body (ADR 0038, F6);
2. a context clone;
3. `a` itself.

With two relaxed calls there is no weakest choice (`no_weakest`): an error budget can go to either call but not to both. The compiler does not search over splits. A build is deterministic, and an author who wants another split states it with an intermediate `let` and its own contract.

### 6. Where it runs

A clone needs `a`'s body and the verifier. So relaxation runs within a module; across modules for transparent exports (ADR 0076, section 1), whose bodies are already in the interface hash; and under `--whole-program` (section 6). LTO cannot relax, because contracts are erased before it runs.

### 7. Who proposes a relaxation does not matter; only the verifier decides

The candidates in section 5 come from the compiler, but nothing in the proof depends on that. `oracle_sound` proves that a pipeline taking candidates from any source, and keeping the first one a sound oracle accepts, keeps every contract whatever was suggested; `oracle_verified` that it leaves a verified program for the next call. `unsound_oracle_breaks` shows the oracle cannot be skipped. So the rule is fixed now, before anything else proposes relaxations: a suggester, whether a search, a profile or an LLM, is untrusted and may propose only. Only the verifier, or a proof checker for a proof the suggester supplies (ADR 0061), may accept. An accepted relaxation is recorded like any other, with its goals, whatever proposed it. Building a suggester is not part of this ADR: [ADR 0108](0108-relaxation-hints-from-a-tool-written-in-pia.md) proposes `pia-relax`, a separate tool written in Pia that writes hints piac checks.

### 8. An idiom and two lints, not a rule (Dean, 2026-12-03)

Relaxation is only as useful as the intent written at a boundary: a function whose contract restates its implementation leaves nothing between what it does and what its callers need. Dean asked (2026-12-03) for this to be an idiom with lints that point at the performance it leaves on the table, not a rule. A DSL built from Pia metaprograms always has a boundary, the function each construct expands to, so the idiom applies to DSLs as it does to hand-written code.

- **The idiom: state the intent at the boundary.** A function that is a boundary of meaning, such as a DSL construct's expansion, a query, or a library entry point, states what its callers rely on (`same multiset`, `~= e within t`, `holds m k v`) and not how it computes it. A metaprogram that generates such a function generates that contract with it, and may generate `@relax` where the construct's meaning allows several results. It goes in `docs/idioms.md` and the `pia-idioms` skill when step 2 lands.
- **`relax_candidate`**, at a caller: a call where a relaxed clone would prove, but only as a visible relaxation the caller has not opted into. It names the call, the clone's kind and what it would allow: "add `@relax` to `score`: `dot` could be reassociated and vectorised here".
- **`exact_contract`**, at a callee: a function whose `ensures` fixes its result exactly, where every caller the build sees proves with something weaker. It names the weakest form the callers need, as a suggestion for the intent to state.

Both need proofs, so like `costly_goal` they come from piac after verification, not from the syntax-only lints, and they run on the candidates relaxation already tries, under the same budget, so they cost nothing extra. `@allow(name)` and `--no-lint=name` silence them as any lint. The names are provisional.

### 9. What it reports

`--trust-report` lists each relaxed call: the caller, the callee, the clone's kind, and the licence that allowed it. `--verify-stats` counts candidates tried and kept, and their solver cost, beside #685's probes. Each clone is a function with its own DWARF entry, and `.debug_pia_facts` records the relaxation with the other facts (ADR 0098, section 6). The certificate lists the clones' goals and the subsumption goals like any others.

## Consequences

- Strict library code gets fast inside callers that do not need it strict, without weakening it for anyone else. This is the per-caller form of ADR 0012's licence, which it lacked.
- #627 is settled: reassociation across a call between licensed functions is a relaxation of the callee at that call. Where the caller's subsumption goal proves with the callee's order-free bound, no fence is needed; elsewhere the fence stays.
- Proving costs more. Each candidate costs the goals after the call in `b` and the clone's goals. The budget caps it, the cache keeps it, and ADR 0099's counters measure it on every PR.
- Code grows by one clone for each relaxed call. A clone that is identical to an earlier one for the same `D` is shared.
- `b`'s object depends on `a`'s body as well as its contract, as an inlined body does. Within a module they are rebuilt together; across modules the body is already in the interface hash.
- Results of a `@relax` caller change when a callee is relaxed. That is what the attribute says, and the trust report shows where.

## Steps

1. **Context clones** within a module, on acyclic call edges, with facts and probes inside the clone. Tests: an arm of `a` that `b`'s context rules out is gone in `b`'s clone and kept in `a`; `a`'s other callers are unchanged.
2. **`@relax` and licensed clones**: the attribute in the parser and the interface, the keyword in the `pia-language` skill and the docs, with the subsumption goal and the derived bound, and the #627 fence dropped where the goal proves. Tests: a strict `dot` called from a `@relax` `score` vectorises in `score`'s clone and stays in order in `dot`; a caller whose tolerance is too tight keeps `dot`; a codegen benchmark run.
3. **Functional callers**, `ensures result = e`, with pruned clones.
3a. **The idiom and the lints** (section 8): `relax_candidate` with step 2, `exact_contract` with step 3, each in `docs/idioms.md`, the `pia-idioms` skill and `src/syntax/Lint.cpp`'s list of names.
4. **Across modules**, through transparent exports and `--whole-program`, and demand propagated from the roots of the call graph down.
5. **Library alternatives** of a weaker contract, chosen by entailment (ADR 0034). Its own ADR first.

Each step updates `docs/codegen.md`, `docs/relaxation.md` and the `piac-build` skill.

## Open questions

1. **Recognising a functional caller** by the form `ensures result = e` only, or by a goal asking whether two results can differ.
