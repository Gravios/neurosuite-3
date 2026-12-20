#!/usr/bin/env bash
# process_shadowcluster takes the reference spike times from the .fet's last
# column and writes them to the merged .res, so a .fet that is not of the
# reference .res would replace the .res with other times.  It now checks the
# .res against the .fet's time column when the .res is there.  The check comes
# before any other reference file is read, so the runs below stop either at it
# or at the next file (the .clu, absent): reaching the .clu means it passed.
# NEGATIVE CONTROLS: a matching .res and no .res at all both get past it.
#
# Run from anywhere:  bash src/ndmanager-plugins/test/test_shadowcluster_ref_res.sh
# (PROCESS_SHADOWCLUSTER_BIN = the binary; ctest sets it, else the one on PATH)
set -u
BIN="${PROCESS_SHADOWCLUSTER_BIN:-$(command -v process_shadowcluster || true)}"
if [ -z "$BIN" ] || [ ! -x "$BIN" ]; then echo "SKIPPED: no process_shadowcluster (build it or set PROCESS_SHADOWCLUSTER_BIN)"; exit 0; fi
TMP="$(mktemp -d)" || exit 1
trap 'rm -rf "$TMP"' EXIT
python3 - "$TMP" <<'PY'
import sys, numpy as np
d = sys.argv[1]
ts = np.array([100, 250, 400, 900], np.int64)
fet = np.c_[np.arange(12).reshape(4, 3), ts].astype(np.int64)        # 3 features + time
with open(f"{d}/ref.fet.1", "wb") as fh:
    np.array([4], np.int32).tofile(fh); fet.tofile(fh)
ts.tofile(f"{d}/good.res")
np.array([100, 250, 401, 900], np.int64).tofile(f"{d}/shifted.res")
ts[:3].tofile(f"{d}/short.res")
PY
fails=0
check() { if eval "$1"; then echo "  ok:   $2"; else echo "  FAIL: $2"; fails=$((fails + 1)); fi; }
run() { "$BIN" --ref "$TMP/ref" --new "$TMP/new" --grp 1 --nChan 2 --wav 16 > "$TMP/out.log" 2>&1; }
res() { rm -f "$TMP/ref.res.1"; [ -n "$1" ] && cp "$TMP/$1.res" "$TMP/ref.res.1"; }

res shifted; run; st=$?
check '[ $st -ne 0 ] && grep -q "spike 2: .*says 401, the time column of .* 400" "$TMP/out.log" && ! grep -q "ref.clu" "$TMP/out.log"' \
      "a .res one sample off at spike 2: refused, naming the spike and both times"
res short; run; st=$?
check '[ $st -ne 0 ] && grep -q "has 3 spikes, .* 4" "$TMP/out.log"' "a .res with fewer spikes than the .fet: refused"
res good; run; st=$?
check '[ $st -ne 0 ] && grep -q "cannot read .*ref.clu.1" "$TMP/out.log"' "NEGATIVE CONTROL: the matching .res passes (the run goes on to the .clu)"
res ""; run; st=$?
check '[ $st -ne 0 ] && grep -q "cannot read .*ref.clu.1" "$TMP/out.log"' "NEGATIVE CONTROL: no .res: merged from the .fet as before"

echo
[ $fails -eq 0 ] && echo "test_shadowcluster_ref_res: PASS" || echo "test_shadowcluster_ref_res: $fails FAIL"
exit $fails
