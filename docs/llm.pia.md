# Walkthrough: the proved model, beside llama2.c

[A proved small language model](llm.md) says what `Pia.Llm.Llama`
proves and how it was checked. This page walks through the forward pass in
the order llama2.c's `run.c` takes it. Each step shows `run.c`'s C
(Andrej Karpathy, MIT licence), then the contract the Pia library proves
for the same step. Then comes a short program that is proved against
nothing but the library's interfaces, the way a caller of the model is
proved.

The programs are checked as part of this site's tests, with every goal
proved, and every command's output on this page is real.

## The interfaces

A program that uses the library imports its modules' interfaces. It is
proved against their contracts and never sees their bodies.
`piac --emit=interface` writes each one from the source alone, without
proving it again: the build has already proved the module.

```console
$ piac --emit=interface -o . lib/Pia/Float/Error.pia
```

```console
$ piac --emit=interface -o . lib/Pia/Float/Exp.pia
```

```console
$ piac --emit=interface -o . lib/Pia/Float/Nn.pia
```

```console
$ piac --emit=interface -o . lib/Pia/Float/Matvec.pia
```

`Pia.Float.Error` is the theory of float error. `near x c b` says that
the real number `x` is within `b` of `c`, and `gamma n` is Higham's
γₙ = n u / (1 − n u), the bound on the error of a sum of `n` terms.

## RMSNorm, then a projection

Every layer starts by normalising the residual stream and multiplying it
by a weight matrix. In `run.c` the two steps are:

```c
void rmsnorm(float* o, float* x, float* weight, int size) {
    // calculate sum of squares
    float ss = 0.0f;
    for (int j = 0; j < size; j++) {
        ss += x[j] * x[j];
    }
    ss /= size;
    ss += 1e-5f;
    ss = 1.0f / sqrtf(ss);
    // normalize and scale
    for (int j = 0; j < size; j++) {
        o[j] = weight[j] * (ss * x[j]);
    }
}

void matmul(float* xout, float* x, float* w, int n, int d) {
    // W (d,n) @ x (n,) -> xout (d,)
    for (int i = 0; i < d; i++) {
        float val = 0.0f;
        for (int j = 0; j < n; j++) {
            val += w[i * n + j] * x[j];
        }
        xout[i] = val;
    }
}
```

Nothing in this C says what happens when `x` is all zeros or huge. `ss`
is then `1e-5`, or it overflows to infinity, and an infinity or a NaN
spreads through every later layer. `Pia.Float.Nn.rmsnorm` makes the
answer part of its contract. If every input is finite and within `bx`,
and every weight within `bw`, then every output is finite and within
`335 bx bw + 1`, for any length up to 65,536:

```text
let rmsnorm : (y : borrowed inout mutable [f32]) -> (x : [f32]) -> (w : [f32]) -> (bx : real) -> (bw : real) -> unit
  requires len y = len x && len w = len x && 0 < len x && len x <= 65536
  requires bx >= 0.0 && bw >= 0.0 && bx <= 1.0e12 && bw <= 1.0e12
  requires forall (i in 0..len x). finite x.[i] && near (to_real x.[i]) 0.0 bx
  requires forall (i in 0..len w). finite w.[i] && near (to_real w.[i]) 0.0 bw
  ensures forall (i in 0..len y). finite y.[i] && near (to_real y.[i]) 0.0 (335.0 * bx * bw + 1.0)
```

`Pia.Float.Matvec.matvec` is `matmul`. It needs the same kind of facts
about its inputs, plus one more: `len x * bw * bx` must be at most `1e30`.
That keeps every partial sum far from `f32`'s overflow at about `3.4e38`.
In return it promises `row_ok` of every output row: the row is finite and
within γₙ of the exact dot product.

So a caller can chain the two. With activations within 1000 and weights
within 100, the normalised vector is within 33,500,001, and that is small
enough for the projection:

<!-- example: norm_project.pia -->
<!-- flags: --iface-path=. -->
```ocaml
import Pia.Float.Error.Error
import Pia.Float.Nn.Nn
import Pia.Float.Matvec.Matvec

let spec near (x : real) (c : real) (b : real) : bool = Pia.Float.Error.near x c b

let norm_project (y : borrowed inout mutable [f32]) (xb : borrowed inout mutable [f32]) (x : [f32]) (g : [f32]) (w : [f32]) : unit
  requires 0 < len x && len x <= 288 && len xb = len x && len g = len x
  requires 0 < len y && len y <= 32000 && len y * len x = len w
  requires forall (i in 0..len x). finite x.[i] && near (to_real x.[i]) 0.0 1000.0
  requires forall (i in 0..len g). finite g.[i] && near (to_real g.[i]) 0.0 100.0
  requires forall (i in 0..len w). finite w.[i] && near (to_real w.[i]) 0.0 100.0
  ensures forall (r in 0..len y). Pia.Float.Matvec.row_ok w xb y.[r] r
=
  Pia.Float.Nn.rmsnorm xb x g 1000.0 100.0;
  Pia.Float.Matvec.matvec y w xb 100.0 33500001.0
```

