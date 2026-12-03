# 107. A callee may be relaxed, at one caller, to what that caller's contract needs: a proved clone, never the callee itself

Date: 2026-12-03

Status: Accepted (Dean, 2026-12-03)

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

Dean then asked (2026-12-03) that relaxation not be framed around floats, which are one example, but around DSLs, networking and the like, and named the canonical case: **non-determinism a caller tolerates by design.** A caller that wants some element of a set, a sample, any free worker or the first reply among replicas has a contract that allows many results, so the callees inside it need not be deterministic, ordered or reproducible. His SQL example is the one that pays most: a `select` feeding a `group by` need not keep table order, because the grouping is a fold that throws the order away, so the scan can run as a fork-join with no ordering guarantees inside it. Other gaps follow the same rule: a stable sort where ties may go in any order, a writer that flushes every frame where only the stream's final contents matter, a parser that builds error text for a caller that answers every error with `400`, and a strict float sum inside a caller with a tolerance.

`tests/lean/Relax.lean` models the verifier's call rule, as `CallRule.lean` does, and proves when a relaxation is sound, when it can be seen, and what it costs. The theorems are listed on the design page.

## Decision

### 1. A relaxation is a clone checked by two kinds of goal

For a call from `b` to `a`, a relaxation is a contract `D` that `a`'s contract refines where `b` calls: `D` may require more (what `b` knows at the call) and ensure less. It is used only when both hold:

- **The subsumption goal:** `b` proves its own contract with `D` in place of `a`'s contract at that call. Only the goals after the call depend on its result, so only those are proved again, and the proof cache keeps them.
- **The clone's goals:** a fresh private function, the clone, proves `D`, with `a`'s rank in the call graph and `a`'s `decreases` measure, so it terminates.

`b` then calls the clone. `a` is unchanged, and so is every other caller of `a`: relaxing `a` in place breaks them (`in_place_unsound`). `relax_verified` proves the result is a verified program with every original contract kept, so relaxations compose one call edge at a time. `identity_relaxes` proves `a`'s own body is always a valid clone, so the check never makes a build fail: if no candidate proves, `b` calls `a`.

### 2. What may not be relaxed

