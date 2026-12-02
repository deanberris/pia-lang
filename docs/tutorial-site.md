# The tutorial site (design)

This page designs **Learn Pia**, a tutorial app at `learn.pia-lang.dev` where every example proves and runs in your browser. Nothing here is built yet. The decisions, and what was measured to make them, are in [ADR 0094](adr/0094-a-tutorial-site-that-proves-and-runs-in-the-browser.md).

The site takes a reader from their first `let` to writing their own domain language and extending the compiler with MLIR. It is a static site: the REPL, the verifier and Z3 are compiled to WebAssembly and run in the page, and programs are compiled to WebAssembly by piac and run there too.

## What a lesson looks like

A lesson is a Markdown page in `learn/lessons/`, shown by the app beside its cells. Its prose explains one idea, and its code blocks are cells. Each cell has three parts on screen:

- **The editor**, holding the cell's code. Before you edit it, the cell shows the result CI got for it natively: the goal report and any output.
- **The goal list**, one line per obligation, as `piac --verify` prints it: proved (and by what: intervals, Presburger or Z3), failed with a counterexample, or skipped. Clicking a goal highlights the code it is about.
- **The output**, what running the cell printed.

The cells of a page share one REPL session, so a function defined in one cell can be called in the next, and `:redef` works as it does in a terminal. A **Reset** button starts the page's session again.

Three kinds of cell:

| Kind | What the reader does | How it is checked |
| --- | --- | --- |
| example | reads, runs, edits | proved natively in CI, and again in the page |
| broken | fixes a proof that fails on purpose | marked `<!-- expect: fail -->` for the doc test, as today |
| exercise | writes a body for a given contract | graded by proving the body against the contract and any hidden lemmas |

Some lessons also show what the compiler made from a cell: the expanded source (`--dump-expanded`), the MLIR at each stage (`--emit=mlir`, `--emit=core`, `--emit=llvm`) or the SMT query of one goal (`--dump-smt`). These are tabs beside the output, and the MLIR units use them most.

## How a page loads

1. The HTML, the styles and the editor arrive, and the baked results show. The lesson can be read in full.
2. When the page is idle, `pia-web.wasm` (the REPL) loads in the background. From then on, type and lint errors show as you type.
3. On your first edit, Z3 loads into a pool of workers, one Z3 each. Proofs run there, one goal per worker, so a long goal does not hold up the rest and can be stopped.

An unedited cell proves from the proof cache shipped with the site. Your own proofs go into a cache in your browser, so a proof you already did is not done again.

After one visit the whole site works offline.

## Curriculum

Fourteen units, in order. Each lists what it teaches and where its examples come from today, so a unit is written from proved code. A feature that is designed but not built yet stays out of the lessons until it lands, as in the tour.

### Part 1: the language

**Unit 0. Hello, REPL.** Cells, values, `:type`, `:help`, redefining a function with `:redef`. The goal list, and what "proved" means. From [The REPL](repl.md).

