#!/usr/bin/env bash
# ndm_start running a pipeline file node by node: two cleaning rounds.
#
# The graph: ndm_extractemg -> loop of 2 rounds [ndm_hipass -> ndm_detectspikes
# (thresholdFactor 4.5, then 3.5) -> ndm_extractspikes with rows standard and
# stderiv -> ndm_pca on each row, and two ndm_pca on the stderiv row (stderiv,
# stderivex) -> ndm_klustakwik (round 1 only) / ndm_fiber-kit (round 2 only)
# -> ndm_gate -> ndm_stripdat] -> ndm_lfp.  The steps are stand-ins that log
# what they were given; ndm_extractemg and ndm_stripdat make the signal bases
# as the real ones do (s-e.dat, then in place s-es1.dat, s-es1s2.dat).
#
#   * each node's own parameters reach its step (NDM_NODE_PARAMS): the rows'
#     methods, the round table's thresholds, ${round};
#   * a signal step runs on the newest signal base: round 1 on s-e, round 2 on
#     s-es1, ndm_lfp on s-es1s2; ndm_extractemg on s;
#   * the gate pauses the run (exit 12); ndm_gate --release lets the next run
#     go on, and the steps done before are not run again; a gate waiting for
#     newer:${base}.clu.* opens by itself once that file is saved;
#   * at the end only s.dat and s-es1s2.dat are on disk;
#   * NDM_RERUN=1 runs each round on its own recording again (the base comes
#     from the plan, not from what is on disk); a .partial left by an
#     interrupted in-place strip stops the run before any step;
#   * a failed step: the steps after it are not run, the others are;
#   * `ndm_start rat01` beside rat01.yaml and rat01/ runs that directory, and
#     `ndm_gate --release KEY rat01` from there finds the gates in rat01/;
#     NEGATIVE CONTROL: without such a directory the run is refused;
#   * NEGATIVE CONTROL: without the pipeline file the node parameters are not
#     used (a step reads its programs: entry).
set -u
SCRIPTS="$(cd "$(dirname "$0")/../scripts" && pwd)"
python3 -c "import yaml" 2>/dev/null || { echo "SKIPPED: python3 with pyyaml is needed"; exit 0; }
TMP=$(mktemp -d) || exit 1
trap 'cd /; rm -rf "$TMP"' EXIT
fails=0
check() { if [ "$1" = 0 ]; then echo "  ok:   $2"; else echo "  FAIL: $2"; printf '%s\n' "$3" | tail -12 | sed 's/^/        /'; fails=$((fails+1)); fi; }

mkdir -p "$TMP/bin"
export LOG="$TMP/log"
stub() {   # name [extra body]
	cat > "$TMP/bin/$1" <<SH
#!/usr/bin/env bash
source ndm_functions
program=\$(basename \$0)
session=\$1
m=\$(read_script_parameter \$session method); t=\$(read_script_parameter \$session thresholdFactor)
echo "\${NDM_NODE:-none} \$program \$(basename \$session) method=\$m thr=\$t round=\${NDM_ROUND:-}" >> "\$LOG"
${2:-}
exit 0
SH
	chmod +x "$TMP/bin/$1"
}
for s in ndm_hipass ndm_detectspikes ndm_extractspikes ndm_pca ndm_fiber-kit ndm_lfp; do stub $s; done
stub ndm_klustakwik '[ -n "${FAIL_KK:-}" ] && exit 1'
stub ndm_extractemg 'c=$(ndm_lineage current "$session") || exit 1; [[ "$c" == "$session-e"* ]] && exit 0; cp "$session.dat" "$session-e.dat"; ndm_lineage record "$session-e" --parent "$session" --step ndm_extractemg --code e; ndm_lineage ensure-yaml "$session-e" >/dev/null'
stub ndm_stripdat 'r=$(read_script_parameter $session round); o=$(ndm_lineage strip-target "$session" $r) || exit 1; mv "$session.dat" "$o.dat"; ndm_lineage record "$o" --parent "$session" --step ndm_stripdat --code "s${o##*s}" --in-place; ndm_lineage ensure-yaml "$o" >/dev/null'

cd "$TMP"
cat > tpl.yaml <<'EOF'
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
  - name: ndm_detectspikes
    parameters:
      - {name: thresholdFactor, value: '9.9'}