```console
$ piac --verify --iface-path=. norm_project.pia
norm_project.pia:15:3: proved: the precondition of 'Pia.Float.Nn.rmsnorm' holds [presburger]
norm_project.pia:15:3: proved: the precondition of 'Pia.Float.Nn.rmsnorm' holds [smt]
norm_project.pia:15:3: proved: the precondition of 'Pia.Float.Nn.rmsnorm' holds [smt]
norm_project.pia:15:3: proved: the precondition of 'Pia.Float.Nn.rmsnorm' holds [smt]
norm_project.pia:16:3: proved: the precondition of 'Pia.Float.Matvec.matvec' holds [smt]
norm_project.pia:16:3: proved: the precondition of 'Pia.Float.Matvec.matvec' holds [smt]
norm_project.pia:16:3: proved: the precondition of 'Pia.Float.Matvec.matvec' holds [smt]
norm_project.pia:16:3: proved: the precondition of 'Pia.Float.Matvec.matvec' holds [smt]
norm_project.pia:16:3: proved: the precondition of 'Pia.Float.Matvec.matvec' holds [smt]
norm_project.pia:13:3: proved: the postcondition holds [smt]
10 proved, 0 failed, 0 skipped
```

Weights a hundred million million times larger are still finite `f32`s,
but now the products could overflow, and the proof says so at the call:

<!-- example: too_big.pia -->
<!-- flags: --iface-path=. -->
<!-- expect: fail -->
```ocaml
import Pia.Float.Error.Error
import Pia.Float.Nn.Nn
import Pia.Float.Matvec.Matvec

let spec near (x : real) (c : real) (b : real) : bool = Pia.Float.Error.near x c b

let norm_project (y : borrowed inout mutable [f32]) (xb : borrowed inout mutable [f32]) (x : [f32]) (g : [f32]) (w : [f32]) : unit
  requires 0 < len x && len x <= 288 && len xb = len x && len g = len x
  requires 0 < len y && len y <= 32000 && len y * len x = len w
  requires forall (i in 0..len x). finite x.[i] && near (to_real x.[i]) 0.0 1000.0
  requires forall (i in 0..len g). finite g.[i] && near (to_real g.[i]) 0.0 100.0
  requires forall (i in 0..len w). finite w.[i] && near (to_real w.[i]) 0.0 1.0e21
  ensures forall (r in 0..len y). Pia.Float.Matvec.row_ok w xb y.[r] r
=
  Pia.Float.Nn.rmsnorm xb x g 1000.0 100.0;
  Pia.Float.Matvec.matvec y w xb 1.0e21 33500001.0
```

```console
$ piac --verify --iface-path=. too_big.pia
...
too_big.pia:16:3: failed: the precondition of 'Pia.Float.Matvec.matvec' holds
...
9 proved, 1 failed, 0 skipped
```

This is why the model's loader checks every weight when it reads the file
(`|w| <= 100`, in `Pia.Llm.Llama.load_tensor`). The bound the loader
checks is the bound every later step is proved from.

## Attention: softmax

Each head scores every earlier position and turns the scores into weights
with a softmax. `run.c` subtracts the maximum first, so `expf` never
overflows:

```c
void softmax(float* x, int size) {
    // find max value (for numerical stability)
    float max_val = x[0];
    for (int i = 1; i < size; i++) {
        if (x[i] > max_val) {
            max_val = x[i];
        }
    }
    // exp and sum
    float sum = 0.0f;
    for (int i = 0; i < size; i++) {
        x[i] = expf(x[i] - max_val);
        sum += x[i];
    }
    // normalize
    for (int i = 0; i < size; i++) {
        x[i] /= sum;
    }
}
```

`Pia.Float.Nn.softmax` does the same, and proves what the subtraction is
for. Every weight is a probability, and the weights add up to 1, to
within 5γₙ, whatever the finite scores were. A caller gets both facts
from the interface:

<!-- example: attend.pia -->
<!-- flags: --iface-path=. -->
```ocaml
import Pia.Float.Error.Error
import Pia.Float.Nn.Nn

(* The attention weights of one head: whatever the scores, as long as they
   are finite, the weights are probabilities and add up to 1, to within
   5 gamma of the head's length. *)
let weights (p : borrowed inout mutable [f32]) (e : borrowed inout mutable [f32]) (scores : [f32]) : unit
  requires 0 < len scores && len scores <= 256 && len p = len scores && len e = len scores
  requires forall (i in 0..len scores). finite scores.[i] && Pia.Float.Error.near (to_real scores.[i]) 0.0 1.0e30
  ensures forall (i in 0..len p). 0.0 <= to_real p.[i] && to_real p.[i] <= 1.0
  ensures Pia.Float.Error.near (Pia.Float.Error.sum_r p (len p)) 1.0 (5.0 * Pia.Float.Error.gamma (real (len p)))
= Pia.Float.Nn.softmax p e scores
```

