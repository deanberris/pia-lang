# 112. Core tuples: a function returns several values, and `let` takes them apart

Date: 2026-12-03

Status: Proposed. Dean answered both questions on 2026-12-03: tuples land in 0.1.1, as an exception to the minor-release rule, and result elements may be named (see "Answers").

Builds [ADR 0040](0040-cpp23-standard-library-in-pia.md), section 9, and [ADR 0051](0051-variadic-generics-and-foreign-varargs.md), section 1 and step 2, which decided that tuples are a core type and never built them. Touches [ADR 0028](0028-error-propagation-and-cleanup.md) (`?`), [ADR 0030](0030-published-object-layouts.md) (layouts and the ABI), [ADR 0042](0042-lifetimes-liveness-and-escape-analysis.md) and [ADR 0103](0103-loans-end-at-writes-unless-kept.md) (loans), and [ADR 0092](0092-maps-and-sets.md) (maps).

## Context

Dean (2026-12-03): "we need core tuples so we can at least do multiple value returns so that we can say:

```
let e, inserted = insert m k v ?
```"

He had just decided that `insert` on every map returns the entry it found or made, `Pia.Mem.Map.spot`, rather than a `bool`, so that `let e = insert m k v ? in e <- v2` works on every map. Whether `k` was already there is the second thing a caller wants back, and today it can only ride inside the record, as `e.found`.

Tuples are designed but not built:

- [ADR 0040](0040-cpp23-standard-library-in-pia.md), section 9 (Dean, 2026-11-22): `(a, b, c)` is a value and `(u8, str, bool)` its type; `()` is `unit`; there is no one-element tuple; access is `t.0`, checked when compiled; a tuple is an anonymous record with fields `0`, `1`, ..., with a record's layout, ownership, modifier, borrow and contract rules; equality, order and hashing are structural; foreign code sees the C struct of its elements. Structured bindings are `let (a, b) = ...`, told apart from a function literal by the `=>`.
- [ADR 0051](0051-variadic-generics-and-foreign-varargs.md), section 1, restates it as the first step towards packs, and its step 2 ("core tuples") has not been started.
- [grammar.md](../grammar.md) lists tuple types, values and patterns under "Not yet in the grammar", and says "Pia has no tuple destructuring in `let` today".
- The library already works around the gap: `Pia.Mem.Map.entry` is a `{ key; value }` record "until Pia has tuples", and `spot` carries `found` because a function cannot return a second value.

Two things the earlier ADRs did not settle are what this one adds: how a function's several results read in its signature and contracts, and Dean's parenthesis-free `let e, inserted = ...`. It also says, for each part of the compiler that a tuple crosses, what a tuple does there, since a multiple return crosses all of them: `?`, the verifier, loans, and the ABI.

Prior art: OCaml and F# allow `let a, b = f x` without parentheses, and both return several values as a tuple, so a multiple return is not a separate feature. Go has multiple results that are not values (they cannot be stored or passed on whole), and named results. C++17 has structured bindings over `std::pair` and `std::tuple`, which are library types. Rust's tuples are core, its `let (a, b) = ...` needs the parentheses, and it has no named results. Swift has labelled tuple elements that are part of the type.

## Decision

### 1. Tuples as ADR 0040 and ADR 0051 specified them

Everything in ADR 0040, section 9, and ADR 0051, section 1, stands. In brief: `(e, true)` is a tuple value, `(spot, bool)` its type, and since types are values the two share one syntax, decided by Sema as for any other type-or-value (grammar.md, rule 6). `()` is `unit`, `(x)` is `x`. `t.0` and `t.1` read the elements, and `t.2` on a pair is a type error, not a proof goal. A tuple is the anonymous record whose fields are named `0`, `1`, ..., and two tuple types with the same element types are the same type. A buffer of tuples, `[(u32, f32)]`, is one buffer per element.

A tuple value always has its parentheses. Commas already separate attribute arguments, captures, `with` lists and import lists, and a tuple without parentheses would be read differently in each of them. Only a pattern may leave them out (section 2).

