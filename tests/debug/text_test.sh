#!/bin/sh
# `piac -g` changes no code (#658, step 4): each file given is compiled at
# -O3 to assembly with and without -g, and the instructions must be the
# same. Debug info is added after MLIR's passes and is no use to LLVM's, so
# only directives and labels may differ; a test file that does not compile
# on its own (it needs imports or embeds) is skipped.
#
#   tests/debug/text_test.sh <piac> <file.pia>...
#   tests/debug/text_test.sh --one <piac> <dir> <file.pia>   (one file)
set -u
if [ "$1" = --one ]; then
  piac=$2 work=$3 f=$4
  b=$work/$(basename "$f" .pia)
  # The second compile reuses the first's proofs.
  cache="--proof-cache=$b.cache"
  if ! "$piac" --emit=asm --no-lint -O3 "$cache" -o "$b.s" "$f" > "$b.log" 2>&1; then
    echo "skip $f"
    exit 0
  fi
  if ! "$piac" --emit=asm --no-lint -O3 -g "$cache" -o "$b.g.s" "$f" > "$b.log" 2>&1; then
    echo "FAIL: $f compiles without -g but not with it"
    cat "$b.log"
    exit 1
  fi
  # An instruction is a tab and a mnemonic; a directive starts with a dot.
  # -g adds temporary labels for line entries, so an instruction that names
  # one, such as the branch of an `@ordered` load, names it by its number
  # among them: compare it with that number taken out.
  tab=$(printf '\t')
  grep "^$tab[a-z]" "$b.s" | sed 's/Ltmp[0-9][0-9]*/Ltmp/g' > "$b.code"
  grep "^$tab[a-z]" "$b.g.s" | sed 's/Ltmp[0-9][0-9]*/Ltmp/g' > "$b.g.code"
  # A kernel placed on the GPU is embedded as a Metal library, which -g
  # makes larger by its line table and source; the host passes its size as
  # an immediate. So in a file with `@place(gpu)`, immediates may differ.
  if ! cmp -s "$b.code" "$b.g.code" && grep -q '@place(gpu)' "$f"; then
    sed 's/#-*[0-9][0-9]*/#N/g' "$b.code" > "$b.code.n"
    sed 's/#-*[0-9][0-9]*/#N/g' "$b.g.code" > "$b.g.code.n"
    mv "$b.code.n" "$b.code"
    mv "$b.g.code.n" "$b.g.code"
  fi
  if ! cmp -s "$b.code" "$b.g.code"; then
    echo "FAIL: -g changes the code of $f"
    diff "$b.code" "$b.g.code" | head -20
    exit 1
  fi
  echo "same $f ($(wc -l < "$b.code") instructions)"
  exit 0
fi

piac=$1
shift
work=${TEST_TMPDIR:-$(mktemp -d)}
jobs=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)
for f in "$@"; do printf '%s\n' "$f"; done |
  xargs -P "$jobs" -I{} sh "$0" --one "$piac" "$work" {} > "$work/results" 2>&1
cat "$work/results"
same=$(grep -c '^same ' "$work/results")
if grep -q '^FAIL' "$work/results"; then
  echo "FAIL: -g changed the code of $(grep -c '^FAIL' "$work/results") files"
  exit 1
fi
if [ "$same" -eq 0 ]; then
  echo "FAIL: no file compiled"
  exit 1
fi
echo "PASS: $same files have the same code with -g"
