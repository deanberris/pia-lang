# 12. Three ways to license float reassociation and FMA

Date: 2026-11-20

Status: Accepted

## Context

Strict IEEE semantics block reassociation, so tiled and vectorised float reductions cannot be proved equal to their naive specification.

## Decision

Strict IEEE is the default (ADR 0004). Pia supports three opt-in approaches: a per-function `@fp(reassoc, contract)` attribute (contracts proved over reals); a wrapper type such as `fast f32` with a `Numeric` adapter whose proof model uses real addition; and an error tolerance stated in `ensures` with strict IEEE semantics, proved by a rounding-error analysis pass.

## Consequences

- Authors choose where the licence lives: function, type, or contract.
- The tolerance approach needs a dedicated error-analysis pass; bit-precise Z3 floats won't scale.

## Implementation

- **The function licence** is built (M11, #564), with order-free rounding bounds for licensed operations (ADR 0038, step 4, #606).
- **The tolerance form** is built: `a ~= e within b`, and `a ~= e` with a bound derived from the body and published in the interface (ADR 0038, step 6, #611).
- **The licensed type** (2026-11-30) is `@fp` on a distinct type over a float, generic or not: `let fast = let (t : type) => type t @fp(reassoc, contract)`. Its proof model is not exact real arithmetic, which would make every use a trusted item, but the function licence's own: IRGen writes `a + b` on two `fast f32` values as one `arith.addf` on their fields carrying the type's flags, so the verifier proves it with the same order-free bounds, and nothing is trusted. A `Numeric` adapter over it would call a function per operation, and LLVM could reassociate across those calls once they are inlined, which the per-call contracts would not describe; so the operators belong to the type and are written in place, not through an adapter. Tests: `tests/verify/fast_types.pia`, `tests/irgen/fast_type_errors.pia`, `tests/irgen/fast_operand_errors.pia`, `tests/codegen/fast_types.pia`.
- **The tiled matmul** of design.md is built as a metaprogram over scalar register tiles, instantiated for `fast f32` (`tests/codegen/tiled_matmul.pia`, run against C by `tiled_matmul_run_test`); its form on vector registers is #616.
