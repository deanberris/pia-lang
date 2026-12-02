#!/usr/bin/env python3
"""Checks a performance goal, for hill-climbing with Claude Code's `/goal`
(ADR 0099, section 8).

`/goal` keeps a session working until a small model, reading the transcript,
judges a condition met. That model runs nothing, so the condition is this
script's verdict line, which it prints first:

    GOAL codegen/nqueen/pia/instructions = 88.10M, target <= 1.00x codegen/nqueen/control/instructions (93.72M): MET; guardrails: OK; best 88.10M at try 3 of 7

and a session is started with, for example:

    /goal python3 tools/bench/goal.py codegen/nqueen/pia/instructions \\
        --ratio-le 1.0 codegen/nqueen/control/instructions --build \\
        prints MET, or 30 turns have passed

Usage:

    goal.py METRIC (--le N | --by=-P% | --ratio-le R OTHER) [options]

METRIC is `suite/name/metric` from tools/bench/gates.toml:
`proof/<corpus file>/cost` (Z3's resource count, ADR 0032) or
`codegen/<problem>/<program>/instructions` (cachegrind, ADR 0075) or
`compiler/<input>/<phase>_instructions` (piac's own cost per phase under
callgrind, tools/bench/compiler_bench.py; also `peak_rss_kib`, the IR counts,
and `compiler/piac/startup_instructions`). Targets:
`--le 8.0e8` (or 800M), `--by=-10%` (with the `=`, since it starts with a minus) against the checked-in baseline at
--base (default origin/main), or `--ratio-le 1.0 OTHER` against another
metric measured in the same run. A goal is met only when the target holds
and every guardrail passes:

* trust: the diff since --base adds no `assume`, `@trusted`, `@allow` or
  `--allow-unproved` to Pia sources or build rules (proofs must not get
  weaker);
* general: the diff under src/ (and lib/, for a codegen goal) does not name
  the benchmark, so the change helps every program of that shape (Dean,
  2026-11-27);
* proves: the proof goal's file still proves, with no failed goal, and
  every compiler benchmark input still compiles;
* output: a codegen goal's programs still print the expected answer, and
  each --test target passes (`bazel test --config=cloud`);
* suite: no other metric of the suite regresses past its gates.toml
  threshold (the whole codegen and compiler suites; for proof goals, the
  --also files; CI's quality gate checks the rest of the corpus).

--build builds what is measured with `bazel build --config=cloud` first.
--piac and --bazel-bin point at binaries built some other way. Each run
appends a row to the goal's log (--log, default bench/goals/<goal>.md)
with --note, the hypothesis this try tested, so a climb records every try
kept or reverted.

Exit status: 0 when met, 1 when not, 2 on a usage error.
"""
import argparse
import datetime
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import records as rec  # noqa: E402

ROOT = rec.ROOT
SUFFIX = {"k": 1e3, "K": 1e3, "M": 1e6, "G": 1e9}
TRUST = re.compile(r"(\bassume\b|@trusted|@allow\b|--allow-unproved)")
# Where a weaker proof would show: Pia sources and the build rules that pass
# piac its flags. The compiler's own C++ mentions `assume` legitimately.
TRUSTED_IN = re.compile(r"\.(pia|pia\.md|bzl)$|(^|/)BUILD(\.bazel)?$")
CODE = re.compile(r"\.(pia|pia\.md|cpp|h|bzl|py)$|(^|/)BUILD(\.bazel)?$")
BASELINE_PATHS = {"proof": "tools/bench/baseline.json",
                  "codegen": "bench/codegen/baseline.json",
                  "compiler": "bench/compiler/baseline.json"}


def number(text):
    m = re.match(r"^([0-9.eE+-]+)([kKMG]?)$", text)
    if not m:
        raise argparse.ArgumentTypeError("not a number: %s" % text)
    return float(m.group(1)) * SUFFIX.get(m.group(2), 1)


def git(*args, check=True):
    return subprocess.run(["git"] + list(args), cwd=ROOT, capture_output=True,
                          text=True, check=check).stdout