**Unit 1. Bindings, functions and integers.** One `let` for everything. No shadowing, and `let x : mutable = e`. Integer types with bounds, digit separators, and overflow that is explicit. The first failing goal: `'+' does not overflow u8`, and its counterexample. From [the tour](tour.md#bindings-and-functions) and [integers](tour.md#integers).

**Unit 2. Data.** Arrays and slices, parameter modifiers, records, variants and `match`, recursive types with `let rec`. Index goals, and how a type's bounds discharge them. From [the tour](tour.md#arrays-and-slices).

**Unit 3. First contracts.** `requires` and `ensures`, `result`. Reading a counterexample and deciding whether the code or the contract is wrong. Facts in types first: a range type instead of a precondition. Exercise: `clamp`. From [contracts](tour.md#contracts) and the `pia-contracts` skill.

**Unit 4. Loops that prove.** Loop invariants, `decreases`, `old`. Why an invariant is too weak, shown by the counterexample it gives. Exercise: binary search, then [the binary search case study](cases/binary-search.pia.md), the bug that sat in the JDK for nine years.

**Unit 5. Errors and resources.** `result`, `?` and handlers, `defer` and drops. Explicit allocators, `box` and `vec`, and the out-of-memory path as a value. From `tests/verify/handlers.pia`, `defer.pia` and [the standard library](library.md).

**Unit 6. Generic code, proved once.** Generics, concepts with laws, deduced arguments, distinct types with `type`. Lambdas and function values. Boxes over concepts. From [generics](tour.md#generics) and [function values](tour.md#function-values).

### Part 2: proving more

**Unit 7. Specifications.** Spec functions, lemmas, quantifiers and triggers, `@opaque` and `with`, spec state. Keeping proofs cheap: the lints of [Idiomatic Pia](idioms.md) and the costliest-goals report. Exercise: a sorted-insert with a multiset spec.

**Unit 8. Floats against the reals.** A float kernel proved against a real-valued spec with a rounding bound, `~= within`, and the `@fp` licence for reassociation and FMA. From [floats](tour.md#floats).

**Unit 9. Theories.** Teaching the verifier a domain: a theory's axioms, a model that proves them consistent, and code proved from the axioms alone. Cost bounds with `costs`. From [Theories](theories.md) and `tests/verify/models.pia`.

**Unit 10. Modules.** One module per file, interfaces that list every export, imports that name interfaces, and certificates. The trust report, read in the page. From `tests/modules`.

### Part 3: making the language yours

**Unit 11. Metaprograms.** `let meta`, quotes and splices, expansion to a fixed point, hygiene. Operators are metaprograms; `@derive`; the `machine` metaprogram. The expanded source tab shows what each metaprogram wrote. From [Metaprograms](meta.md).

**Unit 12. Your own DSL.** A small language embedded in Pia, built in three lessons:

1. *A regex DSL.* A metaprogram turns a pattern into a DFA at compile time; a spec gives the pattern's meaning, and the DFA is proved to match it. This follows the prototypes for issue #550.
2. *A state-machine DSL.* Protocol rules written as a table, expanded to code, with its safety properties proved.
3. *Reading a large DSL.* The layer and tile language of [ADR 0091](adr/0091-models-as-pipelines-of-layers-over-tile-theories.md), with `|>` and `execute`, as a case study: theories at three levels, and a model proved from the axioms.

**Unit 13. Extending the compiler with MLIR.** What piac makes from a cell, stage by stage, in the MLIR tabs: the `pia` and `pia_contract` dialects, then `arith`, `scf` and `memref`, then LLVM. Then extending it:

1. `@lower` with MLIR text and `$x` splices, on a function and on a type.
2. A lowering computed by a metaprogram.
3. A proved lowering: an integer `linalg.generic` proved to refine its Pia body.
4. `@schedule` with a transform-dialect script.

From `tests/codegen/lower_*.pia` and [Codegen](codegen.md). The trust report shows which lowerings are proved and which are trusted.

### Capstone

**Port and prove.** Take a short C function from one of the [case studies](cases/index.md), port it cell by cell, find the bug with counterexamples, and prove the fix. This is the loop the `pia-proof-debugging` skill teaches agents, done by hand.

## What stays native

Some parts of Pia need things a browser does not have. Lessons that touch them show the results CI baked in, and say that the cell is not live:

- Lean proofs (`= by lean`): the page shows the receipt, it does not run Lean.
- The GPU (`@place(gpu)`) reports `Gpu_unavailable`, as on any target without Metal.
- `spread` runs its iterations one after another, which its proofs already allow.
- Sockets and the host file system: the page has an in-memory file system with the lesson's assets.

## How it is tested

Every lesson block is proved natively by `tests/docs:doc_examples_test`, like every other page. A browser job then opens each lesson in headless Chromium, runs every cell in `pia-web.wasm` and checks that the events match the native run. The same job tracks the bundle's size and the time to a lesson's first proof.
