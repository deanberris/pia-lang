#!/bin/sh
# `piac -g` in a debugger (#658, step 1): lines.pia, built with -g and
# linked with lines_main.c, stops at a breakpoint on a line of the Pia file
# and steps into the Pia function that line calls. gdb on Linux, lldb on
# macOS. CI runs it after the tests, on the piac they built.
#
#   tests/debug/debugger_test.sh <piac>
set -eu
# Absolute, since the script works in a directory of its own.
piac=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
here=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
cp "$here/lines.pia" "$here/lines_main.c" .
"$piac" --emit=obj -g -O0 --no-lint -o lines.o lines.pia
cc -g -O0 -o lines lines_main.c lines.o
# The line of the call in `total`'s loop, and of `bump`'s `let`.
call=$(grep -n 't <- bump t i' lines.pia | cut -d: -f1)
bump=$(grep -n '^let bump' lines.pia | cut -d: -f1)
# A step stops at the function's line (gdb) or its body's (lldb).
body=$((bump + 1))

if [ "$(uname)" = Darwin ]; then
  dsymutil lines
  lldb --batch -o "breakpoint set --file lines.pia --line $call" -o run \
    -o 'thread backtrace' -o step -o 'thread backtrace' -o kill \
    ./lines > out.txt 2>&1 || true
  stop="frame #0: .*total at lines.pia:$call:"
  stepped="frame #0: .*bump at lines.pia:($bump|$body):"
else
  gdb -nx -batch -ex "break lines.pia:$call" -ex run -ex bt -ex step -ex bt \
    -ex kill ./lines > out.txt 2>&1 || true
  stop="^#0  .*total \\(.* at lines.pia:$call\$"
  stepped="^#0  .*bump \\(.* at lines.pia:($bump|$body)\$"
fi
cat out.txt
grep -Eq "$stop" out.txt || { echo "FAIL: no stop at lines.pia:$call"; exit 1; }
grep -Eq "$stepped" out.txt || { echo "FAIL: step did not reach bump at lines.pia:$bump"; exit 1; }
echo "PASS"
