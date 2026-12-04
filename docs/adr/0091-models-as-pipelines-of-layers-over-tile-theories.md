# 91. Models are pipelines of layers, built on a family of theories from scalars to tiles

Date: 2026-11-30

Status: Accepted (Dean, 2026-11-30)

Builds on:
- [ADR 0036](0036-library-theories.md) (theories and models) and [ADR 0088](0088-theories-cross-module-boundaries.md) (theories across modules);
- [ADR 0038](0038-float-kernels-against-real-theories.md) (float kernels against real theories);
- [ADR 0044](0044-function-values-and-lambdas.md) and [ADR 0071](0071-function-references.md) (function values);
- [ADR 0065](0065-lowerings-written-in-pia.md) (`@lower`, `@schedule`) and [ADR 0068](0068-gpu-compute-through-spirv-and-metal.md) (the GPU);
- [ADR 0087](0087-simd-vectors-as-a-library-type.md) (`simd t k`) and [ADR 0090](0090-shape-generic-linalg-through-theories-and-metaprograms.md) (`Pia.Linalg`).

## Context

ADR 0090 gives `Pia.Linalg` one op at a time: a `matmul`, proved once for every shape. A model is many ops chained: projections, reductions, normalisations and attention, with residuals between them. Dean asked for more (2026-11-30):

> We should have a DSL for chaining these matmuls and reductions using a family of theories and models for things that should participate in the DSL. There's many inspirations to look at like Triton or TileIR. The advantage would be an encoding of linear algebra theories that can be expressed as operations on primitive types that maintain the domain.

> Use Triton or TileIR as inspiration, but I want to be able to express some of the mathematical forms more directly. It would be nice to be able to write something like:
>
> ```
> let weights = … in
> let activations = … in
> let decode = layer kv_cache […] |> mlp […] |> mlp […] in
> let model = prefill […] |> decode […] |> … in
> let token = execute model inputs…
> ```

> Now note that some models will have residuals as inputs too (like Kimi K3) so the DSL should be able to handle that as well.

### Prior art

