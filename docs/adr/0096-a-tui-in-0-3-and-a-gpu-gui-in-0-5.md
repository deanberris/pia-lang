# 96. A terminal UI library in 0.3.0 and a GPU-drawn GUI in 0.5.x, both on `Pia.Ui`

Date: 2026-11-30

Status: Accepted (Dean, 2026-12-02)

Builds on:
- [ADR 0095](0095-ui-components-laid-out-by-the-pia-solver-in-wasm.md) (`Pia.Ui`, layout rules as contracts, the solver in the browser);
- [ADR 0068](0068-gpu-compute-through-spirv-and-metal.md) (the GPU path: SPIR-V, Metal through SPIRV-Cross, Vulkan later);
- [ADR 0050](0050-senders-and-receivers.md) (asynchronous I/O over kqueue and io_uring), [ADR 0057](0057-posix-module-per-target-behind-one-interface.md) (the POSIX core), [ADR 0071](0071-function-references.md) (C function pointers, for callbacks);
- [ADR 0054](0054-proved-gif-and-inflate-codecs.md) (decoders proved total on every input);
- the release gates of [ADR 0082](0082-release-0-3-0-gates.md) (0.3.0) and [ADR 0084](0084-release-0-5-0-gates.md) (0.5.0).

## Context

Dean asked (2026-11-30), after ADR 0095:

> Then, find me a good timing for a GUI/TUI library in Pia — a GUI that is GPU accelerated and works with existing compositors for Linux and MacOS

> Then OpenGL and/or Metal UI

A GUI needs six things. This is where each one stands on the roadmap:

| Needs | Where it comes from | When |
| --- | --- | --- |
| Layout rules that are proved | `Pia.Ui`, the box theory of ADR 0095 | designed; ADR 0095 put it in 0.5.x |
| Layout that adapts to its content, with preferences | the Pia solver, through models and MaxSAT | 0.5.0 libraries, 0.5.x demo |
| Drawing on the GPU | Metal through `@place(gpu)`, which works today; on Linux, OpenGL, which SPIRV-Cross can already target as GLSL, but nothing runs it yet | 0.1.0 (Metal); OpenGL is new |
| A window from the compositor | Wayland (and X11) on Linux; AppKit and Core Animation on macOS; all of them reachable through the C ABI Pia already calls | new, needs only C FFI |
| An event loop | senders and receivers over kqueue and io_uring | the 0.2.0 networking work |
| Text | shaping and rasterising glyphs | new |

The C++ FFI of 0.4.0 is **not** needed. Wayland, X11's XCB, EGL and OpenGL, FreeType and HarfBuzz have C APIs, and AppKit is reached through the Objective-C runtime's C functions (`objc_msgSend`, `sel_registerName`).

A terminal UI needs much less: a grid of cells, raw terminal input through the POSIX core, and escape sequences out. Everything it needs is in 0.1.0 and 0.2.0, except the layout theory.

## Decision

### 1. The TUI ships with 0.3.0

`Pia.Tui` is a 0.3.0 library. Its demo is the SQL server's interactive shell, with a results grid, a query editor and a status line. The 0.3.0 demo already needs that shell, and today it would have to be written in C.

- **Layout:** `Pia.Ui`'s box theory, with the unit set to one terminal cell instead of 1/64 px. Its rules are proved at compile time for every terminal size the `requires` allow. Each component's fallback layout is its only layout until the solver exists, which ADR 0095 already requires to be correct.
- **Input:** a decoder of UTF-8 and terminal escape sequences, proved total on every byte sequence, as the codecs of ADR 0054 are. Raw mode through `termios` in the POSIX core.
- **Output:** a cell buffer that is double-buffered, with diffing to the fewest escape sequences. The diff is proved to turn the old screen into the new one.
- **Widgets:** each widget's state is a `machine` (the prelude metaprogram), so the claim "every key does something defined in every state" is a proof, not a test.

This moves the `Pia.Ui` theory (ADR 0095, step 3) forward from 0.5.x to 0.3.0. The run-time solver, preferences and the browser stay in 0.5.

### 2. The GUI is a 0.5.x demo, after the solver

`Pia.Gui` is a 0.5.x library and demo (Dean, 2026-11-30), after the SAT demo, beside the browser UI demo of ADR 0095: both are clients of the same solver and the same `Pia.Ui`. Its demo is a desktop application in Pia, the same on Linux and macOS: a proof explorer for `piac` output, with source, goals and counterexamples, laid out by the solver and drawn on the GPU.