### 2. `let` takes a tuple apart, with or without parentheses

```ocaml
let e, inserted = insert m k v ? in
let (lo, hi) = bounds xs in
let (q : usize), r = divmod a b in
let (x, _), y = nested in
```

- **A pattern after `let` is a name followed by a comma**, or a parenthesised list with a comma, ended by `=`. `let (x) => ...` and `let (x : u8) : u8 => ...` stay function literals: the parser tells them apart by what ends the head, `=` or `=>`, as ADR 0040 planned. `let e, inserted = ...` cannot be anything else today, so it needs no lookahead past the first comma.
- **The same patterns go in `match` arms**, `| (a, b) -> ...`, where they may be refutable (`| (0, _) -> ...`). A `let` pattern is irrefutable: names, `_`, typed names `(q : usize)` and nested tuples only. A literal in a `let` pattern is an error that says to use `match`.
- **Each name follows the rules of a single `let`.** No shadowing ([ADR 0022](0022-metaprogram-hygiene.md)), so every name must be fresh. Modifiers go on the name's own annotation: `let (buf : mutable [u8]), n = ...`. A name of a `@linear` element is consumed like any linear local, and `_` on a `@linear` element is an error, since nothing would consume it. `_` on an element whose type must be used (`result`) is an error for the same reason.
- **Arity and element types are checked when compiled.** `let a, b = t` on a triple is a type error.
- **There is one binding form still.** A tuple pattern is the left side of a `let`, not a new keyword or binder ([ADR 0002](0002-single-let-binding-form.md)).

### 3. A function returns several values by returning a tuple

There is no separate multiple-return feature: a function that returns two values returns a pair, and the caller takes it apart with `let` or keeps it whole.

```ocaml
let divmod (a : u32) (b : u32) : (q : u32, r : u32)
  requires b > 0
  ensures a = q * b + r && r < b
= (a / b, a % b)
```

- **A result tuple may name its elements**, `: (q : u32, r : u32)`. The names are binders for the function's own contracts, as parameter names are: `ensures r < b` means `ensures result.1 < b`. They are not part of the type, so `(q : u32, r : u32)` is `(u32, u32)`, two functions whose results differ only in names have the same type, and a caller picks its own names when it takes the result apart. Naming is optional, and `result.0` always works. This reuses the parameter form `(x : t)`, so it adds no keyword (Dean, 2026-12-03).
- **Inside `result`**, `: result (e : spot, inserted : bool) oom`, the names bind in the contract's `match result with | Ok (e, inserted) -> ...` arm too, so a contract can name them once in the signature or again in the arm; the arm's pattern wins where both are written.
- **A function value's arrow type takes a tuple result like any other**: `(f : u32 -> (u32, u32))`.

### 4. Contracts and proofs see the record they already know

A tuple reaches the verifier as the anonymous record it is, through the paths records already take, so it costs no new encoding and no new kind of goal:

- `t.0` is a field read. `(a, b) = (c, d)` is `a = c && b = d`, as record equality is.
- `let a, b = t` adds the facts `a = t.0` and `b = t.1` and no goals. A postcondition about `result.1` reaches the caller's `inserted` through that fact, so `ensures inserted = not (old (has m k))` proves the caller's `if inserted then ...` branch exactly as a `bool` result would.
- Named results are spellings of `result.N`, substituted before the goal is built, so a named and an unnamed contract give the same goal and share a proof-cache entry ([ADR 0032](0032-parallel-sliced-cached-proving.md)).
- Structural `Eq`, `Ord` and `Hash` instances are written once, generically over the elements, and their laws are proved once for that definition ([ADR 0043](0043-generic-definitions-proved-once.md)), not per tuple type.

### 5. `?` unwraps the result, then the pattern takes the tuple apart