def sh(cmd, **kw):
    print("goal: $ " + " ".join(cmd), file=sys.stderr)
    return subprocess.run(cmd, cwd=ROOT, **kw)


def baseline_at(ref, suite, gates):
    """The suite's checked-in baseline as records, as it is at `ref`."""
    text = git("show", "%s:%s" % (ref, BASELINE_PATHS[suite]), check=False)
    if not text:
        return {}
    return rec.by_id(rec.READERS[suite](json.loads(text), gates))


def build(targets):
    p = sh(["bazel", "build", "--config=cloud"] + targets)
    if p.returncode:
        sys.exit("goal: the build failed")


def measure_proof(piac, files):
    """{id: record} and {file: piac exit status} for the corpus files."""
    with tempfile.TemporaryDirectory() as tmp:
        out = os.path.join(tmp, "proof.json")
        cmd = [sys.executable, os.path.join(ROOT, "tools/bench/proof_bench.py"),
               "--piac", piac, "--passes", "parallel", "--report-only", "--out", out]
        for f in files:
            cmd += ["--only", f]
        if sh(cmd, stdout=subprocess.DEVNULL).returncode:
            sys.exit("goal: proof_bench.py failed")
        data = json.load(open(out))
    gates = rec.load_gates()
    exits = {f: row.get("exit", 0) for f, row in data["files"].items()}
    return rec.by_id(rec.from_proof(data, gates)), exits


def measure_codegen(bazel_bin, problems):
    """{id: record} and whether every program printed its answer."""
    with tempfile.TemporaryDirectory() as tmp:
        out = os.path.join(tmp, "codegen.json")
        cmd = [sys.executable, os.path.join(ROOT, "tools/bench/codegen_bench.py"),
               "--bazel-bin", bazel_bin, "--runs", "0", "--out", out]
        for p in problems:
            cmd += ["--only", p]
        status = sh(cmd, stdout=subprocess.DEVNULL).returncode
        data = json.load(open(out)) if os.path.exists(out) else {"problems": {}}
    return rec.by_id(rec.from_codegen(data, rec.load_gates())), status == 0


def measure_compiler(piac):
    """{id: record} and whether every input compiled."""
    with tempfile.TemporaryDirectory() as tmp:
        out = os.path.join(tmp, "compiler.json")
        cmd = [sys.executable, os.path.join(ROOT, "tools/bench/compiler_bench.py"),
               "--piac", piac, "--out", out]
        status = sh(cmd, stdout=subprocess.DEVNULL).returncode
        data = json.load(open(out)) if os.path.exists(out) else {"inputs": {}}
    return rec.by_id(rec.from_compiler(data, rec.load_gates())), status == 0


def added_lines(base):
    """(path, line) for each line the work tree adds since the merge base
    with `base`, committed or not."""
    mb = git("merge-base", base, "HEAD").strip()
    diff = git("diff", "-U0", mb, "--")
    path, out = None, []
    for line in diff.splitlines():
        if line.startswith("+++ "):
            path = line[6:] if line.startswith("+++ b/") else None
        elif line.startswith("+") and path:
            out.append((path, line[1:]))
    untracked = git("ls-files", "--others", "--exclude-standard").split()
    for path in untracked:
        try:
            out += [(path, l) for l in open(os.path.join(ROOT, path), errors="replace")]
        except OSError:
            pass
    return out


def best_of(log_path):
    """(best value, its try number, tries so far) from the goal's log."""
    if not os.path.exists(log_path):
        return None, 0, 0
    rows = [l for l in open(log_path) if re.match(r"^\| \d+ \|", l)]
    best, at = None, 0
    for l in rows:
        cells = [c.strip() for c in l.strip().strip("|").split("|")]
        try:
            n, value, met = int(cells[0]), float(cells[3]), cells[5]
        except (IndexError, ValueError):
            continue
        if "guardrail" in met:
            continue
        if best is None or value < best:
            best, at = value, n
    return best, at, len(rows)