EOF
cat > tpl.ndm.default.pipeline <<'EOF'
nodes:
  - {id: n1, type: ndm_start}
  - {id: n2, type: ndm_extractemg}
  - {id: n3, type: ndm_hipass}
  - {id: n4, type: ndm_detectspikes, params: {thresholdFactor: '4.5'}}
  - id: n5
    type: ndm_extractspikes
    params: {method: ''}
    rows: [{method: standard}, {method: stderiv}]
  - {id: n6, type: ndm_pca, params: {method: '${method}'}}
  - {id: n7, type: ndm_pca, params: {method: stderiv}}
  - {id: n8, type: ndm_pca, params: {method: stderivex}}
  - {id: n9, type: ndm_klustakwik, rounds: '1', params: {method: '${method}'}}
  - {id: n10, type: ndm_fiber-kit, rounds: '2', params: {method: '${method}'}}
  - {id: n11, type: ndm_gate, params: {waitFor: manual, note: 'curate round ${round}'}}
  - {id: n12, type: ndm_stripdat, params: {round: '${round}'}}
  - {id: n13, type: ndm_lfp}
edges:
  - {from: n1, to: n2}
  - {from: n2, to: n3}
  - {from: n3, to: n4}
  - {from: n4, to: n5}
  - {from: n5, to: n6}
  - {from: n5, to: n7, row: 2}
  - {from: n5, to: n8, row: 2}
  - {from: n7, to: n9}
  - {from: n7, to: n10}
  - {from: n9, to: n11}
  - {from: n10, to: n11}
  - {from: n11, to: n12}
  - {from: n12, to: n13}
loops:
  - {id: L1, rounds: 2, nodes: [n3, n4, n5, n6, n7, n8, n9, n10, n11, n12], table: {n4.thresholdFactor: ['4.5', '3.5']}}
EOF
mkdir s && head -c 8000 /dev/urandom > s/s.dat
start() { (PATH="$TMP/bin:$SCRIPTS:$PATH" bash "$SCRIPTS/ndm_start" tpl.yaml s 2>&1 </dev/null); }

out=$(start); rc=$?
expect1="n2 ndm_extractemg s method= thr= round=
n3@r1 ndm_hipass s-e method= thr= round=1
n4@r1 ndm_detectspikes s-e method= thr=4.5 round=1
n5@r1#1 ndm_extractspikes s-e method=standard thr= round=1
n5@r1#2 ndm_extractspikes s-e method=stderiv thr= round=1
n6@r1#1 ndm_pca s-e method=standard thr= round=1
n6@r1#2 ndm_pca s-e method=stderiv thr= round=1
n7@r1 ndm_pca s-e method=stderiv thr= round=1
n8@r1 ndm_pca s-e method=stderivex thr= round=1
n9@r1 ndm_klustakwik s-e method=stderiv thr= round=1"
[ $rc = 12 ] && [ "$(cat "$LOG")" = "$expect1" ] && echo "$out" | grep -q "Paused at gate n11@r1: curate round 1"
check $? "round 1 on s-e: rows, two pca on the stderiv row, thresholds 4.5; paused at the gate (exit 12)" "$out
$(cat "$LOG")"

: > "$LOG"
out=$(start); rc=$?
[ $rc = 12 ] && [ ! -s "$LOG" ] && echo "$out" | grep -q "n4@r1 (ndm_detectspikes): done in an earlier run"
check $? "not released: the next run pauses at the same gate and runs nothing again" "$out
$(cat "$LOG")"

# a mistyped key is refused: it would release nothing and the run would pause again
gout=$(cd s && PATH="$SCRIPTS:$PATH" bash "$SCRIPTS/ndm_gate" --release 'n11' s 2>&1); grc=$?
[ $grc != 0 ] && ! grep -q "released" s/s.ndm.default.gates && echo "$gout" | grep -q "Waiting: n11@r1"
check $? "ndm_gate --release with a key no run waits at: refused, the waiting key named" "$gout"
gout=$(cd s && PATH="$SCRIPTS:$PATH" bash "$SCRIPTS/ndm_gate" --release 'n11@r1' s 2>&1); grc=$?
[ $grc = 0 ] && grep -q "^n11@r1	released" s/s.ndm.default.gates
check $? "NEGATIVE CONTROL: the key the run waits at is released" "$gout"
out=$(start); rc=$?
expect2="n3@r2 ndm_hipass s-es1 method= thr= round=2
n4@r2 ndm_detectspikes s-es1 method= thr=3.5 round=2
n5@r2#1 ndm_extractspikes s-es1 method=standard thr= round=2
n5@r2#2 ndm_extractspikes s-es1 method=stderiv thr= round=2
n6@r2#1 ndm_pca s-es1 method=standard thr= round=2
n6@r2#2 ndm_pca s-es1 method=stderiv thr= round=2
n7@r2 ndm_pca s-es1 method=stderiv thr= round=2
n8@r2 ndm_pca s-es1 method=stderivex thr= round=2
n10@r2 ndm_fiber-kit s-es1 method=stderiv thr= round=2"
[ $rc = 12 ] && [ "$(cat "$LOG")" = "$(printf 'n12@r1 ndm_stripdat s-e method= thr= round=1\n%s' "$expect2")" ]
check $? "released: strip round 1 (s-e -> s-es1), round 2 on s-es1 with 3.5 and fiber-kit, paused at gate 2" "$out
$(cat "$LOG")"