- **Windows from the compositor.** On Linux, Wayland first (`xdg-shell`, with client-side decorations from `libdecor`), then X11 through XCB. On macOS, an `NSWindow` whose view holds a `CAMetalLayer`, driven through the Objective-C runtime. Each binding is a trusted C boundary with contracts checked at the edge, as `Pia.Sys.Posix` is.
- **Drawing: Metal on macOS, OpenGL on Linux** (Dean, 2026-11-30). The renderer is Pia compute kernels: a tiled rasteriser, in the manner of Vello, that draws rectangles, rounded corners, borders, gradients and glyphs from an atlas into an image the compositor shows. Writing it as compute keeps one kernel path, the one `@place(gpu)` already has: Pia, then SPIR-V, then SPIRV-Cross. On macOS SPIRV-Cross emits MSL and the kernels run on Metal, presented through a `CAMetalLayer`. On Linux it emits GLSL compute shaders for OpenGL 4.3 (or OpenGL ES 3.1), run by a GL shim beside the Metal one (ADR 0068, section 3), with an EGL context on a Wayland surface (`wayland-egl`) or an X11 window. OpenGL on macOS stops at 4.1, which has no compute shaders and is deprecated, so macOS uses Metal only. Linux CI runs the OpenGL path on Mesa's software driver, llvmpipe, so it is tested without a GPU. Vulkan stays possible later through the same SPIR-V.
- **Text.** HarfBuzz shapes, and FreeType rasterises into the atlas. On macOS, Core Text can replace both.
- **Layout.** `Pia.Ui` with the 0.5 solver, run natively, with checked models and the proved fallback, as in the browser.
- **Damage.** Only the boxes whose model changed are redrawn. The damage region is proved to cover every pixel that changed.
- **Accessibility.** The contrast and target-size rules of `Pia.Ui` are checked at compile time. Exposing the tree to screen readers (NSAccessibility; AT-SPI spoken over D-Bus directly) is a later 0.5.x step.

### 3. 1.0 is not delayed by it

The GUI depends on the 0.5.0 solver. The self-hosted front end of 1.0 depends on 0.4.0's C++ FFI, not on the GUI. So the GUI's 0.5.x patch releases can run beside the 1.0 work and do not gate it; `Pia.Gui`'s libraries are not 0.5.0 tag gates.

### Licences

Nothing here is GPL or LGPL. Wayland, `libdecor`, `libxkbcommon` and XCB are MIT. `libglvnd` (the EGL and OpenGL dispatch) and the Khronos headers are MIT or Apache 2.0. Mesa, for llvmpipe in CI, is MIT. HarfBuzz is MIT. FreeType is used under its FreeType Licence, a BSD-style licence it offers beside GPLv2. GTK and Qt (LGPL) are not used, and neither is Skia, which would need the C++ FFI.

## Decisions

1. **The TUI in 0.3.0, the GUI in 0.5.x** (Dean, 2026-11-30).
2. **Rendering is Metal and OpenGL**, not Vulkan (Dean, 2026-11-30).

## Alternatives

- **The GUI as its own release, 0.6.0, after the solver.** Keeps 0.5 smaller, but adds a release to the road to 1.0; Dean chose 0.5.x instead.
- **The GUI after 1.0.** That leaves Pia with no way to show a proof as a GUI for a long time, and the parts the GUI needs (the solver, and Metal from 0.1.0) are ready at 0.5.
- **The TUI with 0.2.0.** The REPL release would be a natural home, but the TUI needs the `Pia.Ui` theory, which is more work than 0.2.0 has room for. The REPL keeps its C++ line editor until then.

## Consequences

- `Pia.Ui` lands in 0.3.0 for the TUI, two releases before the solver. Its fallback rule is what lets it ship without the solver.
- ADR 0068's GPU path gains a second backend in 0.5.x, OpenGL compute on Linux, and Linux CI gains a GPU path through llvmpipe.
- 0.5.x grows a second UI demo beside the browser one, so its series is longer. Its patch releases run beside the 1.0 work and do not gate it.
- A widget library is one more large client of `machine` and of `Pia.Ui`, so both get stress-tested before 1.0.
