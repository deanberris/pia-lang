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
# with --gpu), each the best of N runs (default 5) with the range in
# brackets, and whether the text matched.
set -eu

llama2c_commit=350e04fe35433e6d2941dce5a1f53308f87058eb

if [ "$#" -lt 2 ]; then
  sed -n '2,20p' "$0" | sed 's/^# \{0,1\}//'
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

prompt="Once upon a time"
steps=256

# Runs one command `runs` times; prints "best min max" tok/s and leaves the
# last run's text in $work/$2.txt.
measure() {
  name="$1"
  shift
  : > "$work/$name.rates"
  i=0
  while [ "$i" -lt "$runs" ]; do
    "$@" > "$work/$name.txt" 2> "$work/$name.err"
    sed -n 's/^achieved tok\/s: \([0-9.]*\).*/\1/p' "$work/$name.err" >> "$work/$name.rates"
    i=$((i + 1))
  done
  sort -n "$work/$name.rates" | awk '
    NR == 1 { lo = $1 } { hi = $1 }
    END { printf "%.0f %.0f %.0f\n", hi, lo, hi }'
}

# run.c prints the prompt and the generated text, then its speed; the
# `stories` command prints the same text. Compare the text only.
same_text() {
  if cmp -s "$work/$1.txt" "$work/$2.txt"; then echo yes; else echo no; fi
}

fmt() {
  set -- $1
  echo "$1 ($2 to $3)"
}

echo "| Model | run.c -O3 -ffast-math | Pia, CPU |$( [ "$gpu" -eq 1 ] && echo ' Pia, GPU |') Same text |"
echo "| --- | --- | --- |$( [ "$gpu" -eq 1 ] && echo ' --- |') --- |"
for model in stories260K stories15M; do
  [ -f "$data/$model.bin" ] || continue
  if [ "$model" = stories260K ]; then tok="$data/tok512.bin"; else tok="$data/tokenizer.bin"; fi
  c=$(measure "c_$model" "$work/run" "$data/$model.bin" -z "$tok" \
    -t 0 -n "$steps" -i "$prompt")
  p=$(measure "p_$model" "$stories" "$data/$model.safetensors" "$tok" \
    -t 0 -n "$steps" -i "$prompt" -g 0)
  same=$(same_text "c_$model" "p_$model")
  row="| $model | $(fmt "$c") | $(fmt "$p") |"
  if [ "$gpu" -eq 1 ]; then
    g=$(measure "g_$model" "$stories" "$data/$model.safetensors" "$tok" \
      -t 0 -n "$steps" -i "$prompt" -g 1)
    [ "$same" = yes ] && same=$(same_text "c_$model" "g_$model")
    row="$row $(fmt "$g") |"
  fi
  echo "$row $same |"
  if [ "$same" = no ]; then
    echo "text differs for $model:" >&2
    diff "$work/c_$model.txt" "$work/p_$model.txt" >&2 || true
  fi
done
