# 95. UI components whose layout is solved from their contracts, by the Pia solver running in wasm

Date: 2026-11-30

Status: Accepted (Dean, 2026-12-02)

Builds on:
- [ADR 0084](0084-release-0-5-0-gates.md) (0.5.0: a SAT and SMT solver written in Pia);
- [ADR 0094](0094-a-tutorial-site-that-proves-and-runs-in-the-browser.md) (the tutorial site and the `wasm64` target);
- [ADR 0036](0036-library-theories.md) (theories and models), [ADR 0059](0059-digit-separators-and-type-bounds.md) (bounded integers) and [ADR 0066](0066-int-blasting-for-nonlinear-goals.md) (int-blasting);
- [ADR 0007](0007-metaprogramming-fixed-point-expansion.md) (metaprograms), for the component language.

## Context

Dean asked (2026-11-30), after ADR 0094:

> Then also design the Pia implemented solver to run in wasm so that it can generate DOM objects from constraints expressed as contracts in Pia theories on components. Align this with when we build the solver in Pia.

Today a UI's layout is written as CSS and checked by looking at it. The rules people care about ("this button is at least 44 px square", "the title never overflows its card", "nothing overlaps at any width from 320 to 1920 px", "the text contrast meets WCAG AA") are not stated anywhere a tool can check. Constraint layout already exists: Cassowary solves linear constraints with strengths, and Apple's Auto Layout is built on it. What none of them do is prove that the constraints can be met for every screen they will meet, or check the answer before drawing it.

Pia has the parts for that. A theory states what a component is; contracts state what its layout must satisfy; the verifier proves those contracts at compile time. ADR 0084 builds a SAT and SMT solver in Pia for 0.5.0, and ADR 0094 gives Pia a `wasm64` target in 0.2.0. A solver written in Pia, compiled to wasm, can find a layout in the browser, from the same contracts the compiler proved.

This ADR is not a second solver. It is a client of the 0.5.0 solver, and it adds requirements to it.

## Decision

### 1. Components are values in a theory, and layout rules are contracts

A library, `Pia.Ui`, gives a theory of boxes: each box has `left`, `top`, `width` and `height`, measured in **layout units** of 1/64 px, as browsers do internally. A layout unit is a bounded integer (`0 ..= 2^24`), not a float. Every layout goal is therefore a bounded-integer goal, which is the theory Pia's own code sends to the solver most, and which int-blasting already turns into bit-vectors. Layout does not need a new theory in the solver.

A component is a function from its inputs (content, the viewport, measured text) to a tree of boxes, and its rules are its contracts. A sketch (none of this syntax is built):

```
let card (v : viewport) (title : text) (body : text) : node
  requires v.width >= 320px
  ensures inside result.root v
  ensures no_overlap (children result.root)
  ensures every (children result.root) (let (b) => b.height >= 44px)
  ensures fits title (box_of result "title")
  ensures prefer 10 (width (box_of result "image") = 320px)
```

The theory also holds the facts that are not geometry:

- **Text.** A text's width is not known until the browser measures it with the font it actually has. It is an input, bounded in the theory by the font's metrics (no wider than its length times the widest advance), so contracts are proved for every width the font can give.
- **Colour.** WCAG contrast as a function over 8-bit channels, with the relative luminance as a table, so it stays an integer goal.
- **Order.** Focus order follows reading order, as a constraint on positions.

### 2. Hard rules are proved, soft ones are preferences

A layout has rules that must hold, and wishes ("the image is 320 px wide if there is room"). A wish is written with `prefer w p`, a spec function from `Pia.Ui` with a weight `w` and a claim `p`, inside an ordinary `ensures` (Dean, 2026-11-30). Nothing is added to the language. To the verifier `prefer w p` is simply true, so a wish never fails a proof; `Pia.Ui`'s metaprogram that extracts a component's constraints for the solver reads each `prefer` term as a soft constraint with its weight. The solver satisfies every other clause and as many of the `prefer` claims as it can, heaviest first, as Cassowary's strengths do.

At compile time, piac proves the hard rules can be met **for every input the `requires` allow**: every viewport from 320 px up and every text width the font can produce. It does this the way Pia proves anything exists: the component has a body, the **fallback layout**, written in plain Pia, and piac proves that the body meets the hard contracts. A component whose rules contradict each other at some width fails to compile, with that width as the counterexample.

### 3. At run time, the solver finds the best layout and the checker checks it

In the browser:

1. The page measures the texts and reads the viewport.
2. The Pia solver, compiled to `wasm64`, takes the component's contracts with those inputs fixed, and searches for a model that meets every hard rule and the most preferences.
3. The model is **checked** by evaluating the hard contracts on it, which is cheap. A model is trusted only once it passes. That is the same rule ADR 0084 sets for `unsat` proofs, applied to `sat` answers.
4. If the solver finds no model in its budget, or the check fails, the page uses the fallback layout, which is proved to meet the hard rules. The page is never drawn broken; at worst it is drawn plainly.
5. `Pia.Dom` turns the boxes into DOM elements: one element per box, with its position and size as CSS custom properties, created through a small set of browser imports (`create`, `set_text`, `set_style`, `append`).

On a resize, the solver re-solves incrementally from the previous model, with the viewport as an assumption, rather than from scratch.

For a static site, the build runs the same solver natively for each breakpoint and writes the HTML and CSS, so the first paint needs no wasm. The page then takes over in the browser.

### 4. What this asks of the 0.5.0 solver

These become requirements of ADR 0084's libraries, not a separate solver:

- **An incremental interface**: assumptions, push and pop, and re-solving from a previous model. It is needed for resizes here and for `piac`'s own goals, which share most of their context.
- **Models**: reading back a satisfying assignment, and a checker for `sat` answers beside the `unsat` proof checker.
- **Optimisation over the SAT core**: weighted preferences solved by MaxSAT through assumptions (core-guided, or a linear search over the cost). This is the one capability layout adds that Pia's own goals do not use.
- **A `wasm64` build**: single-threaded, deterministic, with a time and memory budget per call. Portfolio search on threads (ADR 0084, library 4) stays native until wasm threads are in scope.
- **The theory survey** (ADR 0084, library 1) counts layout goals as a named client beside the compiler's goals, so the first SMT layer is chosen knowing both.

### 5. The same solver proves the tutorial's goals

Once the Pia solver covers a theory, the tutorial site (ADR 0094) can prove that theory's goals with it in the page (`--solver=pia`), and keep Z3 for the rest. The browser test of ADR 0094 runs `--solver=both` and fails on any disagreement. When the survey shows the lessons' goals are covered, Z3's 9 MB leaves the default bundle and loads only when a goal needs it.

### 6. A DSL for components

Writing boxes by hand is verbose, so components are written in a small language built by metaprograms (`row`, `column`, `stack`, `grid`, `text`, `image`), which expands to the theory's terms and contracts. It is the third DSL the tutorial's unit 12 can teach, and the tutorial's own pages (the cell, the goal list, the output pane) are its first users.

## Steps

1. **With 0.2.0, nothing new.** The tutorial site uses Z3, as ADR 0094 says.
2. **0.5.0 solver requirements** (section 4), added to ADR 0084's library gates and built with them.
3. **`Pia.Ui`** (moved to 0.3.0 by [ADR 0096](0096-a-tui-in-0-3-and-a-gpu-gui-in-0-5.md), accepted, for the terminal UI): the box theory over layout units, text and colour, with a model that proves it consistent, and the fallback rule. Native only, proved by Z3 or the Pia solver.
4. **The run-time path**: the Pia solver in `wasm64`, the model checker, `Pia.Dom`, incremental re-solve, and the static prerender at build time.
5. **The component DSL**, and the tutorial site's own components rebuilt with it.
6. **The demo** (0.5.x): a page of components that lays out correctly at every width, proved, with the solver's time per layout and per resize published; and the tutorial proving its lessons' goals with the Pia solver where it covers them.

## Decisions

1. **A 0.5.x demo after the SAT demo** (Dean, 2026-11-30). Section 4's solver requirements join ADR 0084's library gates for 0.5.0; the UI demo closes a later 0.5.x. The alternative was its own release after 0.5.

2. **Preferences are a library term, `prefer w p`, inside a contract** (Dean, 2026-11-30), not an attribute on the clause.

## Consequences

- The 0.5.0 solver grows an incremental interface, models with a checker, and MaxSAT. Each is also useful to `piac`, and none needs a new theory.
- UI layout becomes a second client of the solver, so the solver is shaped by a workload besides Pia's own goals.
- A component's rules are proved for every screen they allow, and its run-time layout is checked before it is drawn. A broken layout becomes a compile error with a counterexample width.
- `Pia.Dom` is the first library that talks to a browser. It needs the `wasm64` target and stays out of native builds.
- The run-time solver's speed is now user-visible. A layout that takes too long falls back to the proved plain layout rather than freezing the page.
