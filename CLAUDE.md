# Working in this repository

Pia is a language whose programs are proved before they compile: a C++ compiler on MLIR and Z3, built with Bazel.

**Navigate by the map, not by reading code.** [CODEMAP.md](CODEMAP.md) says where everything lives and which file to open for a task, with build and test commands. Before opening any file over about 1,500 lines (`IRGen.cpp`, `Verifier.cpp`, `Session.cpp`, `Parser.cpp`, `Codegen.cpp`), outline it and read only the lines you need:

```sh
python3 tools/codemap/outline.py --grep <word> src/irgen/IRGen.cpp
```

**The fast loop.** Most work needs neither a Bazel build nor the iMac:

- **Prove with a prebuilt piac.** `B=$(tools/cloud/fetch-piac.sh)` gives `$B/piac` and `$B/pia` from green `main` in about 5 seconds (cached after that); `--branch <b>` gets the piac CI built for a branch, which is what its failing proofs ran with. Prototype in `$B/pia repl` before writing a library module.
- **Before every push, run `tools/precheck.sh`** (seconds to a minute): conflict markers, the codemap, skills, docs and migration checks, `git clang-format` on changed lines, and every example in a changed skill or tested docs page, proved with the prebuilt piac. Nearly half of the red CI runs were one of these.
- **After a push, `python3 tools/ci/checks.py`** (or `<pr number>`) lists each check and, for a failure, the log lines that say what failed. Do not wait on or read whole CI logs.
- **Compiler changes** build and test narrow targets with `bazel test --config=cloud //tests/verify:<stem>_test`; CI runs the rest.
- **Two agents** in `.claude/agents` keep bulk out of your context: `pia-locator` answers "where is X handled" with file:line ranges, and `pia-prover` makes a file prove, iterating with piac, and returns the diff.

**Writing Pia?** Load the `pia-language` skill, and `pia-porting` when translating from another language. For lints, use `pia-idioms`; for failed goals, `pia-contracts`. To run the prover, use `piac-verify` and `pia-fast-proofs`; to compile and link, `piac-build`; and to work cell by cell, `pia-repl` or `pia-mcp`. The skills are in `skills/`, linked from `.claude/skills`. For a working example of a feature, look in `tests/verify/<feature>.pia`.

**House rules:**

- Every change goes through a pull request. Design changes start as an ADR in `docs/adr/` (see `docs/adr/README.md`).
- C++ follows [docs/style.md](docs/style.md): the LLVM Coding Standards with MLIR naming, early returns, and comments that say why. CI runs `git clang-format` on the lines you changed.
- Every `ocaml` block in the tested docs and skills is proved, and every `$ piac` console block must match real output (`tests/docs`). Get that output from a real run, never by hand.
- If you add, move or delete a file, update its line in `CODEMAP.md` in the same PR. `python3 tools/codemap/check.py` says what is missing.
- **A feature PR updates the skill pack** (`skills/`, installed by users as the `pia` Claude Code plugin). A new or changed keyword, syntax, flag, lint or built feature changes the skill that teaches it in the same PR: `pia-language`'s syntax table, `pia-porting`'s feature map (move it out of "Designed, not built yet" when it lands), `pia-idioms` for a lint, `piac-build` or `piac-verify` for a flag. `python3 tools/skills/check.py` fails when a keyword or piac flag is in no skill, and `bazel test //tests/docs:skills_test` proves the examples.
- **A feature PR updates the public docs** (`docs/`, published at https://pia-lang.dev), as well as the skill pack. A built feature gets a line in `docs/features.md` linking the page that explains it to its `tests/verify/<feature>.pia`, and is taught on that page (usually `docs/tour.md`, or `verifier.md`, `codegen.md`, `meta.md` for internals); a new `lib/Pia` module gets a row in `docs/library.md`; a new flag goes in `getting-started.md`'s table or the page for its stage. Update `docs/status.md` when what works today changes, and move a feature out of the tour's "Designed but not built yet" when it lands. `python3 tools/docs/check.py` fails when a keyword, flag, attribute, lint, feature test or library module is in no public page, or a page with examples is untested; `mkdocs build --strict` checks links and anchors.
- **A breaking change ships a migration rule** ([docs/migrations.md](docs/migrations.md), ADR 0073). If source piac accepted is rejected or means something else after your change, add a rule in `src/migrate/rules/` with a test in `tests/migrate`. A PR that touches the grammar, keyword table or prelude and breaks nothing says why on a line of its description, `no-migration: <why>`; `tools/migrate/check.py` fails it otherwise.
- Bazel builds LLVM, MLIR and Z3 from source, so a cold build takes a long time. Prefer a narrow target (`bazel test //tests/verify:loops_test`). `src/syntax`, `src/meta` and `src/lsp` also compile with plain `g++ -std=c++17 -Isrc` for quick checks.
- **CI is the build and the merge gate, not the iMac** (Dean, 2026-11-26). Push the branch and read its checks: `bazel test (Linux x86_64)` and `bazel test (macOS arm64)` (build and tests) must both be green, and so must the Linux proof-cost shards, which the `proof benchmark (Linux)` check stands for. No other benchmark gates: the nightly macOS shards and wall times are reports. A cached CI run takes about 10 minutes on Linux. Do not use the iMac for builds or tests; it runs only what needs its GPU, which is the demos. If you must use it for those, its build queue applies: `tools/imac/install.sh` caps each Bazel command at 6 jobs and queues plain `bazel` machine-wide (`bazelq --status`, `bazelq --exec -- <command>` for other heavy runs, `piac --jobs=6` at most), and never call `/opt/homebrew/bin/bazel` directly or set `BAZELQ_HELD`.
- **Claude Code cloud sessions can run Bazel** on BuildBuddy's executors (`--config=cloud`, set up by `tools/cloud/setup.sh`; needs `BUILDBUDDY_API_KEY` in the environment). Use it for narrow targets while you work; CI stays the merge gate.
- **Every benchmark comparison gives build times beside run times** (Dean, 2026-12-01, ADR 0032 amendment). When a page, report or post compares Pia with another language's implementation, it gives how long each one takes to build, for Pia split into proving, the front end, code generation and link, clean and with proofs cached, and for each other compiler its flags, version and the machine. `tools/bench/build_times.py` measures them; [docs/build-times.md](docs/build-times.md) publishes them. A new demo or codegen benchmark gets a line in `tools/bench/build_times.json` and a row on that page.
- Clean up after yourself: remove temporary files and finished worktrees, and `bazel clean` worktrees you no longer need.
