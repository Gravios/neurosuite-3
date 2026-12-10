#!/usr/bin/env bash
# Step timing (ndm_functions: ndm_now / ndm_elapsed, used by ndm_start to log
# how long each step took):
#   0. ndm_functions sets LC_NUMERIC=C (a decimal point whatever the locale)
#      and moves a set LC_ALL, which would override it, to LANG;
#   1. ndm_now is a number of seconds with a decimal point;
#   2. ndm_elapsed: "N.N s" under a minute, "M min SS.S s" past one;
#   3. without EPOCHREALTIME (bash 4) whole seconds still work;
#   4. ndm_start times each step it runs (its four dispatch loops do);
#   NEGATIVE CONTROL: a start in the future is 0.0 s, not negative.
set -u
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SCRIPTS="$HERE/../scripts"
fails=0
check() { if eval "$1"; then echo "  ok:   $2"; else echo "  FAIL: $2 (got: $3)"; fails=$((fails + 1)); fi; }
fn() { ( cd "$SCRIPTS" && bash -c 'source ./ndm_functions >/dev/null 2>&1; eval "$1"' _ "$1" ); }

env=$(cd "$SCRIPTS" && LC_ALL=C.utf8 LC_NUMERIC=POSIX bash -c 'source ./ndm_functions >/dev/null 2>&1; echo "${LC_NUMERIC}|${LC_ALL-unset}|${LANG}|$(printf "%.1f" 2.5)"')
check '[ "$env" = "C|unset|C.utf8|2.5" ]' "0. LC_NUMERIC=C; LC_ALL moved to LANG; printf writes 2.5" "$env"
now=$(fn 'ndm_now')
check '[[ "$now" =~ ^[0-9]+(\.[0-9]+)?$ ]]' "1. ndm_now is seconds with a decimal point" "$now"
short=$(fn 'ndm_elapsed $(awk -v n="$(ndm_now)" "BEGIN { printf \"%.6f\", n - 12.34 }")')
check '[[ "$short" =~ ^12\.[34]\ s$ ]]' "2. 12.34 s ago: 12.3 s" "$short"
long=$(fn 'ndm_elapsed $(awk -v n="$(ndm_now)" "BEGIN { printf \"%.6f\", n - 125.5 }")')
check '[[ "$long" =~ ^2\ min\ 0[56]\.[0-9]\ s$ ]]' "2. 125.5 s ago: 2 min 05.5 s" "$long"
old=$(fn 'unset EPOCHREALTIME; t=$(ndm_now); echo "$t $(ndm_elapsed $t)"')
check '[[ "$old" =~ ^[0-9]+\ [01]\.[0-9]\ s$ ]]' "3. without EPOCHREALTIME: whole seconds" "$old"
n=$(grep -c 't0=$(ndm_now)' "$SCRIPTS/ndm_start")
m=$(grep -c 'echo_info ".*$(ndm_elapsed $t0)"' "$SCRIPTS/ndm_start")
check '[ "$n" -eq 4 ] && [ "$m" -eq 4 ]' "4. ndm_start times the steps of its four dispatch loops (two graph phases, the node runner, its conversion pieces)" "$n starts, $m reports"
future=$(fn 'ndm_elapsed $(awk -v n="$(ndm_now)" "BEGIN { printf \"%.6f\", n + 100 }")')
check '[ "$future" = "0.0 s" ]' "NEGATIVE CONTROL: a start in the future is 0.0 s" "$future"
echo
[ $fails -eq 0 ] && echo "test_step_timing: PASS" || echo "test_step_timing: $fails FAIL"
exit $fails
