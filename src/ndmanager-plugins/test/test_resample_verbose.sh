#!/usr/bin/env bash
# process_resample -v prints the input frame count and how many output samples
# were held at the int16 range (it parsed -v and printed nothing more).  A full-
# scale square wave overshoots in the interpolation filter, so some samples are
# held; a quiet sine is not.  NEGATIVE CONTROLS: the output is byte-identical
# with and without -v, and without -v neither line is printed.
#
# Run from anywhere:  bash src/ndmanager-plugins/test/test_resample_verbose.sh
# (PROCESS_RESAMPLE_BIN = the binary; ctest sets it, else the one on PATH)
set -u
BIN="${PROCESS_RESAMPLE_BIN:-$(command -v process_resample || true)}"
if [ -z "$BIN" ] || [ ! -x "$BIN" ]; then echo "SKIPPED: no process_resample (build it or set PROCESS_RESAMPLE_BIN)"; exit 0; fi
TMP="$(mktemp -d)" || exit 1
trap 'rm -rf "$TMP"' EXIT
python3 - "$TMP" <<'PY'
import sys, numpy as np
d = sys.argv[1]; n = 20000; t = np.arange(n)
sq = np.where((t // 50) % 2, 32767, -32768)
sine = 1000 * np.sin(2 * np.pi * t / 400)
np.c_[sq, sine].round().astype('<i2').tofile(f"{d}/loud.dat")
np.c_[sine, sine].round().astype('<i2').tofile(f"{d}/quiet.dat")
PY
fails=0
check() { if eval "$1"; then echo "  ok:   $2"; else echo "  FAIL: $2"; fails=$((fails + 1)); fi; }
"$BIN" -v -n 2 -f 20000,1250 "$TMP/loud.dat" "$TMP/loud.v.dat" > "$TMP/v.log" 2>&1; st=$?
check '[ $st -eq 0 ] && grep -q "Input frames   : 20000 (x ratio = 1250)" "$TMP/v.log"' "-v: the input frame count and the expected output"
held=$(sed -n 's/^Held at range  : \([0-9]*\) of .*/\1/p' "$TMP/v.log")
check '[ "${held:-0}" -gt 0 ]' "-v: a full-scale square wave has samples held at the range ($held)"
"$BIN" -v -n 2 -f 20000,1250 "$TMP/quiet.dat" "$TMP/quiet.v.dat" > "$TMP/q.log" 2>&1
check 'grep -q "^Held at range  : 0 of " "$TMP/q.log"' "-v: a quiet sine has none held"
"$BIN" -n 2 -f 20000,1250 "$TMP/loud.dat" "$TMP/loud.dat.out" > "$TMP/n.log" 2>&1; st=$?
check '[ $st -eq 0 ] && cmp -s "$TMP/loud.v.dat" "$TMP/loud.dat.out"' "NEGATIVE CONTROL: the output is the same with and without -v"
check '! grep -q "Input frames\|Held at range" "$TMP/n.log"' "NEGATIVE CONTROL: without -v, neither line"
echo
[ $fails -eq 0 ] && echo "test_resample_verbose: PASS" || echo "test_resample_verbose: $fails FAIL"
exit $fails
