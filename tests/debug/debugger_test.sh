#!/bin/sh
# `piac -g` in a debugger (#658, steps 1 and 2): lines.pia, built with -g
# and linked with lines_main.c, stops at a breakpoint on a line of the Pia
# file, shows the loop's locals on its second iteration, and steps into the
# Pia function that line calls, whose parameters it shows. gdb on Linux,
# lldb on macOS. CI runs it after the tests, on the piac they built.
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
# A step stops at the body's first line, after the prologue that stores
# the parameters; the function's own line is accepted too.
body=$((bump + 1))

# The second stop on the call's line is the loop's second iteration, where
# `i` is 1 and `t` is 0, and the step goes into `bump t i` with those.
if [ "$(uname)" = Darwin ]; then
  dsymutil lines
  lldb --batch -o "breakpoint set --file lines.pia --line $call" -o run \
    -o continue -o 'thread backtrace' -o 'frame variable' -o step \
    -o 'thread backtrace' -o 'frame variable' -o kill \
    ./lines > out.txt 2>&1 || true
  stop="frame #0: .*total.* at lines.pia:$call:"
  stepped="frame #0: .*bump\\(t=0, i=1\\) at lines.pia:($bump|$body):"
  locals=") i = 1\$"
else
  gdb -nx -batch -ex "break lines.pia:$call" -ex run -ex continue -ex bt \
    -ex 'info locals' -ex step -ex bt -ex 'info args' -ex kill \
    ./lines > out.txt 2>&1 || true
  stop="^#0  .*total \\(.* at lines.pia:$call\$"
  stepped="^#0  .*bump \\(t=0, i=1\\) at lines.pia:($bump|$body)\$"
  locals="^i = 1\$"
fi
cat out.txt
grep -Eq "$stop" out.txt || { echo "FAIL: no stop at lines.pia:$call"; exit 1; }
grep -Eq "$locals" out.txt || { echo "FAIL: the loop's 'i' is not 1 on its second iteration"; exit 1; }
grep -Eq "$stepped" out.txt || { echo "FAIL: step did not reach bump (t=0, i=1) at lines.pia:$bump"; exit 1; }
echo "PASS"
