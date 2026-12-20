#!/usr/bin/env bash
# A step that is partly done (exit 13) lets the steps after it run, and the next
# run runs it again.
#
# fiber-kit with some spike groups failed and others sorted: exiting 0 recorded
# the whole step as done, so a run after the fix skipped it and the failed groups
# were never retried; exiting 1 stopped every step after it (the gate included).
#
# Pipeline: ndm_start -> ndm_fiber-kit (n2, a stand-in) -> ndm_gate-free step
# ndm_stripdat (n3, a stand-in).  The stand-in n2 exits 13 while the file
# s/fail-g2 is there (one "group" failed) and 0 when it is gone; it logs
# NDM_OVERWRITE and NDM_PARTLY_DONE.  ndm_start, ndm_pipeline.py and `ndm status`
# are the real ones.
#
#   * run 1: exit 0, n3 runs, n2 recorded "partial", ndm_start says to run again;
#     ndm status shows "partial" with "%", the Pipeline tab's run display (when
#     the ndmanager binary is there) a partial mark; the stand-in saw
#     NDM_PARTLY_DONE=13;
#   * run 2 (the failure fixed): n2 runs again, NDM_OVERWRITE=0 (only what failed
#     is redone), is done; n3 is named stale (it ran on the partial result);
#   * run 3: nothing runs (NEGATIVE CONTROL: done is done);
#   * partial, then n2's parameters changed: run again with NDM_OVERWRITE=1 (all
#     anew);
#   * NEGATIVE CONTROL: a step failing (exit 1) still stops the steps after it.
set -u
SCRIPTS="$(cd "$(dirname "$0")/../scripts" && pwd)"
python3 -c "import yaml" 2>/dev/null || { echo "SKIPPED: python3 with pyyaml is needed"; exit 0; }
TMP=$(mktemp -d) || exit 1
trap 'cd /; rm -rf "$TMP"' EXIT
fails=0
check() { if [ "$1" = 0 ]; then echo "  ok:   $2"; else echo "  FAIL: $2"; printf '%s\n' "${3:-}" | tail -14 | sed 's/^/        /'; fails=$((fails+1)); fi; }

mkdir -p "$TMP/bin"
export LOG="$TMP/log"
cat > "$TMP/bin/ndm_fiber-kit" <<'SH'
#!/usr/bin/env bash
source ndm_functions
echo "$NDM_NODE ndm_fiber-kit overwrite=${NDM_OVERWRITE:-} partly=${NDM_PARTLY_DONE:-}" >> "$LOG"
[ -e "$(dirname "$1")/fail-g1" ] && exit 1
[ -e "$(dirname "$1")/fail-g2" ] && { echo_warning "group 2 failed and was skipped"; exit ${NDM_PARTLY_DONE:-0}; }
exit 0
SH
cat > "$TMP/bin/ndm_stripdat" <<'SH'
#!/usr/bin/env bash
echo "$NDM_NODE ndm_stripdat" >> "$LOG"
exit 0
SH
chmod +x "$TMP/bin/"*
export PATH="$TMP/bin:$SCRIPTS:$PATH"
ndm() { bash "$SCRIPTS/ndm" "$@"; }
start() { bash "$SCRIPTS/ndm_start" "$@" 2>&1 </dev/null; }
pipeline() {   # value of n2
	cat > s.ndm.default.pipeline <<EOF
nodes:
  - {id: n1, type: ndm_start}
  - {id: n2, type: ndm_fiber-kit, base: root, params: {profile: '$1'}}
  - {id: n3, type: ndm_stripdat, base: root}
edges:
  - {from: n1, to: n2}
  - {from: n2, to: n3}
EOF
}
setup() {
	W=$(mktemp -d "$TMP/w.XXXX") || exit 1; cd "$W" || exit 1
	cat > s.yaml <<'EOF'
generalInfo:
  date: ~
acquisitionSystem: {nBits: 16, nChannels: 4, samplingRate: 20000}
programs:
  - name: ndm_start
    parameters:
      - {name: wideband, value: false}
      - {name: events, value: false}
      - {name: video, value: false}
      - {name: concatenation, value: false}
      - {name: spikes, value: false}
      - {name: lfp, value: false}
      - {name: log, value: false}
EOF
	mkdir s; head -c 4000 /dev/urandom > s/s.dat
	pipeline klusters
	: > "$LOG"
}