- **[Triton](https://triton-lang.org/main/python-api/triton.language.html).** A kernel is written over *blocks*, not threads:
  - `tl.load` and `tl.store` through block pointers (`make_block_ptr`, with a shape, strides, offsets and a block shape);
  - `tl.dot` of two blocks;
  - `tl.reduce` along an axis with a combine function.
  
  The compiler maps blocks to threads, and `tl.dot` to tensor-core instructions.
- **[CUDA Tile IR](https://docs.nvidia.com/cuda/tile-ir/sections/introduction.html).** It is a tile virtual machine and an [MLIR dialect](https://github.com/NVIDIA/cuda-tile). A kernel is a grid of logical tile threads, each working on whole tiles, and the mapping to hardware threads is the compiler's job. Like Triton, its unit of meaning is the tile.
- **Halide.** It separates the algorithm from its schedule. Pia already has that split: the body is the algorithm, and `@lower` and `@schedule` are the schedule (ADR 0065).
- **Flax, Equinox and PyTorch's `nn.Sequential`.** They compose layers as values. None of them states a layer's shape, error or cost as a fact that composes.
- **[Kimi K3](https://sebastianraschka.com/blog/2026/kimi-k3-architecture-notes.html)** replaces the residual connection with *attention residuals*. A layer's input is an attention-weighted mix of earlier outputs, kept per block of layers (block size 12 in K3's config). DeepSeek's mHC instead widens the residual into several streams. In both, a layer reads more than its predecessor's output.

### What Pia has

- **Theories with sorts, abstract functions and axioms, and models that prove them.** A metaprogram can write a theory and its model for each instance, as `lanes t k` does in `tests/verify/array_for.pia`.
- **`Lip`** (ADR 0036's worked example, `tests/verify/theory_lip.pia`). It is a theory of layers with `seq`, `residual`, shapes and Lipschitz bounds. A composition is proved from the axioms alone.
- **`Pia.Linalg`'s vocabulary.** It has opaque index and fold functions, with lemmas, proved once for every shape.
- **Lowerings.** `simd t k` lowers to `vector`, `@lower` to `linalg`, and `@place(gpu)` to SPIR-V and Metal.

## Decision

### 1. Three levels, each a theory with a model

Every value in the DSL belongs to a *domain*: a sort of a theory. Every op takes values of a domain and returns a value of the same domain, so a chain of ops never leaves it. The facts about an op are its theory's axioms. A model proves the axioms, so nothing is trusted. A proof about a chain uses the axioms alone, without unfolding the model.

1. **Scalars.** An element type's arithmetic is a theory whose operations are opaque:
   - for `i32` with wrapping, `plus`, `times` and `zero`, with the ring laws modulo 2^32;
   - for `f32`, the same operations, each within `eps * |e| + tiny` of the real field's result (ADR 0038), so a sum's error is a fact that composes.
   
   The tile and layer theories are written over this theory, not over `i32` or `f32` directly. So a fact about a tile is proved once for every element type, and the solver never bit-blasts a product. The prototype measured this (below).
2. **Tiles** (Triton's blocks, Tile IR's tiles). `tile t [m; n]` is a sort. Its ops are as follows, each with an axiom that states every cell of the result in the scalar domain:
   - `at`, `zero` and `fill`;
   - `load` and `store` against a `grid` (ADR 0074) at a tile offset;
   - `mma c a b`: `c + a b`, Triton's `tl.dot` with an accumulator;
   - `map` and `zip` with a scalar function;
   - `reduce` along an axis with a monoid;
   - `broadcast` and `transpose`.
   
   The model is arrays, `[t; m * n]`, built with comprehensions. The lowering is `simd t k` and `vector` on the CPU, and `linalg` or Tile IR's ops on a GPU. A metaprogram `tiles t m n` writes the theory and its model for each tile shape, as `lanes` does for SIMD lanes.
3. **Layers.** A `layer` is a function value from a stream to a stream (section 3), with these facts as theory functions:
   - its input and output shapes;
   - a bound on its output, and on its error against the real-valued layer (`Lip` generalised);
   - its cost (ADR 0062).
   
   A layer's body is written with tiles and proved against its own facts. Combinators build layers from layers, and their axioms say how the facts compose:
   - `f |> g` runs `f`, then `g`;
   - `residual f` is `x + f x`;
   - `repeat n f` is `f` n times, as for a stack of decoder blocks;
   - `fork` and `join` handle branches, such as attention's Q, K and V projections, or MoE experts.

### 2. The surface is Dean's

<!-- untested: a sketch of the surface this ADR designs -->
```ocaml
let weights = Pia.Format.Safetensors.load file in
let decode =
  attention weights.layer kv_cache
  |> mlp weights.w1 weights.w3
  |> mlp weights.w2 in
let model = prefill weights |> repeat config.layers decode |> classifier weights.wcls in
let token = execute model inputs
```

- **`|>` composes layers.** It is a library operator, `let meta operator ( |> ) : prec 1 left`, which expands to `then f g`, as every Pia operator expands to a call (ADR 0008). It does not apply a layer to a value: `execute` does that, once, at the end. So a model is a value that can be built, passed around, stated and proved before it runs.
- **Layers take their weights as arguments**, and the weights' shapes are in their types. A projection with the wrong shape is a type error at the `|>` that joins it.
- **`execute model inputs`** runs the model. The model is known when the program is compiled, as a lambda passed to a higher-order function is (ADR 0044). So `execute` is specialised to it: each layer's tiles are fused and lowered, and `@place(gpu)` runs the whole chain as one command buffer.

### 3. The pipe carries a residual stream, not one value

A layer reads a *stream*, not just its predecessor's output. A stream holds the current activation and a residual bank: the outputs that later layers may read. The bank's length is in the stream's type, so a read of a block that does not exist is a type error. The combinators that use the bank:
- **`keep`** pushes the current activation into the bank. It closes a block, as at every 12th layer in Kimi K3.
- **`attn_res f`** gives `f` an input that is an attention-weighted mix of the bank and the current activation: Kimi K3's block attention residuals. Its axioms say the mix is a convex combination, so its bound is the largest bound in the bank. That fact is what keeps a long model's error bound linear in its depth.
- **`streams n f`** widens the residual to `n` parallel streams that `f` mixes, as in DeepSeek's mHC.
- **`residual f`** is the classic case: a bank of one, read by addition.

So the K3 decoder is written as follows:

<!-- untested: a sketch of the surface this ADR designs -->
```ocaml
let block = repeat 3 (attn_res kda) |> attn_res mla |> keep in
let k3 = embed weights |> repeat 24 block |> head weights
```

### 4. What is proved, and where

- **Each tile op is proved once**, by its model against its axioms, for each element domain and tile shape the program uses.
- **Each layer is proved once**: its body, written with tiles, against its facts.
- **Each combinator is proved once**: its axioms, by its model over layers as functions.
- **A model is proved from the axioms alone.** That covers its shapes, its output bound, its error against the real-valued model and its cost. No layer is unfolded, so the proof does not grow with the model's depth beyond one fact per layer.
- **Lowerings.** Tile ops lower through `@lower`, and are proved where ADR 0065's meanings cover their ops; elsewhere they are trusted and listed. `execute`'s fusion is a rewrite of a composition into one whose axioms say it is the same function, so it needs no new trust.

## Decisions

- **A model is fixed at compile time** (Dean, 2026-11-30). `execute` is specialised to it and fuses its layers. A model chosen at run time is not part of this ADR.

## Prototype (2026-11-30)

`/mnt/project-files/tiles/tile_prototype.pia` is a theory of 4 x 4 tiles of `i32`. Its parts:
- `at`, `zero` and `mma`;
- an axiom per op, stating each cell of the result through a scalar function `dot4`;
- a model over `[i32; 16]` built with comprehensions;
- a lemma that proves a cell of two chained `mma`s, `mma (mma zero a0 b0) a1 b1`, from the axioms alone.

It proves 502 goals in 21 s, with 0 trusted items.

- **Opaque scalars are what make it fast.** With `dot4` opaque, the model check needs only the index arithmetic. With `dot4` unfolded, piac crashed after about a minute even on 2 x 2 tiles; with it opaque, 2 x 2 tiles prove in 0.5 s. This is section 1's first level: the domain's operations are abstract to the tile theory.
- **499 of the 502 goals are index goals.** They are the bounds, divisor and overflow goals of the comprehension's `k / 4` and `k % 4`. A model per shape, written by a metaprogram, can use literal offsets instead.

## Step 1 as built

`lib/Pia/Scalar.pia` is `Pia.Scalar`. It has one theory, `Fold`, instead of the ring of section 1, because the ring did not prove:
- distributivity of 32-bit wrapping arithmetic timed out after 6 minutes;
- with associativity and commutativity as quantified axioms, a client lemma took 45 s, since every goal E-matches them.

A tiled kernel sums in a fixed order, so it does not need the laws. `Fold` names that order:
- sorts `acc`, `elem` and `vec`, with `size`, `at` and an opaque `step c x y`;
- `fold c a b lo hi`, the steps over indices `lo .. hi - 1` from `c`;
- two axioms, one per case: `fold_nil` (no indices leave `c`) and `fold_step` (one more index is one more step).

Three models meet the axioms:
- `wrap32`: `i32` with wrapping;
- `widen8`: `i8` products widened into an `i32` accumulator, as `Pia.Linalg.matmul` and #616's kernel do;
- `float32`: `f32`, one multiply and one add, unfused. Its accumulator is the sum's bits, a `u32`, because `f32`'s `=` is false for a NaN and the axioms state equalities.

Each model's fold unfolds one level (`@fuel(1)`) over an opaque step, so each model check is a few goals.

Lemmas over the theory are proved once, by induction from the axioms, so they hold in every model:
- `fold_one`;
- `fold_split`, the k-split of a tiled matmul.

A model cannot prove `fold_split` itself, since a model's axiom check is a lemma with no body, and there is nowhere to put the induction. So the theory states only the definitional cases, and the rest are lemmas. `step_error` bounds one `f32` step against the real `c + x y` by its two roundings (ADR 0038), for the error bounds of step 3.

The module proves 48 goals in 2.4 s. `tests/std/scalar_use.pia` imports it and splits a k of 64 into four tiles of 16 from the theory alone, in 0.2 s. Importing it needed one compiler fix: an interface entry whose type names an exported theory's sort, `Fold.acc`, now names it through the module, `Pia.Scalar.Fold.acc`, as contracts already did (ADR 0088).

**The ring laws, in Lean (Dean, 2026-11-30: "Why didn't we use Lean to prove the ring on wrapping arithmetic?").** The laws are still true and useful for a proof that reorders a sum, such as a tree reduction, split-k partial sums or a fused kernel. Lean fixes only the first of the ring's two problems: it proves distributivity, but as quantified axioms the laws would still slow every goal. So `lib/Pia/Wrap.pia` is a separate module, `Pia.Wrap`:
- `wadd`, `wmul` and `wneg` are `i32` under `@overflow(wrap)`, and opaque;
- its eight laws are lemmas, proved by Lean theorems in `WrapProofs.lean` with Mathlib, so a goal sees a law only where a proof calls it.

Linking Pia's `i32` `*` to a Lean-modelled theory through Z3 was tried first and failed for the same reason the ring did: relating a 32-bit product to an integer one timed out. So the laws are stated on Pia's own functions, and `--emit=lean` now translates an `@overflow(wrap)` function whose body is `+ - *` alone as its exact value reduced by `Int.bmod`. Before this, it translated such a function as if it never wrapped, so a false lemma about one could be proved in Lean; any other wrapping, saturating or trapping function is now refused. `Pia.Wrap` is apart from `Pia.Scalar` because the definition of a 32-bit multiply in a module slowed Z3 on that module's unrelated goals: `fold_one` went from 0.3 s to 4 minutes. `Pia.Wrap` proves 16 goals in 0.1 s, 8 of them Lean's.

## Steps

1. **The scalar theories and their models**: `i32` with wrapping, `i8` products into `i32`, and `f32` with ADR 0038's rounding.
2. **`Pia.Tile`.** The `tiles t m n` metaprogram, with `mma`, `load`, `store`, `map` and `reduce`, and a model over arrays, lowered to `simd t k`. Test: a tiled matmul over `Pia.Linalg`'s grids, proved equal to `Pia.Linalg.matmul` cell by cell. This also gives #616's kernel a theory.
3. **Layers and `|>`.** The layer theory with shapes and bounds; `then`, `residual` and `repeat`; and `execute` on the CPU. Test: stories15M's forward written as a pipeline, proved to the same bounds as `Pia.Llm.Llama`, and matching its tokens.
4. **Residual streams.** Banks, `keep`, `attn_res` and `streams`, with a small K3-shaped model as the test.
5. **Fusion and placement.** `execute` fuses each layer's tiles and runs the whole model as one GPU command buffer (#634).
6. **Models from Hugging Face** (Dean, 2026-11-30: "can we download a hugging face model and turn it into a Pia model?"). A model repository holds three things:
   - `config.json`: the architecture and its sizes;
   - weights in safetensors;
   - `tokenizer.json`.
   
   A metaprogram, `from_hf "config.json"`, reads the config when the program is compiled and writes the pipeline: `embed |> repeat n block |> head`, at the config's literal shapes. It picks each block from a library of layers by the config's `architectures` and fields: GQA or MLA, MoE, RoPE variants, and attention residuals. So the model is fixed at compile time and fused, and its shapes, bounds and cost are proved for that config. At run time, `Pia.Format.Safetensors` loads the weights and checks each tensor's name, dtype and shape against the types. It also checks the bounds the proofs assume: finite, and within the bound each layer requires. A config field or tensor that no library layer understands is a compile-time error that names it. The model's Python code is never run. The first test is stories260K, from llama2.c's `model.py`, then a small Hugging Face Llama such as SmolLM. A metaprogram cannot read a file today. `read_json` is two parts, composed (Dean, 2026-11-30):
   - **`read_file "config.json"`**, the one new builtin. It reads a file next to the source as bytes, as `@embed` does (ADR 0070), and returns them as a metaprogram list. The file is an input to the build, so the build tracks it.
   - **`parse_json bytes`**, a library metaprogram in `Pia.Text.Json`, written in Pia, not in C++. It returns a DOM made of metaprogram values: `["object"; [[key; value]; ...]]`, `["array"; [...]]`, `["string"; s]`, `["number"; n]`, `["bool"; b]` and `["null"]`. A metaprogram reads that DOM with list and string operations, so `from_hf` walks the config without new builtins. A malformed file is an expansion error at the byte where parsing stopped.
   
   - **`stream_json bytes state handlers`** is the streaming form, with dispatch (Dean, 2026-11-30). It reads the bytes once and dispatches each event to a handler: object start and end, key, array start and end, string, number, bool and null. Each handler is a metaprogram function from the state and the event's value to a new state, and the result is the last state, a fold over the events. A handler can also stop the walk early. `parse_json` is `stream_json` with handlers that build the DOM. A metaprogram that needs a few fields, such as `from_hf` reading `hidden_size` and `num_hidden_layers`, can keep only those and never build the whole tree, which matters for a large index such as `model.safetensors.index.json`.
   
   `read_json path = parse_json (read_file path)`. Other metaprograms reuse each part: `read_file` for any data file, `stream_json` with handlers of their own, and `parse_json` for a JSON string a metaprogram builds.

## Consequences

- A model is written as its maths reads: layers, composed. Its shape, bound and cost are proved from one fact per layer.
- Tile code gets Triton's and Tile IR's unit of meaning, and Pia's proofs. A kernel's correctness is a fact about tiles, not about threads or lanes.
- The scalar domain is a parameter. So the same layer is proved for `i8` with `i32` sums, for `f32` with error bounds, and later for block formats (MX), through ADR 0038's `Float` concept.
- `|>` and `execute` are library code: an operator declaration and a specialised higher-order function. They add no keyword to the language.
- A model must be known when the program is compiled. A model chosen at run time, such as one read from a config file, would need `box` (ADR 0046) and would run layer by layer, without fusion; it waits for its own ADR.
- This builds on ADR 0090's step 2b (shape-generic functions proved once and exported), since a layer is generic over its shapes.
