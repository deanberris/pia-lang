#!/bin/sh
# Tokens per second of the proved `stories` command against llama2.c's
# run.c on the same machine (ADR 0067, E1).
#
# run.c is fetched at a pinned commit and built with -O3 -ffast-math, the
# fastest flags llama2.c's Makefile documents for one thread, so it may
# reorder and fuse any float operation; Pia's kernels may only reassociate
# the sums and fuse the products their @fp licences name, and every
# activation stays proved finite and bounded. Both run greedily (-t 0) from
# the same prompt for the same number of steps, and the script checks that
# they generate the same text before it reports a speed. Both report tokens
# after the first over the time after the first token, so neither counts
# loading the model.
#
# Usage:
#   examples/llm/fetch_stories.sh data --15m
#   bazel build -c opt //examples/llm:stories
#   tools/llm/bench_stories.sh bazel-bin/examples/llm/stories data [--gpu] [--runs N]
#
# It prints a Markdown table: model, run.c tok/s, Pia tok/s (CPU, and GPU
# with --gpu), each the best of N runs (default 5) with the median in
# brackets, Pia's best and median over run.c's, and whether the text
# matched. A second table gives each program's whole run, process start to
# exit, in milliseconds, and run.c's time over Pia's, so that loading the
# model, checking it and encoding the prompt count too. The runs alternate between the programs, so a change in the
# machine's load falls on both. One run is too short to resolve a few
# percent, so stories260K (about 10 ms a run) gets 10 N runs and
# stories15M (about 0.3 s) gets 3 N.
set -eu

llama2c_commit=350e04fe35433e6d2941dce5a1f53308f87058eb

if [ "$#" -lt 2 ]; then
  sed -n '2,25p' "$0" | sed 's/^# \{0,1\}//'
  exit 2
fi
stories="$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"
data="$(cd "$2" && pwd)"
shift 2
gpu=0
runs=5
while [ "$#" -gt 0 ]; do
  case "$1" in
    --gpu) gpu=1 ;;
    --runs) shift; runs="$1" ;;
    *) echo "unknown option $1" >&2; exit 2 ;;
  esac
  shift
done

work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

curl -sSfL --retry 3 -o "$work/run.c" \
  "https://raw.githubusercontent.com/karpathy/llama2.c/$llama2c_commit/run.c"
cc -O3 -ffast-math -o "$work/run" "$work/run.c" -lm

# timeit FILE CMD...: runs CMD and appends its wall time in milliseconds,
# from before the process starts to after it exits, to FILE.
cat > "$work/timeit.c" <<'EOF_C'
#include <stdio.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
int main(int argc, char **argv) {
  struct timespec a, b;
  int status = 1;
  if (argc < 3) return 2;
  clock_gettime(CLOCK_MONOTONIC, &a);
  pid_t pid = fork();
  if (pid == 0) {
    execvp(argv[2], argv + 2);
    _exit(127);
  }
  if (pid < 0 || waitpid(pid, &status, 0) < 0) return 1;
  clock_gettime(CLOCK_MONOTONIC, &b);
  FILE *f = fopen(argv[1], "a");
  if (!f) return 1;
  fprintf(f, "%.3f\n", (b.tv_sec - a.tv_sec) * 1e3 + (b.tv_nsec - a.tv_nsec) / 1e6);
  fclose(f);
  return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}
EOF_C
cc -O2 -o "$work/timeit" "$work/timeit.c"

prompt="Once upon a time"
steps=256

# One run of a command, named $1: appends its tok/s to $work/$1.rates and
# its wall time, process start to exit, to $work/$1.walls, and leaves its
# text in $work/$1.txt.
once() {
  name="$1"
  shift
  "$work/timeit" "$work/$name.walls" "$@" > "$work/$name.txt" 2> "$work/$name.err"
  sed -n 's/^achieved tok\/s: \([0-9.]*\).*/\1/p' "$work/$name.err" >> "$work/$name.rates"
}

