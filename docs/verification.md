# How verification works

`piac` does not compile a program until it has proved it. This page explains what it proves, how, and how to read its reports. The [verifier notes](verifier.md) have the details of the encoding.

## Goals

A *goal* is a fact the compiler must establish. Some come from your contracts, and the rest come from the code itself:

| Goal | Raised by |
| --- | --- |
| no overflow | `+ - * /`, the bit operators and shifts in the default `@overflow(proof)` mode, and every narrowing conversion |
| nonzero divisor | every `/`, `%` and `mod` |
| shift amount | every `<<` and `>>`: the amount is at least 0 and less than the width of the shifted value |
| in bounds | every `xs.[i]`, read or written, and every slice `xs.[a .. b]` |
| precondition | every call, for each of the callee's `requires` |
| postcondition | every return, for each `ensures` |
| assertion | every `assert` |
| loop invariant and measure | each loop's `invariant` and `decreases` |

`piac --verify` prints one line per goal, in program order, then a summary. This function raises three goals, one for each operation:

<!-- example: scale.pia -->
```ocaml
let scale (xs : [u16]) (i : usize) (k : u16) : u32
  requires i < len xs
= xs.[i] * k / 2
```

```console
$ piac --verify scale.pia
scale.pia:3:3: proved: the index is within bounds [presburger]
scale.pia:3:10: proved: '*' does not overflow u32 [intervals]
scale.pia:3:14: proved: the divisor is not zero [intervals]
scale.pia:3:14: proved: '/' does not overflow u32 [intervals]
4 proved, 0 failed, 0 skipped
```

Every line has the source location, the claim, and the method that settled it. A goal is **proved**, **failed** (with a counterexample when the solver has one), or **skipped** when this version of the verifier cannot decide it yet.

## Intervals first, then Z3

Most goals are easy, and the verifier settles those without a solver. Each value has a range: its type, narrowed by constants, widening conversions and arithmetic. If `a : u8` and `b : u8`, then `a + b` lies in `[0, 510]`, so it fits in a `u16`. A goal proved this way is marked `[intervals]`:

<!-- example: mac.pia -->
```ocaml
let mac (a : u8) (b : u8) (c : u16) : u32 = a * b + c
```

```console
$ piac --verify mac.pia
mac.pia:1:47: proved: '*' does not overflow u32 [intervals]
mac.pia:1:51: proved: '+' does not overflow u32 [intervals]
2 proved, 0 failed, 0 skipped
```

Everything else goes to Z3. Each remaining goal becomes one query: the function's parameters with their types' ranges, its preconditions, the operations up to the goal, the goals before it (each is proved in its own query, so this is sound), and the *negation* of the goal. If Z3 finds that query unsatisfiable, no input can break the goal, and it is proved. If Z3 finds a model, the model is an input that breaks it: the counterexample.

The query is built in MLIR's `smt` dialect, exported to SMT-LIB and solved by Z3 inside the compiler. `piac --dump-smt` prints each one.

## Reading a counterexample

A counterexample names the function's parameters, using `p.r` for a field of a record and `len xs` for the length of a slice. For an overflow it adds the exact `result` that did not fit, and for an index the `index` and `length`.

<!-- example: bounds.pia -->
<!-- expect: fail -->
```ocaml
let second (xs : [u8]) : u8 = xs.[1]
```

```console
$ piac --verify bounds.pia
bounds.pia:1:31: failed: the index is within bounds
  counterexample: len xs = 0, index = 1, length = 0
0 proved, 1 failed, 0 skipped
```

An empty slice breaks the index, and so would any slice shorter than two elements. The fix is to say what the function needs, which moves the obligation to every caller:

```ocaml
let second (xs : [u8]) : u8
  requires len xs >= 2
= xs.[1]
```

## Contracts are the interface

When one function calls another, the verifier does not look inside the callee. It proves the callee's preconditions with the arguments substituted, then assumes its postconditions about the result. So each function is proved once, on its own, and a call is only as strong as the contract it calls.