# gate 2 waits for a curated .clu instead
python3 - tpl.ndm.default.pipeline <<'PY'
import sys
p = sys.argv[1]; s = open(p).read()
open(p, "w").write(s.replace("waitFor: manual", 'waitFor: "newer:${base}.clu.*"'))
PY
: > "$LOG"
out=$(start); rc=$?
[ $rc = 12 ] && [ ! -s "$LOG" ]
check $? "a gate waiting for newer:\${base}.clu.*: no such file yet, still paused" "$out"
sleep 1; : > s/s-es1.clu.stderiv.1
: > "$LOG"
out=$(start); rc=$?
[ $rc = 0 ] && [ "$(cat "$LOG")" = "n12@r2 ndm_stripdat s-es1 method= thr= round=2
n13 ndm_lfp s-es1s2 method= thr= round=" ]
check $? "the .clu saved: the gate opens, strip round 2 (s-es1 -> s-es1s2), ndm_lfp on s-es1s2" "$out
$(cat "$LOG")"
[ "$(cd s && ls *.dat | tr '\n' ' ')" = "s-es1s2.dat s.dat " ]
check $? "two recordings on disk: s.dat and s-es1s2.dat ($(cd s && ls *.dat | tr '\n' ' '))" ""

# a resumed run checks each done step's parameters: a changed node runs again
: > "$LOG"
out=$(start); rc=$?
[ $rc = 0 ] && [ ! -s "$LOG" ]
check $? "NEGATIVE CONTROL: nothing changed, nothing runs again" "$out
$(cat "$LOG")"
python3 - tpl.ndm.default.pipeline <<'PY'
import sys
p = sys.argv[1]; s = open(p).read()
open(p, "w").write(s.replace("{id: n13, type: ndm_lfp}", "{id: n13, type: ndm_lfp, params: {method: x}}"))
PY
: > "$LOG"
out=$(start); rc=$?
[ $rc = 0 ] && [ "$(cut -d' ' -f1 "$LOG")" = "n13" ] && echo "$out" | grep -q "n13 .*parameters or base changed"
check $? "a node's parameters changed after it ran: that step (and only it) runs again" "$out
$(cat "$LOG")"
# a step in the middle changed: it runs again; the gate after it closes again (what
# it let pass has changed) and the done steps after it are stale, in every later run
python3 - tpl.ndm.default.pipeline <<'PY'
import sys
p = sys.argv[1]; s = open(p).read()
open(p, "w").write(s.replace("params: {method: '${method}'}}\n  - {id: n11", "params: {method: x}}\n  - {id: n11", 1))
PY
: > "$LOG"
out=$(start); rc=$?
[ $rc = 12 ] && [ "$(cut -d' ' -f1 "$LOG")" = "n10@r2" ] \
	&& echo "$out" | grep -q "n11@r2 (ndm_gate): what it let pass has changed" \
	&& echo "$out" | grep -q "Paused at gate n11@r2" && ! echo "$out" | grep -q "n9@r1.*stale"
check $? "a step in the middle changed: it alone runs again, and the released gate after it closes again (paused)" "$out
$(cat "$LOG")"
: > "$LOG"
out=$(start); rc=$?
[ $rc = 12 ] && [ ! -s "$LOG" ] && echo "$out" | grep -q "Paused at gate n11@r2"
check $? "the next run is still paused there (the gate's reset is not forgotten)" "$out"
(cd s && PATH="$SCRIPTS:$PATH" bash "$SCRIPTS/ndm_gate" --release 'n11@r2' s >/dev/null 2>&1)
for again in 1 2; do
	: > "$LOG"
	out=$(start); rc=$?
	[ $rc = 0 ] && [ ! -s "$LOG" ] \
		&& echo "$out" | grep -q "n12@r2 (ndm_stripdat): done in an earlier run, from what .* gave .*stale" \
		&& echo "$out" | grep -q "n13 (ndm_lfp): .*stale" && ! echo "$out" | grep -q "n9@r1.*stale" \
		&& ! echo "$out" | grep -q "n11@r2.*closes again"
	check $? "released again, run $again: the strip and the LFP after it are named stale (not run), round 1 is not; the gate stays open" "$out"
done
# NEGATIVE CONTROL: a run state from before (no chain digest) is never called stale
cp s/s.ndm.default.state state.keep
cut -f1-4 state.keep > s/s.ndm.default.state
out=$(start); rc=$?
[ $rc = 0 ] && ! echo "$out" | grep -q "stale"
check $? "NEGATIVE CONTROL: a run state without chain digests: nothing is called stale" "$out"
cp state.keep s/s.ndm.default.state; rm -f state.keep

# a re-run of everything (NDM_RERUN=1) after both strips: each round still on
# its own recording (from the plan), not on the newest one on disk
: > "$LOG"
out=$(NDM_RERUN=1 start); rc=$?
grep -q "^n3@r1 ndm_hipass s-e " "$LOG" && grep -q "^n4@r1 ndm_detectspikes s-e " "$LOG" \
	&& ! grep -q "@r1.* s-es1 " "$LOG" && [ $rc = 12 ] && ! grep -q "ndm_stripdat" "$LOG"
check $? "NDM_RERUN=1 after round 2: round 1's steps run on s-e again, not on s-es1s2; its gates start over (paused, no strip)" "$out
$(cat "$LOG")"

# an interrupted in-place strip: its .partial stops the run before any step
mv s/s-es1s2.dat s/s-es1s2.dat.partial
: > "$LOG"
out=$(NDM_RERUN=1 start); rc=$?
[ ! -s "$LOG" ] && echo "$out" | grep -q "s-es1s2.dat.partial is left from an interrupted in-place run"
check $? "a .partial: nothing runs, the message names it and the replay" "$out
$(cat "$LOG")"
mv s/s-es1s2.dat.partial s/s-es1s2.dat

# a failed step
rm -rf s && mkdir s && head -c 8000 /dev/urandom > s/s.dat
: > "$LOG"
out=$(FAIL_KK=1 start); rc=$?
[ $rc = 1 ] && ! grep -q "ndm_gate\|ndm_stripdat\|@r2" "$LOG" && grep -q "n8@r1 ndm_pca" "$LOG" \
	&& echo "$out" | grep -q "n11@r1 (ndm_gate): not run, n9@r1 did not complete" \
	&& echo "$out" | grep -q "n13 (ndm_lfp): not run"
check $? "ndm_klustakwik fails: the gate, the strip, round 2 and ndm_lfp are not run; the other pca are; exit 1" "$out
$(cat "$LOG")"

# a malformed pipeline file: the planner names the node, no traceback
for bad in "rounds: x|node n9: rounds: 'x'" "row: two|edge n5 -> n7: row: 'two'" "loops: [|while parsing"; do
	pat=${bad%%|*}; want=${bad#*|}
	case "$pat" in
		"rounds: x") sed_from="rounds: '1'"; sed_to="rounds: x" ;;
		"row: two")  sed_from="row: 2}"; sed_to="row: two}" ;;
		*)           sed_from="loops:"; sed_to="loops: [" ;;
	esac
	python3 - tpl.ndm.default.pipeline bad.pipeline "$sed_from" "$sed_to" <<'PY'