In `let e, inserted = insert m k v ?`, the `?` applies to `insert m k v`, as `?` always applies to the application before it, and the pattern takes apart the `Ok` payload. On `Err`, `?` propagates to the scope's handler as it does today ([ADR 0028](0028-error-propagation-and-cleanup.md)), and nothing is bound, so a `@linear` element can never be left half-consumed on the error path. `defer` and handlers need no change: they see a `result (spot, bool) oom` as they see any `result t e`.

A tuple of results, `(result a e, result b e)`, is not a result, and `?` does not apply to it; each element is unwrapped on its own, `let (x, y) = pair in let a = x ? in ...`. Combining several results into one is a library function over packs (ADR 0051, step 5), not a change to `?`.

### 6. Each element carries its own loans

A tuple element may be borrowed: `: result (e : borrowed(m) spot, inserted : bool) oom`. A tuple holds the loans of all its elements, and taking it apart hands each loan to the name that takes the element:

- After `let e, inserted = insert m k v ?`, `e` keeps `m` lent until its last use ([ADR 0042](0042-lifetimes-liveness-and-escape-analysis.md)) or a write to `m` ends the loan ([ADR 0103](0103-loans-end-at-writes-unless-kept.md)), while `inserted` is a plain `bool` with no loan, so it can be read after `m` changes.
- A tuple kept whole holds all its elements' loans until the tuple's last use, as a record does.
- `t.0` moves the element out when its type is not copyable, and then `t` cannot be used whole again, which is the record rule. Taking a tuple apart moves every element, so it never leaves a partial move behind.

For the maps this means the spot that `insert` and `entry` return becomes a real loan when tuples land: `e <- v2` goes through `put_at`, whose `@keeps` keeps the loan alive, and any other write to `m` between `insert` and `e <- v2` is an error when compiled, where today it is only a failed proof. That is the loan Dean described, and it lands with tuples in 0.1.1.

### 7. ABI and layout: a tuple is the C struct of its elements

