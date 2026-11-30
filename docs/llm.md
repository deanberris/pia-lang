# A proved small language model

Pia runs a Llama 2 model, and the compiler proves every step it takes.
`Pia.Llm.Llama` is a port of the inference loop in Andrej Karpathy's
[llama2.c](https://github.com/karpathy/llama2.c) (`run.c`, MIT). It runs the
TinyStories checkpoints: it loads the weights, runs the transformer and
generates text. It is the model that release 0.1.0 is built around
([ADR 0067](adr/0067-release-0-1-0-a-proved-small-llm.md)).

This page says what is proved, how it was checked against llama2.c, how to
run it, on the CPU or with its matrix products on the GPU, and what is
still to come.

## What is proved

Every goal in the engine and in the kernels it calls is proved, with
nothing accepted unproved and no trusted items.

- **Loading is total.** `parse_config` and `load_weights` read a
  [safetensors](https://huggingface.co/docs/safetensors) checkpoint and
  check its shapes, its dtype (only `F32`), and that every weight is finite
  and no larger than 100 in magnitude. A truncated or malformed file, a
  wrong shape, a NaN, an infinity or an out-of-range weight returns an
  error. Loading never crashes and never reads out of bounds.
- **The forward pass is in bounds and finite.** `forward` runs RMSNorm,
  rotary position embeddings, grouped-query attention over a KV cache, the
  SwiGLU feed-forward block, the residual adds and the classifier. Every
  buffer index and slice is proved in bounds, and every kernel's
  precondition is proved at its call. Each intermediate activation is
  checked against a bound without changing its value. When `forward`
  returns `Ok`, every output logit is proved finite and within 1e20 of 0,
  which is what the sampler requires.
- **Every token is valid.** `generate` proves every token id it emits is
  below the model's vocabulary size.

The kernels underneath carry their own proved contracts:

| Module | What it proves |
| --- | --- |
| [`Pia.Float.Error`](library.md) | Long `f32` sums and dot products, each within γₙ of the exact real result |
| [`Pia.Float.Matvec`](library.md) | Each output of a matrix-vector product finite and within `dot`'s bound of the exact row product |
| [`Pia.Float.Nn`](library.md) | `softmax` outputs in [0, 1] summing to within 5γₙ of 1, `silu` and `rmsnorm` finite and bounded |
| [`Pia.Float.Exp`](library.md) | `exp` on `x <= 0` within 1e-7 of `Real.exp` from Lean's Mathlib |
| [`Pia.Float.Trig`](library.md) | `sin` and `cos` for abs(x) <= 65536, within 1e-7 of `Real.sin` and `Real.cos` from Lean's Mathlib |
| [`Pia.Float.Attention`](library.md) | RoPE, the KV cache store and grouped-query attention, finite and bounded independent of the sequence length |
| [`Pia.Llm.Sample`](library.md) | xorshift64*, `argmax`, temperature, multinomial and top-p sampling, each choosing a valid token |
| [`Pia.Llm.Tokenizer`](library.md) | llama2.c's byte-pair tokenizer, read from `tok512.bin` |
| [`Pia.Format.Safetensors`](library.md) | The safetensors container, read safely from any bytes |

`exp`, `sin` and `cos` need mathematics Z3 does not know. Each is proved
against a theory of the real function, and that theory's axioms are proved
in Lean against Mathlib, Lean's library of formalised mathematics. So the
theory is modelled, not trusted ([theories](theories.md)).

The reductions in the dot products are marked `@fp(reassoc, contract)`,
which lets LLVM reorder the sum and fuse multiply-adds. The verifier bounds
the rounding error for every order of summation, so the same contracts hold
on the vectorised code, which uses NEON `fmla` on arm64 and AVX2 `vfmadd`
on x86_64 ([verifier](verifier.md#floats-as-reals)).

## Checked against llama2.c

A proof says the engine is safe and its numbers are bounded. It does not
say the engine computes the same model as llama2.c. A differential test,
[`examples/llm/llama_diff_test.c`](../examples/llm/llama_diff_test.c), runs
the Pia engine beside a copy of llama2.c's `run.c` and checks that they agree:

- **Logits.** On generated weights with the shape of stories260K (5 layers,
  grouped-query attention with 8 query heads over 4 KV heads, a shared
  classifier) and on a second model with ordinary multi-head attention, the
  logits agree to within 5e-5 at every position.
- **Generated text.** With the real `tok512.bin` tokenizer, both engines
  generate the same tokens and the same bytes, greedily and with top-p
  sampling (temperature 0.8, top-p 0.9, a fixed seed).
- **Bad input.** Truncated files, NaN weights, weights larger than 100 and
  invalid hyperparameters are all rejected with an error.

Run it with:

```sh
bazel test //examples/llm:llama_diff_test
```

## Running it

The checkpoints are not in the repository.
[`examples/llm/fetch_stories.sh`](../examples/llm/fetch_stories.sh)
downloads Karpathy's tinyllamas stories260K checkpoint and its tokenizer
(both MIT) and converts the checkpoint to safetensors. Then
`examples/llm:stories` generates a story:

```sh
examples/llm/fetch_stories.sh examples/llm/data
bazel run //examples/llm:stories -- \
    "$PWD/examples/llm/data/stories260K.safetensors" \
    "$PWD/examples/llm/data/tok512.bin" -i "Once upon a time"
```

Its options are those of llama2.c's `run`: `-t` for the temperature (0 is
greedy), `-p` for top-p, `-n` for the number of steps and `-s` for the seed.
`-g 1` runs the matrix-vector products on the GPU, which the next section
describes.
The C in [`examples/llm/main.c`](../examples/llm/main.c) only reads the
files, allocates the buffers and prints the result. Loading, the forward
pass, sampling and tokenizing are all in the proved Pia of
[`examples/llm/stories.pia`](../examples/llm/stories.pia) and the library.

## On the GPU

`forward` and `generate` take a `gpu` flag. With it, every matrix-vector
product of the model, which is the query, key, value and output projections,
the three feed-forward products and the classifier, is
[`Pia.Float.MatvecGpu`](library.md#numerics)'s: a spread placed on the GPU
with one thread per output row ([placed spreads](placed.pia.md)). The rest
of the pass stays on the CPU.

Products that share an input are fused into one kernel. A dispatch has a
fixed cost that, at a small model's sizes, is most of a product's time. So
the query, key and value projections are one dispatch (`matvec3`, whose
thread `r` computes row `r` of all three), and so are the two feed-forward
products that read the same vector (`matvec2`). A layer is four dispatches
where it has seven products. With grouped-query attention the key and value
projections have fewer rows than the query's, so the query's runs alone and
the other two are a fused pair. What separates the remaining dispatches is
work the GPU's proved float model does not cover yet: RMSNorm and the
softmax divide, and the softmax and SiLU call `exp`.

The GPU does not compute what the CPU does. It may read a subnormal as
zero, and it sums each row in order where the CPU's licensed kernel
reorders. So the GPU product is proved from the GPU's own float model
([verifier](verifier.md#floats-as-reals)), and its bound is a little wider
than the CPU's. The engine does not depend on which one ran: after either
product it checks the activations against the same bound, so everything
proved above holds with `gpu` set. The trust report of a build that uses
it lists the GPU's float model once, for the placed loop.

**At these sizes the CPU is faster.** On an Apple M3 (macOS 27.0.1, a
moderately loaded machine, three runs each of 256 greedy steps from "Once
upon a time"), `examples/llm:stories` generates:

| Model | CPU (`-g 0`) | GPU (`-g 1`) | GPU before fusion |
| --- | --- | --- | --- |
| stories15M (dim 288, 6 layers) | 645 to 719 tokens/s | 100 to 108 tokens/s | 74 to 77 tokens/s |
| stories260K (dim 64, 5 layers) | 9,743 to 9,815 tokens/s | 185 to 189 tokens/s | 148 to 150 tokens/s |

The text is the same, byte for byte, on both. A stories15M token is 25
dispatches, and each costs a few tenths of a millisecond to commit and wait
for whatever its size, where the CPU's vectorised kernel finishes a 288 by
288 product in about 5 microseconds. Fusion took the GPU from 43 dispatches
a token to 25 and made it about a third faster. The GPU's place is a model
whose products are large enough to outweigh a dispatch, or a pass that
stays on the GPU from one product to the next.

A GPU that cannot run a product is an error, `GpuFailed`, and never a
silent run on the CPU. On a target with no Metal, such as Linux, `gpu`
always gives that error.

`examples/llm:llama_gpu_diff_test` runs the differential test above with
the flag set, on a Mac:

```sh
bazel test //examples/llm:llama_gpu_diff_test
```

## Speed against llama2.c

`tools/llm/bench_stories.sh` measures the `stories` command against
llama2.c's `run.c`. It fetches `run.c` at a pinned commit and builds it with
`-O3 -ffast-math`. Both programs run greedily from "Once upon a time" for
256 steps. The script checks that they generate the same text, and reports
each one's best and median tokens per second, and Pia's over run.c's. The
runs alternate between the two programs, so a change in the machine's load
falls on both. `stories260K` gets ten times as many runs and `stories15M`
three times, since one run, about 10 ms and 0.3 s, cannot resolve a few
percent:

```sh
examples/llm/fetch_stories.sh data --15m
bazel build -c opt //examples/llm:stories
tools/llm/bench_stories.sh bazel-bin/examples/llm/stories data --gpu
```

Both rates count the same span. run.c starts its clock after the first
token, so it leaves out reading the checkpoint and the first forward pass.
`stories` times a one-step run first, which loads and checks the weights,
encodes the prompt and computes the first token, and reports the tokens
after the first over the time after it. It prints the whole run's time as
well, loading and checking the weights included.

The flags are not equal. `-ffast-math` lets the C compiler reorder and fuse
any float operation, and assume no value is a NaN or an infinity. Pia's
kernels may only reassociate the sums and fuse the products that their `@fp`
licences name, and every activation is still checked against its proved
bound.

On Dean's Apple M3 (macOS 27, five runs each, with the machine moderately
loaded), the text matches on the CPU and on the GPU, and:

| Model | `run.c -O3 -ffast-math` | Pia, CPU | Pia, GPU (`-g 1`) |
| --- | --- | --- | --- |
| stories15M | 906 tokens/s (798 to 906) | 639 tokens/s (621 to 639) | 109 tokens/s (43 to 109) |
| stories260K | 18,214 tokens/s (8,226 to 18,214) | 9,639 tokens/s (6,010 to 9,639) | 191 tokens/s (113 to 191) |

On a 4-core Intel Xeon cloud container (2.30 GHz, x86-64 with no `-march`,
five runs each, noisy), the text matches, and:

| Model | `run.c -O3 -ffast-math` | Pia, CPU |
| --- | --- | --- |
| stories15M | 269 tokens/s (198 to 269) | 268 tokens/s (209 to 268) |
| stories260K | 15,000 tokens/s (9,444 to 15,000) | 4,029 tokens/s (3,357 to 4,029) |

At stories15M's size the products dominate a token. Pia keeps up with
`run.c` on the Xeon and runs at about 0.7 times its speed on the M3, where
`-ffast-math` lets clang fuse and vectorise more freely. At stories260K's,
which are 64 wide, each product is so small that the fixed cost of a call
takes over. That cost is the bounds checks on each activation, plus passing
every buffer as a slice. There, `run.c` is about twice as fast on the M3
and four times as fast on the Xeon.

The GPU path is slower than the CPU at both sizes. Each matrix-vector
product is a dispatch, and a dispatch's round trip, about a third of a
millisecond, costs more than the product. Keeping a whole token on the GPU
is 0.2.0 work.

## What comes next

The [walkthrough](llm.pia.md) goes through the port beside
llama2.c's code, with the proof report and the trust report. The rest of
the GPU work, a whole token kept on the GPU and `linalg` lowered through
SPIR-V, is in 0.2.0 ([roadmap](roadmap.md)).
