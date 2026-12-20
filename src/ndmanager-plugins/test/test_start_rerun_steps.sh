#!/usr/bin/env bash
# NDM_RERUN_STEPS: run one step again on purpose (the Pipeline tab's "Run this
# step again" on a node).
#
# Pipeline: ndm_start -> ndm_hipass (n2) -> ndm_klustakwik (n3, in a loop of
# two rounds: n3@r1, n3@r2) -> ndm_stripdat (n4) -> ndm_gate (n5, last: a run
# ends paused there, exit 12).  The
# stand-ins log what ran and write through outputs_exist, as the real steps
# do; ndm_start, ndm_pipeline.py and the gate are the real ones.
#
#   * after a whole run, NDM_RERUN_STEPS=n3@r1 runs that step alone again
#     although its parameters did not change: told to replace its outputs (the
#     sort that was there, curated, kept as .prev); warned first, named
#     "asked for"; the steps after it are stale, not run;
#   * NDM_RERUN_STEPS=n3 (the node) runs every round of it;
#   * NEGATIVE CONTROL: the next plain run runs nothing again (it is not kept);
#   * a name that is no step, and a gate, are refused before anything runs;
#   * a step whose steps before it are not done is refused (what it is made
#     from is not there): run the pipeline up to it first;
#   * NEGATIVE CONTROL: n1 (the root) names no other step.
set -u
SCRIPTS="$(cd "$(dirname "$0")/../scripts" && pwd)"
python3 -c "import yaml" 2>/dev/null || { echo "SKIPPED: python3 with pyyaml is needed"; exit 0; }
TMP=$(mktemp -d) || exit 1
trap 'cd /; rm -rf "$TMP"' EXIT
fails=0
check() { if [ "$1" = 0 ]; then echo "  ok:   $2"; else echo "  FAIL: $2"; printf '%s\n' "${3:-}" | tail -16 | sed 's/^/        /'; fails=$((fails+1)); fi; }

mkdir -p "$TMP/bin"
export LOG="$TMP/log"
maker() {   # plugin-name output-suffix
	cat > "$TMP/bin/$1" <<SH
#!/usr/bin/env bash
source ndm_functions
session=\$1
outputs_exist \$session.$2 && exit \$OUTPUTS_EXIST
echo "\$NDM_NODE \$(basename \$0) overwrite=\${NDM_OVERWRITE:-0}" >> "\$LOG"
echo "made by \$NDM_NODE" > \$session.$2
exit 0
SH
	chmod +x "$TMP/bin/$1"
}
maker ndm_hipass fil
maker ndm_klustakwik clu.1
maker ndm_stripdat strip
export PATH="$TMP/bin:$SCRIPTS:$PATH"
start() { bash "$SCRIPTS/ndm_start" "$@" 2>&1 </dev/null; }

W="$TMP/w"; mkdir -p "$W"; cd "$W" || exit 1
cat > s.yaml <<'YAML'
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
YAML
mkdir s; head -c 4000 /dev/urandom > s/s.dat
cat > s.ndm.default.pipeline <<'PIPE'
nodes:
  - {id: n1, type: ndm_start}
  - {id: n2, type: ndm_hipass, base: root}
  - {id: n3, type: ndm_klustakwik, base: root}
  - {id: n5, type: ndm_gate, base: root, params: {waitFor: ''}}
  - {id: n4, type: ndm_stripdat, base: root}
edges:
  - {from: n1, to: n2}
  - {from: n2, to: n3}
  - {from: n3, to: n4}
  - {from: n4, to: n5}
loops:
  - {id: L1, rounds: 2, nodes: [n3]}
PIPE

out=$(start s); rc=$?
{ [ $rc = 0 ] || [ $rc = 12 ]; } && grep -q "^n3@r1 ndm_klustakwik" "$LOG" && [ -f s/s.strip ]
check $? "a whole run: every step runs" "rc=$rc
$out"

echo "curated by hand" > s/s.clu.1
: > "$LOG"
out=$(NDM_RERUN_STEPS=n3@r1 start s); rc=$?
{ [ $rc = 0 ] || [ $rc = 12 ]; } && [ "$(cat "$LOG")" = "n3@r1 ndm_klustakwik overwrite=1" ] \
	&& [ "$(cat s/s.clu.1)" = "made by n3@r1" ] && [ "$(cat s/s.clu.1.prev)" = "curated by hand" ]