setup
touch s/fail-g2
out=$(start s); rc=$?
[ $rc = 0 ] && grep -q "^n3 ndm_stripdat" "$LOG" && grep -q "partly=13" "$LOG" \
	&& tail -1 <(grep "^n2	" s/s.ndm.default.state) | cut -f2 | grep -qx partial \
	&& echo "$out" | grep -q "n2 (ndm_fiber-kit): partly done" && echo "$out" | grep -q "run ndm_start again to retry"
check $? "run 1: the step partly done, the step after it runs, the state says partial, ndm_start says to run again" "rc=$rc
$out
$(cat "$LOG")"
st=$(cd s && ndm status s 2>&1)
echo "$st" | grep -q "% n2 .*partial .*partly done: the next run retries what failed"
check $? "ndm status shows the step as partial (%)" "$st"
ND=${NDMANAGER_BIN:-$(command -v ndmanager 2>/dev/null)}
if [ -n "$ND" ] && [ -x "$ND" ]
then
	out=$(QT_QPA_PLATFORM=offscreen HOME="$TMP" "$ND" --pipeline-status s.ndm.default.pipeline 2>/dev/null); rc=$?
	[ $rc = 0 ] && echo "$out" | grep -qx "n2 r0:partial" && echo "$out" | grep -qx "n3 r0:done"
	check $? "the Pipeline tab marks the step partial (◐), the step after it done" "rc=$rc
$out"
fi

rm s/fail-g2; : > "$LOG"
out=$(start s); rc=$?
[ $rc = 0 ] && grep -q "^n2 ndm_fiber-kit overwrite=0" "$LOG" && ! grep -q "^n3" "$LOG" \
	&& tail -1 <(grep "^n2	" s/s.ndm.default.state) | cut -f2 | grep -qx done \
	&& echo "$out" | grep -q "n2 (ndm_fiber-kit): partly done in an earlier run; running it again for what failed" \
	&& echo "$out" | grep -q "n3 (ndm_stripdat): done in an earlier run, from what n2 gave before it ran again: stale"
check $? "run 2: the step runs again (not overwrite: only what failed is redone), done; the step after it is named stale" "$out
$(cat "$LOG")"
: > "$LOG"
out=$(start s); rc=$?
[ $rc = 0 ] && ! grep -q "ndm_fiber-kit" "$LOG"
check $? "NEGATIVE CONTROL: run 3: a done step is not run again" "$out
$(cat "$LOG")"

setup
touch s/fail-g2
start s >/dev/null
pipeline best; rm s/fail-g2; : > "$LOG"
out=$(start s); rc=$?
grep -q "^n2 ndm_fiber-kit overwrite=1" "$LOG" && echo "$out" | grep -q "partly done in an earlier run, its parameters changed since; running it again, all of it"
check $? "partial, then its parameters changed: run again with NDM_OVERWRITE=1 (all anew)" "$out
$(cat "$LOG")"

setup
touch s/fail-g1
out=$(start s); rc=$?
[ $rc != 0 ] && ! grep -q "^n3" "$LOG" && echo "$out" | grep -q "n2 (ndm_fiber-kit) failed (exit 1); the steps after it are not run"
check $? "NEGATIVE CONTROL: a step failing (exit 1) still stops the steps after it" "$out"

[ $fails = 0 ] && echo "OK (0 failures)" || echo "FAILED ($fails failures)"
exit $((fails > 0))