```console
$ piac --verify --iface-path=. attend.pia
attend.pia:12:3: proved: the precondition of 'Pia.Float.Nn.softmax' holds [presburger]
attend.pia:12:3: proved: the precondition of 'Pia.Float.Nn.softmax' holds [smt]
attend.pia:10:3: proved: the postcondition holds [smt]
attend.pia:11:33: proved: the precondition of 'Pia.Float.Error.sum_r' holds [presburger]
attend.pia:11:3: proved: the postcondition holds [smt]
5 proved, 0 failed, 0 skipped
```

## `exp` without libm

`run.c` calls the C library's `expf`, and its SiLU calls `expf(-val)`.
Pia trusts no libm, so `Pia.Float.Exp.exp` is written in Pia. It reduces
the argument by `ln 2`, evaluates a polynomial in `f64`, and scales
through the exponent bits. It is proved within 1e-7 of the real
exponential, `RealExp.rexp`, on `x <= 0`, which covers every call the
model makes: softmax subtracts the maximum, and a stable sigmoid only
needs `exp` of a value that is not positive. `RealExp` is a theory whose
model is Mathlib's `Real.exp`, proved in Lean, so the bound is against
the exponential of real analysis rather than an assumption:

<!-- example: decay.pia -->
<!-- flags: --iface-path=. -->
```ocaml
import Pia.Float.Exp.Exp

(* exp of a value that is not positive is in [0, 1], and within 1e-7 of
   the real exponential. *)
let decay (x : f32) : f32
  requires finite x && x <= 0.0
  ensures 0.0 <= to_real result && to_real result <= 1.0
  ensures Pia.Float.Exp.near (to_real result) (Pia.Float.Exp.RealExp.rexp (to_real x)) (1.0e-7 * Pia.Float.Exp.RealExp.rexp (to_real x) + 2.0 * tiny f32)
= Pia.Float.Exp.exp x
```

The trust report lists what a proof assumed without proving it. Here
there is nothing:

```console
$ piac --verify --trust-report --iface-path=. decay.pia
0 trusted items
decay.pia:9:3: proved: the precondition of 'Pia.Float.Exp.exp' holds [presburger]
decay.pia:7:3: proved: the postcondition holds [presburger]
decay.pia:8:3: proved: the postcondition holds [smt]
3 proved, 0 failed, 0 skipped
```

## The proof report

Every goal of the model's libraries is proved, with nothing accepted
unproved. These are the proof benchmark's numbers for them on CI's Linux
runner (GitHub's ubuntu-24.04, 4 cores, every goal solved in parallel).
Cost is Z3's deterministic resource count. "By Z3" counts the goals
sent to the solver. The rest are decided by interval analysis, or by a
Lean proof whose receipt the build checks.

| File | Goals | By Z3 | Cost | Time |
| --- | --- | --- | --- | --- |
| `lib/Pia/Format/Safetensors.pia` | 228 | 189 | 571.5M | 109.7 s |
| `lib/Pia/Llm/Tokenizer.pia` | 477 | 451 | 488.8M | 41.7 s |
| `lib/Pia/Llm/Sample.pia` | 195 | 186 | 11.5M | 5.9 s |
| `lib/Pia/Float/Error.pia` | 215 | 215 | 11.5M | 8.6 s |
| `lib/Pia/Float/Matvec.pia` | 35 | 35 | 16.5M | 2.6 s |
| `lib/Pia/Float/MatvecGpu.pia` | 146 | 146 | 55.8M | 13.8 s |
| `lib/Pia/Float/Exp.pia` | 166 | 124 | 42.5M | 16.3 s |
| `lib/Pia/Float/Trig.pia` | 211 | 156 | 3.2M | 6.2 s |
| `lib/Pia/Math.pia` | 288 | 212 | 166.3M | 44.7 s |
| `lib/Pia/Float/Nn.pia` | 149 | 149 | 88.7M | 18.3 s |
| `lib/Pia/Float/Attention.pia` | 273 | 269 | 22.6M | 12.5 s |
| `lib/Pia/Llm/Llama.pia` | 706 | 624 | 90.5M | 70.3 s |
| **Total** | **3,089** | **2,756** | **1,569.4M** | **350.6 s** |

The costliest file is the safetensors loader. Its parser proves that
every header byte it reads is in bounds and that every tensor it accepts
has the shape the config says, over a JSON grammar. The model itself,
`Llama.pia`, is 706 goals in 70 seconds. Its kernels prove their bounds
once in their own modules, and `forward` is proved against their
interfaces.

## What the proofs do not say

The proofs say nothing about whether the stories are good. They also do
not prove that Pia's output equals PyTorch's: the sums are taken in a
different order, so the logits differ in their last bits. That agreement
is tested instead: `examples/llm:llama_diff_test` checks the same greedy
tokens as `run.c`, with the logits within a tolerance. The end-to-end
error of the logits against the real-valued model is not derived yet.
[llm.md](llm.md) covers these limits, the GPU path, and the speed
against `run.c`.