- **Layout.** A tuple's layout is the record layout of its elements, chosen and published as for records ([ADR 0030](0030-published-object-layouts.md)), so a changed element type changes the published layout and fails to load until relinked. `result (spot, bool) oom` is laid out as any `result`: the tag, then the payload, which is that struct.
- **Parameters.** A tuple parameter is passed as its elements, in order, as a record parameter is ([codegen.md](../codegen.md#calling-pia-from-c)).
- **Results.** In the first step a tuple result is written through a pointer to the C struct of its elements, the last argument, as a record result is today; a tuple that flattens to one scalar returns that scalar. Step 6 then returns any record or tuple of at most two integer or pointer words in registers, as clang does for such a struct on x86_64 System V (`rax:rdx`) and Apple arm64 (`x0:x1`), so `(usize, bool)` costs no store and load. That changes the C signature of existing record results, so it is a published-layout change that ADR 0030 already handles, and it is measured by the codegen benchmarks before it lands.
- **C headers and debug info.** The header generator names a tuple's struct from its element types, `pia_tuple_usize_bool`, with fields `_0`, `_1`, so the same tuple type has one C name wherever it appears. DWARF shows it as that struct (#658).
- **Pia IR and module interfaces** spell a tuple type by its element types, so two modules that both write `(usize, bool)` agree on the type without importing each other ([ADR 0079](0079-pia-module-format.md)).

### 8. What the maps return

- **Until tuples land**, every map's `insert` returns `result Pia.Mem.Map.spot oom`, as Dean decided. On `Ok e`, `k` is at `e.at` afterwards, and `e.found` says whether `k` was there before this insert. `put_at` branches on the slot rather than on `e.found`, so `e <- v2` after an insert always overwrites (agreed with the hash map thread on 2026-12-03). Sets keep returning `bool`, since there is no value to write through an entry.
- **When tuples land, still in 0.1.1**, `insert` returns `result (e : borrowed(m) spot, inserted : bool) oom`, where `inserted` is true when `k` was not there, and the spot it returns always has `found = true`. `entry` keeps returning a spot, since it does not insert. `Pia.Mem.Map.entry k v` becomes `(k, v)`, so `from_entries` takes `[(k, v)]`.
- **No migration rule.** Maps and sets were not in 0.1.0 (its `lib/Pia/Mem` has only `Alloc`, `Box` and `Vec`), so no released source uses `insert`, `spot` or `Map.entry`. The library and tests that use the interim spot form are rewritten in the PR that lands tuples (`e.found` to `not inserted`). Tuples themselves break nothing: `(a, b)` and `let a, b` are parse errors in 0.1.0. That PR says so with a `no-migration:` line.

## Implementation steps

1. **Syntax.** Tuple types, values and patterns in the parser, `let a, b = ...` and `let (a, b) = ...` told apart from function literals by `=`/`=>`, named result elements, `t.0`; grammar.md, with the "Not yet in the grammar" line removed. No existing source changes meaning, since `(a, b)` and `let a, b` are parse errors today.
2. **Sema.** Tuple types as anonymous records with structural identity, `t.N` checked, irrefutable `let` patterns, arity and `_` rules, named results bound in contracts.
3. **IRGen and the verifier** through the record paths: tuple values, destructuring as field reads with their facts, `?` on a tuple payload (genTry), per-element loans and moves.
4. **Codegen and the ABI**: layout, parameters, pointer results, the C header name, DWARF.
5. **Structural `Eq`, `Ord` and `Hash`**, proved once.
6. **Register results** for records and tuples of up to two words, measured by the codegen benchmarks.
7. **Library**: map `insert` to `(spot, bool)`, the spot as a loan, `Map.entry` to `(k, v)`, `no-migration:` in the PR, since none of it was released; `tests/verify/tuples.pia`; the `pia-language` syntax table, `pia-porting`'s feature map, `docs/tour.md`, `docs/features.md` and `docs/status.md`.

Steps 1 to 5 and 7 make the feature and ship in 0.1.1, an exception Dean made to the rule that language changes go to a minor release, so that the maps ship with `let e, inserted = insert m k v ?` rather than changing again in 0.2.0. Step 6 is a performance step and may follow in 0.2.0, since it changes the C signature of existing record results.

## Consequences

- `let e, inserted = insert m k v ?` works, and multiple returns are ordinary values that can be stored, passed, compared and put in buffers, unlike Go's.
- No new keyword, and one binding form still: a tuple is a value, and a pattern is the left side of a `let`.
- The verifier, loan checker and codegen reuse their record paths, so the new cost is mostly in the parser and Sema, and tuples prove as cheaply as records do.
- Records that exist only to return two values, such as `Map.entry`, can go before any release depends on them.
- Returning small records in registers (step 6) changes the C signature of existing functions with record results, so C callers relink against the new published layout.
- ADR 0051's packs (steps 3 to 6) can start, since a pack is a tuple.

## Alternatives considered

- **An `out` parameter**, `insert m k v (inserted : out bool)`, which works today. It reads backwards at the call, cannot be ignored with `_`, and is not what Dean asked for.
- **A named record per function**, as `spot` is today. Every multiple return needs a type, a name and field names, and the caller cannot pick its own names.
- **Tuple values without parentheses everywhere**, as OCaml allows. The comma already separates attribute arguments, captures, `with` lists and imports, and a value spelled `a, b` would need a precedence rule in each; patterns are the one place it is unambiguous and the one Dean asked for.
- **Labels in the tuple type**, as Swift has. Then `(q : u32, r : u32)` and `(u32, u32)` would be different types, and the caller's names would have to match the callee's. Names that are binders for contracts only give the readability without that.
- **Go-style multiple results that are not values.** They cannot be passed on or stored whole, and packs need tuples anyway.

## Answers

Dean, 2026-12-03, on decision cards:

1. **Release**: tuples and multiple returns land in 0.1.1, as an exception to the minor-release rule (0.2.0 was recommended).
2. **Named results** for contracts, `: (q : u32, r : u32)`: yes, optional, as binders only, not part of the type.