<!-- example: calls.pia -->
<!-- expect: fail -->
```ocaml
let plus (a : u8) (b : u8) : u8
  requires a + b <= 255
  ensures result = a + b
= a + b

let plus3 (a : u8) (b : u8) (c : u8) : u8 = plus (plus a b) c
```

```console
$ piac --verify calls.pia
calls.pia:4:5: proved: '+' does not overflow u8 [presburger]
calls.pia:3:3: proved: the postcondition holds [presburger]
calls.pia:6:51: failed: the precondition of 'plus' holds
  counterexample: a = 255, b = 255, c = 0
calls.pia:6:45: failed: the precondition of 'plus' holds
  counterexample: a = 3, b = 252, c = 255
2 proved, 2 failed, 0 skipped
```

Both calls fail: the inner one when `a + b` is too big, and the outer one when the inner sum plus `c` is. Adding `requires a + b + c <= 255` to `plus3` proves both, the inner call from it directly and the outer one from it and `plus`'s postcondition. This is the same assume-guarantee rule that modules will use across files, where a module is proved against the interfaces it imports and never against another module's code.

## Spec functions say what code means

A contract often needs to name an idea, such as "the larger of two values" or "how many elements equal `v`". A spec function does that. It is pure and total, it can be used in contracts, and the verifier knows its definition, so a caller can prove things about it. Codegen erases it.

```ocaml
let spec max (a : u8) (b : u8) : u8 = if a < b then b else a

let larger (a : u8) (b : u8) : u8
  ensures result = max a b
= if a > b then a else b
```

A recursive spec function needs a `decreases` measure, and each call is unfolded once. Facts that need induction, such as one about every prefix of an array, are lemmas: functions that return unit, proved once and erased from code, whose postcondition holds after each call. A recursive lemma is a proof by induction ([verifier.md](verifier.md#spec-functions-and-lemmas)).

Specifications can also use two types that code cannot: `int`, an integer with no bounds, and `real`, an exact real number. Nothing in them overflows, so a contract can state what a machine type cannot hold, and the verifier hands them to Z3 as its `Int` and `Real` ([verifier.md](verifier.md#spec-only-int-and-real)):

```ocaml
let lemma wide (a : u64) (b : u64) : unit
  ensures int a * int b <= 340282366920938463426481119284349108225
= ()

let halve (x : u8) : u8
  ensures real result <= real x / 2.0 && real x / 2.0 < real result + 1.0
= x / 2
```

## What it means for code generation

Codegen runs only when no goal has failed. It erases every contract and everything only contracts used, such as quantifiers and `old`. A proved index needs no bounds check and a proved addition needs no overflow check, so the machine code has none. Proved facts are also what lets LLVM vectorise loops safely.

A skipped goal is not proved either, so `piac` refuses it too, and `piac --verify` fails, unless `--allow-unproved` accepts that case. Today that means a `while` loop or a recursive call with no `decreases` measure; see [Status](status.md).

## Where it goes next

- **Presburger arithmetic for more of the optimiser.** MLIR's Presburger library already decides affine goals, such as subscripts like `xs.[2*i + 1]`, aliasing between buffers and a `spread`'s ownership, between intervals and Z3 ([verifier.md](verifier.md#presburger)). Dependence distances for the vectoriser, and FPL's sample point as a counterexample, come next ([ADR 0020](adr/0020-presburger-for-affine-goals.md)).
- **Modules and proof certificates.** Each compiled module carries a certificate naming the hashes of the interfaces it was proved against, the Pia ABI version and the piac and Z3 versions that proved it, and `pia-cert check` refuses a stale or mismatched one ([ADR 0010](adr/0010-modules-interfaces-and-proof-certificates.md), [ADR 0073](adr/0073-prover-identity-abi-version-and-advisories.md)). Advisories that revoke proofs made by a faulty piac come next.