- **Effects no contract models.** An effect is observed through what contracts say about it. Where a theory models it as state, such as a stream's contents (ADR 0050, and 0.2.0's TCP and HTTP/2 theories), a buffer's final contents or a map's model, a clone may change how the state is reached as long as the caller's contract still holds of it: one `writev` in place of two writes and a flush leaves a TCP stream in the same state. The theory decides what is observable, so it must be honest: a datagram socket's theory makes each send an observation, and its sends are not coalesced. An effect no contract models (an `extern` whose contract says nothing of what it does, an atomic outside a protocol, module state without an invariant) is observed exactly, and a call that performs one keeps `a`'s postcondition, though its precondition may still be strengthened. Timing and latency are not in any contract, so a caller that needs a frame on the wire before it returns says so in its contract, and the flush stays.
- **Properties over many runs.** A uniform distribution, constant time or noninterference is not a property of one run, and relaxation does not keep it. A caller that needs one states its randomness or its secrets in the contract (for secrets, ADR 0104's `secret t`), and then a clone must preserve what is stated.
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

Any other relaxation can change what `b` returns, within its contract (`relax_visible`): a sample other than the first element, rows in another order, a different free block, other bits of a float sum. A clone that makes choices at run time, at random or by whichever thread finishes first, is covered too: `relax_any_choice` proves the program verified under every choice, and `Sample` relaxes a deterministic "first element" to random sampling. ADR 0004 makes the strongest guarantee the default and requires a weaker one to be asked for in the source. So a visible relaxation needs an opt-in. Dean chose (2026-12-03) a new attribute on the caller: **`@relax` on `b` lets the compiler use relaxed clones of `b`'s callees at `b`'s calls**, wherever `b`'s proof still holds. It says the caller tolerates any result its contract allows, deterministic or not, and is about no one domain. A DSL generates it where its construct's meaning allows several results: a query without `order by`, a `sample`, a `race`. For floats it is separate from `@fp`: `@relax` changes only the callees' clones, and `b`'s own operations stay strict unless `b` also carries `@fp`, so `dot` stays strict for its strict callers and vectorises inside a `score` marked `@relax`. Like `@fp`, the attribute goes after the result type, and it is shown in `b`'s interface, because it says `b`'s results may differ between builds within its contract; it is not part of what callers prove against, so it does not change the interface hash's meaning for them.

### 5. Candidates are tried in a fixed order, and the first that proves is kept

For each call, in program order, the compiler tries candidate clones and keeps the first whose goals prove, under a probe budget like #685's:

1. **Alternatives declared beside `a`**, in declaration order: functions marked `@relaxes(a)`, each with its own weaker contract and body, which `a`'s library or a DSL built on it offers. An unstable `sort_by` beside the stable one, an order-free `scan` beside the ordered one, a coalescing writer beside the flushing one, a sampling `pick` beside `first`. A DSL's metaprogram generates them with its constructs, because the DSL's author knows which weaker meanings its operators have. A hint from `pia-relax` is the same thing for one call, `@relaxes(b, a)` (ADR 0108). An alternative may call only proved code and the trusted items `a` already rests on, so it cannot bring in an `extern` with a convenient contract.
2. **A context clone.**
3. **A licensed clone, for float code**, allowed by the caller's `@relax`, compiled under `@fp(reassoc, contract)` and with the context clone's `requires`, whose `D` replaces each float `ensures` with the bound the verifier derives for the licensed body (ADR 0038, F6). It is the one alternative the compiler derives by itself, because the float theories already say what reassociation changes.
4. **`a` itself.**

Visible alternatives are tried only where the caller has `@relax`. With two relaxed calls there is no weakest choice (`no_weakest`): the slack in `b`'s contract (an error budget, a freedom to reorder) can go to either call but not to both. The compiler does not search over splits. A build is deterministic, and an author who wants another split states it with an intermediate `let` and its own contract.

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

- Strict library code gets fast inside callers that do not need it strict, without weakening it for anyone else: an ordered scan runs as an unordered fork-join under a `group by`, a deterministic choice becomes a sample, a flushing writer coalesces. For floats this is the per-caller form of ADR 0012's licence, which it lacked.
- Theories become the source of optimisations: what a relaxation may change is what the theories behind the caller's contract cannot tell apart, so a new theory (bags, streams, a map's model) makes new relaxations possible with no change to the optimiser.
- #627 is settled: reassociation across a call between licensed functions is a relaxation of the callee at that call. Where the caller's subsumption goal proves with the callee's order-free bound, no fence is needed; elsewhere the fence stays.
- Proving costs more. Each candidate costs the goals after the call in `b` and the clone's goals. The budget caps it, the cache keeps it, and ADR 0099's counters measure it on every PR.
- Code grows by one clone for each relaxed call. A clone that is identical to an earlier one for the same `D` is shared.
- `b`'s object depends on `a`'s body as well as its contract, as an inlined body does. Within a module they are rebuilt together; across modules the body is already in the interface hash.
- Results of a `@relax` caller change when a callee is relaxed. That is what the attribute says, and the trust report shows where.

## Steps

1. **Context clones** within a module, on acyclic call edges, with facts and probes inside the clone. Tests: an arm of `a` that `b`'s context rules out is gone in `b`'s clone and kept in `a`; `a`'s other callers are unchanged.
2. **`@relax`, declared alternatives and licensed clones**: the attribute in the parser and the interface, `@relaxes(a)` on alternatives, the keywords in the `pia-language` skill and the docs, and the derived bound for float clones, with the #627 fence dropped where the goal proves. Tests across domains: `pick` over a set uses a sampling alternative only under `@relax`; an unstable `sort_by` is used where ties are free and not where the caller needs stability; a strict `dot` vectorises inside a `@relax` `score` and stays in order in `dot`; a caller whose tolerance is too tight keeps `dot`; a codegen benchmark run.
3. **Functional callers**, `ensures result = e`, with pruned clones.
3a. **The idiom and the lints** (section 8): `relax_candidate` with step 2, `exact_contract` with step 3, each in `docs/idioms.md`, the `pia-idioms` skill and `src/syntax/Lint.cpp`'s list of names.
4. **Across modules**, through transparent exports and `--whole-program`, and demand propagated from the roots of the call graph down.
5. **Order-free operators for the SQL DSL** (0.3.x): `scan`, `join` and hash aggregation declare order-free alternatives that run as fork-join `spread`s, used under a `group by` whose aggregates are proved order-independent (a commutative monoid lemma per aggregate), and the query DSL generates `@relax` where SQL leaves the order unspecified. Tests: a select feeding a `count` group runs unordered and gives the same map; a float `sum` group stays ordered unless the query states a tolerance; a query with `order by` keeps the ordered scan.
6. **Effects through theories**, once 0.2.0's stream theories land: a coalescing writer used inside a caller whose contract states the stream's contents, and refused for a datagram socket and for a caller that states the stream is flushed.

Each step updates `docs/codegen.md`, `docs/relaxation.md` and the `piac-build` skill.

## Open questions

1. **Recognising a functional caller** by the form `ensures result = e` only, or by a goal asking whether two results can differ.