import sys
s = open(sys.argv[1]).read()
open(sys.argv[2], "w").write(s.replace(sys.argv[3], sys.argv[4], 1))
PY
	perr=$(python3 "$SCRIPTS/ndm_pipeline.py" plan bad.pipeline 2>&1); prc=$?
	[ $prc = 1 ] && echo "$perr" | grep -qF "$want" && ! echo "$perr" | grep -q Traceback
	check $? "a bad '$pat' in the pipeline file: exit 1, '$want' named, no traceback" "$perr"
done
python3 "$SCRIPTS/ndm_pipeline.py" plan tpl.ndm.default.pipeline >/dev/null 2>&1
check $? "NEGATIVE CONTROL: the file itself plans" ""

# a loop-table entry for a parameter the node does not list reaches the step (it was dropped)
cat > tbl.pipeline <<'PIPE'
nodes:
  - {id: n1, type: ndm_start}
  - {id: n2, type: ndm_stripdat, params: {method: stderiv}}
edges:
  - {from: n1, to: n2}
loops:
  - {id: L1, rounds: 2, nodes: [n2], table: {n2.cluStage: ['', r1], n2.method: [a, b]}}
PIPE
tp=$(python3 "$SCRIPTS/ndm_pipeline.py" plan tbl.pipeline | python3 -c "
import sys, json
for l in sys.stdin:
    s = json.loads(l)
    if s['key'] == 'n2@r2':
        print(dict(s['params']))")
[ "$tp" = "{'method': 'b', 'cluStage': 'r1'}" ]
check $? "a loop table sets a parameter the node does not list (n2.cluStage r1 in round 2), and one it does (method)" "$tp"
rm -f tbl.pipeline
rm -f bad.pipeline

# One session, as the workflow page types it: `ndm_start rat01` beside rat01.yaml and
# rat01/ runs that directory (no directory named, no suffix in the parameter file),
# and `ndm_gate --release KEY rat01` from the same place finds the run's gates in rat01/.
cp tpl.yaml rat01.yaml; cp tpl.ndm.default.pipeline rat01.ndm.default.pipeline
mkdir rat01 && head -c 8000 /dev/urandom > rat01/rat01.dat
: > "$LOG"
out=$(PATH="$TMP/bin:$SCRIPTS:$PATH" bash "$SCRIPTS/ndm_start" rat01 2>&1 </dev/null); rc=$?
[ $rc = 12 ] && [ -f rat01/rat01.ndm.default.state ] && grep -q "n9@r1 ndm_klustakwik rat01-e" "$LOG"
check $? "ndm_start rat01 (no directory named, no suffix): the directory rat01/ is run, up to its gate (exit 12)" "rc=$rc
$out"
# the command the paused run prints, run from there as it stands
cmd=$(echo "$out" | grep -o "ndm_gate --release 'n11@r1' [^ ,;)]*" | tail -1)
[ "$cmd" = "ndm_gate --release 'n11@r1' rat01" ]
check $? "the paused gate names the session as ndm_start was given it (rat01, not the base rat01-e)" "$cmd"
gout=$(PATH="$SCRIPTS:$PATH" bash -c "$cmd" 2>&1); grc=$?
[ $grc = 0 ] && grep -q "released" rat01/rat01.ndm.default.gates && [ ! -e rat01.ndm.default.gates ]
check $? "ndm_gate --release n11@r1 rat01 beside rat01.yaml: the gates in rat01/ are used, none written beside it" "$gout"
lout=$(PATH="$SCRIPTS:$PATH" bash "$SCRIPTS/ndm_gate" --list rat01 2>&1)
echo "$lout" | grep -q "n11@r1.*released"
check $? "ndm_gate --list rat01 from there shows the gate released" "$lout"
# NEGATIVE CONTROL: no directory of that name and no suffix: refused, the directory named
cp tpl.yaml nodir.yaml; cp tpl.ndm.default.pipeline nodir.ndm.default.pipeline
out=$(PATH="$TMP/bin:$SCRIPTS:$PATH" bash "$SCRIPTS/ndm_start" nodir 2>&1 </dev/null); rc=$?
[ $rc = 1 ] && echo "$out" | grep -q "no session directory 'nodir'" && [ ! -d nodir ]
check $? "NEGATIVE CONTROL: no directory named like the parameter file: exit 1, named, nothing made" "rc=$rc
$out"
rm -rf rat01 rat01.yaml rat01.ndm.default.pipeline nodir.yaml nodir.ndm.default.pipeline

# NEGATIVE CONTROL: no pipeline file: nothing is run -- the session file's
# programs: list (ndm_start first, ndm_detectspikes with 9.9) is not a pipeline
rm -rf s && mkdir s && : > s/s.dat && rm tpl.ndm.default.pipeline
: > "$LOG"
out=$(start); rc=$?
[ $rc = 11 ] && echo "$out" | grep -q "no pipeline to run" && [ ! -s "$LOG" ]
check $? "NEGATIVE CONTROL: no pipeline file: ndm_start stops (exit 11); the programs: list is not run" "rc=$rc
$out
$(cat "$LOG")"

[ $fails = 0 ] && echo PASSED || { echo "FAILED ($fails)"; exit 1; }