check $? "NDM_RERUN_STEPS=n3@r1: that step alone runs again, told to replace its outputs; the curated sort is kept as .prev" "$(cat "$LOG")
$out"
first=$(echo "$out" | grep -n "REPLACING THEIR OUTPUTS: n3@r1 (klustakwik, asked for)" | cut -d: -f1)
ran=$(echo "$out" | grep -n "n3@r1 (ndm_klustakwik): asked for again (NDM_RERUN_STEPS)" | cut -d: -f1)
[ -n "$first" ] && [ -n "$ran" ] && [ "$first" -lt "$ran" ]
check $? "warned before any step runs, and named 'asked for'" "$out"
echo "$out" | grep -q "n4 (ndm_stripdat): done in an earlier run, .*: stale" && ! grep -q ndm_stripdat "$LOG"
check $? "the step after it is stale, not run again" "$out"

: > "$LOG"
out=$(NDM_RERUN_STEPS=n3 start s); rc=$?
{ [ $rc = 0 ] || [ $rc = 12 ]; } && [ "$(sort "$LOG" | tr '\n' ' ')" = "n3@r1 ndm_klustakwik overwrite=1 n3@r2 ndm_klustakwik overwrite=1 " ]
check $? "NDM_RERUN_STEPS=n3 (the node): every round of it runs again" "$(cat "$LOG")
$out"

: > "$LOG"
out=$(start s); rc=$?
[ ! -s "$LOG" ] && ! echo "$out" | grep -q "asked for again"
check $? "NEGATIVE CONTROL: the next plain run runs nothing again" "$(cat "$LOG")
$out"

: > "$LOG"
out=$(NDM_RERUN_STEPS=n9 start s); rc=$?
[ $rc != 0 ] && [ ! -s "$LOG" ] && echo "$out" | grep -q "NDM_RERUN_STEPS: n9 is no step of"
check $? "a name that is no step is refused before anything runs" "rc=$rc
$out"
out=$(NDM_RERUN_STEPS=n5 start s); rc=$?
[ $rc != 0 ] && [ ! -s "$LOG" ] && echo "$out" | grep -q "n5 is a gate: a gate is released"
check $? "a gate is refused: it is released, not run again" "rc=$rc
$out"
out=$(NDM_RERUN_STEPS=n1 start s); rc=$?
[ ! -s "$LOG" ] && ! echo "$out" | grep -q "asked for again"
check $? "NEGATIVE CONTROL: n1 (the root) names no other step" "rc=$rc
$out"

# `ndm status --json` gives each step the keys it is made from (the Pipeline
# tab offers "Run this step again" only when they are done)
deps=$(bash "$SCRIPTS/ndm" status --json s 2>/dev/null | python3 -c '
import json, sys
d = json.load(sys.stdin)
d = d[0] if isinstance(d, list) else d
print(" ".join(r["key"] + "<-" + ",".join(r.get("deps", [])) for r in d["steps"]))')
echo "$deps" | grep -q "n3@r1<-n2" && echo "$deps" | grep -q "n4<-n3@r2"
check $? "ndm status --json names what each step is made from (deps)" "$deps"

# a fresh session where nothing is done: n3 is made from n2, which is not there
W2="$TMP/w2"; mkdir -p "$W2/s"; cp "$W/s.yaml" "$W/s.ndm.default.pipeline" "$W2/"; head -c 4000 /dev/urandom > "$W2/s/s.dat"
cd "$W2" || exit 1
: > "$LOG"
out=$(NDM_RERUN_STEPS=n3@r1 start s); rc=$?
[ $rc != 0 ] && [ ! -s "$LOG" ] && echo "$out" | grep -q "n3@r1 is made from n2, which is not done: run the pipeline up to it first"
check $? "a step whose step before it is not done is refused before anything runs" "rc=$rc
$out"
out=$(NDM_RERUN_STEPS=n2 start s); rc=$?
grep -q "^n2 ndm_hipass" "$LOG"
check $? "NEGATIVE CONTROL: the first step (made from the recording alone) may be asked for in a fresh session" "rc=$rc
$out"

echo "test_start_rerun_steps: $([ $fails = 0 ] && echo PASS || echo "FAIL ($fails)")"
[ $fails = 0 ]
