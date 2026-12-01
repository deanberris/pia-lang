#!/usr/bin/env bash
# Runs the harness piac --test wrote for tests/std/test_gen_run.pia, linked
# with Inputs/test_gen_run.c (ADR 0093). Every case of max_c and dec_c
# passes; bad_max fails exactly where b > a, and nowhere else.
# Each line is `i verdict result f case k`, and the harness exits 1, since
# a case failed.
set -uo pipefail
out="$("$1")"
status=$?
set -e
echo "$out"
[ "$status" -eq 1 ]
[ "$(grep -c '^[0-9]* pass [0-9]* max_c case ' <<<"$out")" -eq 16 ]
[ "$(grep -c '^[0-9]* pass -*[0-9]* dec_c case ' <<<"$out")" -eq 5 ]
! grep -q ' overflow ' <<<"$out"
# u8 edges 0, 1, 254, 255: b > a in 6 of the 16 rows.
[ "$(grep -c '^[0-9]* fail [0-9]* bad_max case ' <<<"$out")" -eq 6 ]
[ "$(grep -c '^[0-9]* pass [0-9]* bad_max case ' <<<"$out")" -eq 10 ]