def human(v):
    for div, unit in ((1e9, "G"), (1e6, "M"), (1e3, "k")):
        if abs(v) >= div:
            return "%.2f%s" % (v / div, unit)
    return "%g" % v


def main():
    ap = argparse.ArgumentParser(
        description=__doc__.split("\n")[0],
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("metric")
    target = ap.add_mutually_exclusive_group(required=True)
    target.add_argument("--le", type=number, help="at most this value")
    target.add_argument("--by", help="change against the baseline at --base, "
                        "such as -10%%")
    target.add_argument("--ratio-le", nargs=2, metavar=("R", "OTHER"),
                        help="at most R times the metric OTHER")
    ap.add_argument("--base", default="origin/main")
    ap.add_argument("--build", action="store_true",
                    help="bazel build --config=cloud what is measured first")
    ap.add_argument("--piac", default=os.path.join(ROOT, "bazel-bin/tools/piac/piac"))
    ap.add_argument("--bazel-bin", default=os.path.join(ROOT, "bazel-bin"))
    ap.add_argument("--also", action="append", default=[],
                    help="proof goals: more corpus files to hold to their thresholds")
    ap.add_argument("--test", action="append", default=[],
                    help="a Bazel test target that must pass (repeatable)")
    ap.add_argument("--log", help="the goal's log (default bench/goals/<goal>.md)")
    ap.add_argument("--note", default="", help="this try's hypothesis or change")
    args = ap.parse_args()

    try:
        suite, name, metric = rec.split_id(args.metric)
    except ValueError as e:
        ap.error(str(e))
    if suite not in rec.READERS:
        ap.error("goals cover the suites %s so far" % ", ".join(sorted(rec.READERS)))
    other = None
    if args.ratio_le:
        other = args.ratio_le[1]
        if rec.split_id(other)[0] != suite:
            ap.error("--ratio-le compares with a metric of the same suite")
    gates = rec.load_gates()
    base = baseline_at(args.base, suite, gates)

    # Measure.
    if suite == "proof":
        if args.build:
            build(["//tools/piac"])
        if not os.path.exists(args.piac):
            ap.error("no piac at %s: --build, or --piac" % args.piac)
        now, exits = measure_proof(os.path.abspath(args.piac), [name] + args.also)
        output_ok = True
    elif suite == "compiler":
        if args.build:
            build(["//tools/piac"])
        if not os.path.exists(args.piac):
            ap.error("no piac at %s: --build, or --piac" % args.piac)
        now, compiled = measure_compiler(os.path.abspath(args.piac))
        exits = {} if compiled else {"a compiler benchmark input": 1}
        output_ok = True
    else:
        problem = name.split("/")[0]
        if args.build:
            build(["//bench/codegen/..."])
        problems = json.load(open(os.path.join(ROOT, "bench/codegen/problems.json")))
        now, output_ok = measure_codegen(args.bazel_bin, list(problems))
        exits = {}
    if args.metric not in now:
        sys.exit("goal: %s was not measured (is it in the corpus or problems.json?)"
                 % args.metric)
    value = now[args.metric]["value"]

    # The target.
    if args.le is not None:
        limit, what = args.le, "<= %s" % human(args.le)
    elif args.by:
        m = re.match(r"^([+-]?[0-9.]+)%$", args.by)
        if not m:
            ap.error("--by wants a percentage such as -10%")
        if args.metric not in base:
            sys.exit("goal: %s has no baseline at %s" % (args.metric, args.base))
        b = base[args.metric]["value"]
        limit = b * (1 + float(m.group(1)) / 100)
        what = "%s%% of the baseline at %s (%s)" % (m.group(1), args.base, human(b))
    else:
        if other not in now:
            sys.exit("goal: %s was not measured" % other)
        limit = float(args.ratio_le[0]) * now[other]["value"]
        what = "<= %sx %s (%s)" % (args.ratio_le[0], other, human(now[other]["value"]))
    met = value <= limit

    # Guardrails.
    failed, notes = [], []
    lines = added_lines(args.base)
    trust = sorted({p for p, l in lines if TRUSTED_IN.search(p) and TRUST.search(l)})
    if trust:
        failed.append("trust (adds assume/@trusted/@allow/--allow-unproved in %s)"
                      % ", ".join(trust))
    # The compiler inputs have generic names (loops, nested_if), so for them
    # the guardrail is that the inputs themselves did not change.
    words = {problem} if suite == "codegen" else {
        os.path.basename(name).split(".")[0]} if suite == "proof" else set()
    roots = ("src/", "lib/") if suite == "codegen" else ("src/",)
    named = sorted({p for p, l in lines if p.startswith(roots) and CODE.search(p)
                    and any(re.search(r"\b%s\b" % re.escape(w), l, re.I) for w in words)})
    if named:
        failed.append("general (%s names the benchmark)" % ", ".join(named))
    if suite == "compiler" and any(p.startswith("bench/compiler/") for p, _ in lines):
        failed.append("general (the compiler benchmark's inputs changed)")
    if suite == "codegen" and any(p.startswith("bench/codegen/%s/" % problem) for p, _ in lines):
        notes.append("the port changed: say in the log why it is still the reference's algorithm")
    bad = [f for f, e in exits.items() if e]
    if bad:
        failed.append("proves (%s no longer %s)" % (", ".join(bad),
                      "compiles" if suite == "compiler" else "proves"))
    if not output_ok:
        failed.append("output (a program printed the wrong answer)")
    for t in args.test:
        if sh(["bazel", "test", "--config=cloud", t]).returncode:
            failed.append("test (%s failed)" % t)
    worse = []
    for ident, r in now.items():
        if ident in (args.metric, other) or ident not in base:
            continue
        thr = rec.rule(gates, r["suite"], r["metric"]).get("threshold")
        if thr is not None and r["value"] > base[ident]["value"] * (1 + thr):
            worse.append("%s %+.1f%%" % (ident, (r["value"] / base[ident]["value"] - 1) * 100))
    if worse:
        failed.append("suite (%s)" % ", ".join(sorted(worse)))
    if not args.test and suite == "codegen":
        notes.append("no --test ran; codegen_bench.py checked each program's answer")

    # Log, then the verdict.
    slug = re.sub(r"[^A-Za-z0-9.]+", "-", args.metric).strip("-")
    log = args.log or os.path.join(ROOT, "bench", "goals", slug + ".md")
    os.makedirs(os.path.dirname(log), exist_ok=True)
    if not os.path.exists(log):
        with open(log, "w") as f:
            f.write("# Goal: `%s` %s\n\nEvery try of the climb, kept or reverted "
                    "(ADR 0099, section 8). Started from %s.\n\n"
                    "| try | when | commit | value | target | result | note |\n"
                    "| ---: | --- | --- | ---: | ---: | --- | --- |\n"
                    % (args.metric, what, human(value)))
    best, at, tries = best_of(log)
    n = tries + 1
    dirty = "+" if git("status", "--porcelain", "--untracked-files=no").strip() else ""
    result = ("MET" if met else "NOT MET") if not failed else "NOT MET (guardrail: %s)" % failed[0].split(" ")[0]
    with open(log, "a") as f:
        f.write("| %d | %s | %s%s | %d | %d | %s | %s |\n"
                % (n, datetime.datetime.now().strftime("%Y-%m-%d %H:%M"),
                   git("rev-parse", "--short", "HEAD").strip(), dirty,
                   value, limit, result, args.note.replace("|", "/")))
    if not failed and (best is None or value < best):
        best, at = value, n
    guard = "OK" if not failed else "FAILED"
    print("GOAL %s = %s, target %s: %s; guardrails: %s; best %s at try %d of %d"
          % (args.metric, human(value), what, "MET" if met and not failed else "NOT MET",
             guard, human(best) if best is not None else "-", at, n))
    for g in failed:
        print("  guardrail failed: " + g)
    for note in notes:
        print("  note: " + note)
    print("  log: %s" % os.path.relpath(log, ROOT))
    return 0 if met and not failed else 1


if __name__ == "__main__":
    sys.exit(main())
