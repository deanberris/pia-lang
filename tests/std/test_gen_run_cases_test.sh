#!/usr/bin/env bash
# Runs the harness piac --test wrote for tests/std/test_gen_run.pia, linked
# with Inputs/test_gen_run.c (ADR 0093). Every case of max_c and dec_c
# passes; bad_max fails exactly where b > a, and nowhere else.
set -euo pipefail
out="$("$1")"
echo "$out"
[ "$(grep -c '^max_c .* pass ' <<<"$out")" -eq 16 ]
[ "$(grep -c '^dec_c .* pass ' <<<"$out")" -eq 5 ]
! grep -q ' overflow ' <<<"$out"
# u8 edges 0, 1, 254, 255: b > a in 6 of the 16 rows.
[ "$(grep -c '^bad_max .* fail ' <<<"$out")" -eq 6 ]
[ "$(grep -c '^bad_max .* pass ' <<<"$out")" -eq 10 ]