# Prints "best median" of the wall times in $work/$1.walls, in ms.
wall() {
  sort -n "$work/$1.walls" | awk '
    { v[NR] = $1 }
    END {
      m = (NR % 2) ? v[(NR + 1) / 2] : (v[NR / 2] + v[NR / 2 + 1]) / 2
      printf "%.1f %.1f\n", v[1], m
    }'
}

# run.c's time over Pia's, best and median, so above 1 is Pia faster.
wall_ratio() {
  echo "$1 $2" | awk '{ printf "%.2f (%.2f)\n", $1 / $3, $2 / $4 }'
}

# Prints "best median" of the rates in $work/$1.rates.
summary() {
  sort -n "$work/$1.rates" | awk '
    { v[NR] = $1 }
    END {
      m = (NR % 2) ? v[(NR + 1) / 2] : (v[NR / 2] + v[NR / 2 + 1]) / 2
      printf "%.0f %.0f\n", v[NR], m
    }'
}

# run.c prints the prompt and the generated text, then its speed; the
# `stories` command prints the same text. Compare the text only.
same_text() {
  if cmp -s "$work/$1.txt" "$work/$2.txt"; then echo yes; else echo no; fi
}

fmt() {
  set -- $1
  echo "$1 ($2)"
}

# Pia over run.c, best and median: "0.97 (0.96)".
ratio() {
  echo "$1 $2" | awk '{ printf "%.2f (%.2f)\n", $3 / $1, $4 / $2 }'
}

walls=""
echo "| Model | run.c -O3 -ffast-math | Pia, CPU |$( [ "$gpu" -eq 1 ] && echo ' Pia, GPU |') Pia/run.c | Same text |"
echo "| --- | --- | --- |$( [ "$gpu" -eq 1 ] && echo ' --- |') --- | --- |"
for model in stories260K stories15M; do
  [ -f "$data/$model.bin" ] || continue
  if [ "$model" = stories260K ]; then
    tok="$data/tok512.bin"
    n=$((runs * 10))
  else
    tok="$data/tokenizer.bin"
    n=$((runs * 3))
  fi
  for name in c p g; do
    : > "$work/${name}_$model.rates"
    : > "$work/${name}_$model.walls"
  done
  i=0
  while [ "$i" -lt "$n" ]; do
    once "c_$model" "$work/run" "$data/$model.bin" -z "$tok" \
      -t 0 -n "$steps" -i "$prompt"
    once "p_$model" "$stories" "$data/$model.safetensors" "$tok" \
      -t 0 -n "$steps" -i "$prompt" -g 0
    if [ "$gpu" -eq 1 ]; then
      once "g_$model" "$stories" "$data/$model.safetensors" "$tok" \
        -t 0 -n "$steps" -i "$prompt" -g 1
    fi
    i=$((i + 1))
  done
  c=$(summary "c_$model")
  p=$(summary "p_$model")
  same=$(same_text "c_$model" "p_$model")
  row="| $model | $(fmt "$c") | $(fmt "$p") |"
  if [ "$gpu" -eq 1 ]; then
    g=$(summary "g_$model")
    [ "$same" = yes ] && same=$(same_text "c_$model" "g_$model")
    row="$row $(fmt "$g") |"
  fi
  echo "$row $(ratio "$c" "$p") | $same |"
  if [ "$same" = no ]; then
    echo "text differs for $model:" >&2
    diff "$work/c_$model.txt" "$work/p_$model.txt" >&2 || true
  fi
  cw=$(wall "c_$model")
  pw=$(wall "p_$model")
  walls="$walls| $model | $(fmt "$cw") | $(fmt "$pw") | $(wall_ratio "$cw" "$pw") |
"
done

# The whole run of each process, from before it starts to after it exits:
# loading, checking and encoding included, as a user waits for it.
echo
echo "End to end, ms from process start to exit, best (median):"
echo
echo "| Model | run.c -O3 -ffast-math | Pia, CPU | run.c/Pia |"
echo "| --- | --- | --- | --- |"
printf '%s' "$walls"
