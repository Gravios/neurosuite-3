#!/usr/bin/env bash
# The shipped two-round template run as its workflow page says, and `ndm status`
# at every stage.
#
# Layout: rat01.yaml and rat01.ndm.default.pipeline (a copy of
# templates/pipelines/two-round-cleaning.pipeline) beside the directory rat01/.
# The steps are stand-ins that log their call; ndm_extractemg and ndm_stripdat
# make the signal bases as the real ones do; ndm_gate, ndm_lineage, ndm_start
# and ndm_pipeline.py are the real ones.
#
#   * `ndm_start rat01` (no directory named, no suffix in the parameter file)
#     runs the directory rat01/;
#   * before the first run `ndm status` says "not started";
#   * the run breaks at the gate of round 1 (exit 12): status says paused at
#     n11@r1, round 1 of 2, on rat01-e, with the release command; 9 of 24 done;
#   * `ndm_gate --release n11@r1 rat01` from the same directory finds the run's
#     gates in rat01/; status: the gate is released, next is the strip;
#   * the second run breaks at the gate of round 2 (20 of 24), the third ends
#     (exit 0): "finished", 24 of 24; a fourth run runs nothing;
#   * from inside rat01/ the same status is shown; --short gives the stage and
#     the progress only; --json gives the stage and every step;
#   * a failed step: exit 1, status "stopped: ... failed", the steps after it
#     blocked, an independent branch done;
#   * a step recorded as running by a process that is gone: "interrupted";
#     by one that lives: "running";
#   * the recording replaced after the run: the step made on it and every step
#     after it are stale (ndm status and ndm_start); put back, they are done;
#   * a parameter changed in the pipeline file: that step "changed", the steps
#     after it "stale";
#   * the run lock: a second ndm_start on the session is refused (also with
#     NDM_RERUN=1 and with another pipeline name); TERM stops the step with the
#     run and releases the lock; a lock of a run that is gone is taken over,
#     also when its pid is in use again; not while the step it left runs on,
#     and never one of another host (ndm_start --unlock removes that);
#   * the pipeline file in rat01/ only (ndmanager opened there) is run; one in
#     both places and different: the one beside the parameter file, said;
#     rat01.yaml and its copy in rat01/: only the copy changed (a step wrote into
#     it): kept; only rat01.yaml changed: copied in; both: the copy kept, said;
#   * ndm_start typed inside rat01/ runs from the directory above;
#   * a gate waiting for a file: status names the file that opens it;
#   * ndmanager --pipeline-status (the Pipeline tab's run display, when the
#     binary is there): the same stage line, a mark per node and round;
#     NEGATIVE CONTROL: no ndm_pipeline.py on PATH: no display, exit 3;
#   * `ndm status` writes nothing (the run files are the same bytes after it);
#   * NEGATIVE CONTROL: with another pipeline name there is no pipeline file:
#     exit 1, named; a state file with the gate's line removed is not "paused".
set -u
SCRIPTS="$(cd "$(dirname "$0")/../scripts" && pwd)"
TEMPLATE="$(cd "$(dirname "$0")/../../.." && pwd)/templates/pipelines/two-round-cleaning.pipeline"
python3 -c "import yaml" 2>/dev/null || { echo "SKIPPED: python3 with pyyaml is needed"; exit 0; }
TMP=$(mktemp -d) || exit 1
trap 'cd /; rm -rf "$TMP"' EXIT
fails=0
check() { if [ "$1" = 0 ]; then echo "  ok:   $2"; else echo "  FAIL: $2"; printf '%s\n' "${3:-}" | tail -14 | sed 's/^/        /'; fails=$((fails+1)); fi; }

mkdir -p "$TMP/bin"
export LOG="$TMP/log"
stub() {   # name [extra body]
	cat > "$TMP/bin/$1" <<SH
#!/usr/bin/env bash
source ndm_functions
program=\$(basename \$0)
session=\$1
echo "\${NDM_NODE:-none} \$program \$(basename \$session)" >> "\$LOG"
${2:-}
exit 0
SH
	chmod +x "$TMP/bin/$1"
}
for s in ndm_hipass ndm_detectspikes ndm_extractspikes ndm_fiber-kit ndm_lfp; do stub $s; done
stub ndm_pca '[ "${FAIL_PCA:-}" = "$NDM_NODE" ] && exit 1'
stub ndm_klustakwik '[ -n "${HOLD_KK:-}" ] && { touch "$HOLD_KK.started"; while [ ! -e "$HOLD_KK" ]; do sleep 0.1; done; }'
stub ndm_extractemg 'c=$(ndm_lineage current "$session") || exit 1; [[ "$c" == "$session-e"* ]] && exit 0; cp "$session.dat" "$session-e.dat"; ndm_lineage record "$session-e" --parent "$session" --step ndm_extractemg --code e; ndm_lineage ensure-yaml "$session-e" >/dev/null'
stub ndm_stripdat 'r=$(read_script_parameter $session round); o=$(ndm_lineage strip-target "$session" $r) || exit 1; mv "$session.dat" "$o.dat"; ndm_lineage record "$o" --parent "$session" --step ndm_stripdat --code "s${o##*s}" --in-place; ndm_lineage ensure-yaml "$o" >/dev/null'

export PATH="$TMP/bin:$SCRIPTS:$PATH"
ndm() { bash "$SCRIPTS/ndm" "$@"; }
start() { bash "$SCRIPTS/ndm_start" "$@" 2>&1 </dev/null; }
gate() { bash "$SCRIPTS/ndm_gate" "$@" 2>&1; }

setup() {   # a fresh parent directory with rat01.yaml, the pipeline file and rat01/rat01.dat
	W=$(mktemp -d "$TMP/w.XXXX") || exit 1; cd "$W" || exit 1
	cat > rat01.yaml <<'EOF'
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
	cp "$TEMPLATE" rat01.ndm.default.pipeline
	mkdir rat01 && head -c 8000 /dev/urandom > rat01/rat01.dat
	: > "$LOG"
}

# ── the run, stage by stage ───────────────────────────────────────────────────
setup
out=$(ndm status rat01); rc=$?
[ $rc = 0 ] && echo "$out" | grep -q "^Stage:    not started; the first step is n2 (extractemg) on rat01$" \
	&& echo "$out" | grep -q "^Progress: 0 of 24 steps done$" && echo "$out" | grep -q "^Go on:    ndm_start rat01$"
check $? "before the first run: not started, 0 of 24, the command to start" "$out"

out=$(start rat01); rc=$?
[ $rc = 12 ] && [ "$(wc -l < "$LOG")" = 9 ] && [ -f rat01/rat01.ndm.default.state ]
check $? "ndm_start rat01 runs the directory rat01/ and breaks at the gate of round 1 (exit 12, 9 steps run)" "rc=$rc
$out"

out=$(ndm status rat01); rc=$?
[ $rc = 0 ] && echo "$out" | grep -q "^Stage:    paused at gate n11@r1 (gate, round 1 of 2) on rat01-e, since 20" \
	&& echo "$out" | grep -q "^          curate round 1 in Klusters" \
	&& echo "$out" | grep -q "^Go on:    ndm_gate --release 'n11@r1' rat01, then ndm_start rat01$" \
	&& echo "$out" | grep -q "^Progress: 9 of 24 steps done$" \
	&& echo "$out" | grep -Eq "^    \| n11@r1 +gate +rat01-e +waiting" \
	&& echo "$out" | grep -Eq "^    \+ n9@r1 +klustakwik \[stderiv\] +rat01-e +done" \
	&& echo "$out" | grep -Eq "^    \. n12@r1 +stripdat \[stderiv\] +rat01-e +pending" \
	&& echo "$out" | grep -Eq "^    \. n14@r2 +fiber-kit \[rounds FK_ROUNDS_DO=assign" \
	&& echo "$out" | grep -Eq "^    \. n13 +lfp +rat01-es1s2 +pending" \
	&& [ "$(echo "$out" | grep -c "^  L1 round [12] of 2$")" = 2 ]
check $? "status: paused at n11@r1, round 1 of 2, on rat01-e; the note, the release command, every step" "$out"

before=$(cat rat01/rat01.ndm.default.state rat01/rat01.ndm.default.gates | cksum)
ndm status rat01 >/dev/null; ndm status --json rat01 >/dev/null; (cd rat01 && ndm status >/dev/null)
[ "$before" = "$(cat rat01/rat01.ndm.default.state rat01/rat01.ndm.default.gates | cksum)" ] && [ "$(ls rat01 | wc -l)" = 8 ]
check $? "status writes nothing: the state and the gates are the same bytes, no new file" "$(ls rat01)"

short=$(ndm status --short rat01)
[ "$(echo "$short" | wc -l)" = 5 ] && echo "$short" | grep -q "^Stage:    paused at gate n11@r1"
check $? "--short: the stage, how to go on and the progress only" "$short"

inside=$(cd rat01 && ndm status --short)
echo "$inside" | grep -q "^Stage:    paused at gate n11@r1" && echo "$inside" | grep -q "ndm_start rat01   (in ../)$"
check $? "from inside rat01/: the same stage; the commands are marked as run in ../" "$inside"

js=$(ndm status --json rat01 | python3 -c '
import json, sys
d = json.load(sys.stdin)[0]
st = {s["key"]: s for s in d["steps"]}
print(d["session"], d["stage"]["state"], d["stage"]["step"]["key"], d["stage"]["done"], d["stage"]["steps"], len(d["steps"]),
      st["n11@r1"]["status"], st["n3@r2"]["base_name"], st["n13"]["status"])')
[ "$js" = "rat01 paused n11@r1 9 24 24 waiting rat01-es1 pending" ]
check $? "--json: the stage and the 24 steps" "$js"

# NEGATIVE CONTROL: without the gate's state line the run is not reported as paused
grep -v "^n11@r1" rat01/rat01.ndm.default.state > state.cut
cp rat01/rat01.ndm.default.state state.keep; cp state.cut rat01/rat01.ndm.default.state
out=$(ndm status --short rat01)
echo "$out" | grep -q "^Stage:    stopped before n11@r1" && ! echo "$out" | grep -q paused
check $? "NEGATIVE CONTROL: the gate's line removed from the state: stopped before the gate, not paused" "$out"
cp state.keep rat01/rat01.ndm.default.state

out=$(gate --release 'n11@r1' rat01); rc=$?
[ $rc = 0 ] && grep -q "released" rat01/rat01.ndm.default.gates && [ ! -e rat01.ndm.default.gates ]
check $? "ndm_gate --release n11@r1 rat01, beside rat01.yaml: the run's gates in rat01/ are used" "$out"
out=$(ndm status --short rat01)
echo "$out" | grep -q "^Stage:    gate n11@r1 is released; next is n12@r1 (stripdat, round 1 of 2) on rat01-e$"
check $? "status: the gate is released, next is the strip of round 1" "$out"

: > "$LOG"
out=$(start rat01); rc=$?
st=$(ndm status rat01)
[ $rc = 12 ] && [ "$(wc -l < "$LOG")" = 10 ] && [ -f rat01/rat01-es1.dat ] \
	&& echo "$st" | grep -q "^Stage:    paused at gate n11@r2 (gate, round 2 of 2) on rat01-es1, since" \
	&& echo "$st" | grep -q "^Progress: 20 of 24 steps done$" && echo "$st" | grep -Eq "^    \+ n11@r1 +gate +rat01-e +done"
check $? "second run: round 1 stripped, round 2 up to its gate (exit 12); status paused at n11@r2, 20 of 24" "rc=$rc
$st"

gate --release 'n11@r2' rat01 >/dev/null
: > "$LOG"
out=$(start rat01); rc=$?
st=$(ndm status rat01)
[ $rc = 0 ] && [ "$(cat "$LOG")" = "n15@r2 ndm_fiber-kit rat01-es1
n12@r2 ndm_stripdat rat01-es1
n13 ndm_lfp rat01-es1s2" ] && [ -f rat01/rat01-es1s2.dat ] \
	&& echo "$st" | grep -q "^Stage:    finished$" && echo "$st" | grep -q "^Progress: 24 of 24 steps done$" \
	&& ! echo "$st" | grep -Eq "pending|waiting"
check $? "third run: merge, strip round 2, LFP on rat01-es1s2 (exit 0); status finished, 24 of 24" "rc=$rc
$(cat "$LOG")
$st"

: > "$LOG"
out=$(start rat01); rc=$?
[ $rc = 0 ] && [ ! -s "$LOG" ]
check $? "a fourth run runs nothing" "$(cat "$LOG")"

# ── the recording replaced after the run: everything made from it is stale ────
cp -p rat01/rat01.dat keep.dat
st=$(ndm status --short rat01)
echo "$st" | grep -q "^Stage:    finished$"
check $? "NEGATIVE CONTROL: the recording as it was: finished, nothing stale" "$st"
head -c 9000 /dev/urandom > rat01/rat01.dat
st=$(ndm status rat01)
echo "$st" | grep -Eq "^    ~ n2 +extractemg +rat01 +stale .*done on rat01.dat as it was before it was replaced or changed" \
	&& echo "$st" | grep -Eq "^    ~ n3@r1 +hipass +rat01-e +stale" && echo "$st" | grep -Eq "^    ~ n13 +lfp +rat01-es1s2 +stale" \
	&& echo "$st" | grep -q "^Progress: 0 of 24 steps done (24 stale)$" && echo "$st" | grep -q "^Stage:    finished, but n2 (extractemg) on rat01 and others are stale"
check $? "rat01.dat replaced: the step made on it is stale, named with the file, and every step after it" "$st"
: > "$LOG"
out=$(start rat01); rc=$?
echo "$out" | grep -q "n2 (ndm_extractemg): done in an earlier run, on rat01.dat as it was before it was replaced or changed: stale" \
	&& echo "$out" | grep -q "n3@r1 (ndm_hipass): done in an earlier run, from what n2 gave, which is stale itself: stale" \
	&& echo "$out" | grep -q "n11@r1 (ndm_gate): what it let pass has changed" && [ $rc = 12 ] && [ ! -s "$LOG" ]
check $? "ndm_start says the same, runs none of them again (NDM_RERUN=1 is what does), and the gate after them closes" "rc=$rc
$out"
cp -p keep.dat rat01/rat01.dat
st=$(ndm status rat01)
echo "$st" | grep -Eq "^    \+ n2 +extractemg +rat01 +done" && echo "$st" | grep -Eq "^    \+ n3@r1 +hipass +rat01-e +done"
check $? "NEGATIVE CONTROL: the recording put back (same size and time): the step made on it is done again" "$st"
for g in 'n11@r1' 'n11@r2'; do start rat01 >/dev/null; gate --release "$g" rat01 >/dev/null; done; start rat01 >/dev/null

# ── a parameter changed: that step runs again, the steps after it are stale ───
python3 - <<'PY'
p = "rat01.ndm.default.pipeline"; t = open(p).read()
assert "n4.thresholdFactor: ['4.5', '3.5']" in t
open(p, "w").write(t.replace("n4.thresholdFactor: ['4.5', '3.5']", "n4.thresholdFactor: ['4.5', '3.0']"))
PY
st=$(ndm status rat01)
echo "$st" | grep -Eq "^    ~ n4@r2 +detectspikes \[standard\] +rat01-es1 +changed" \
	&& echo "$st" | grep -Eq "^    ~ n5@r2#1 +extractspikes \[standard\] +rat01-es1 +stale" \
	&& echo "$st" | grep -Eq "^    \+ n4@r1 +detectspikes \[standard\] +rat01-e +done" \
	&& echo "$st" | grep -q "^Stage:    stopped before n4@r2 (detectspikes, round 2 of 2) on rat01-es1: its parameters changed$" \
	&& echo "$st" | grep -q "^Progress: 12 of 24 steps done (11 stale, 1 changed)$"
check $? "round 2's threshold changed in the file: n4@r2 changed, the steps after it stale, round 1 still done" "$st"

# ── a failed step ─────────────────────────────────────────────────────────────
setup
out=$(FAIL_PCA=n7@r1 start rat01); rc=$?
st=$(ndm status rat01)
[ $rc = 1 ] && echo "$st" | grep -q "^Stage:    stopped: n7@r1 (pca, round 1 of 2) on rat01-e failed, 20" \
	&& echo "$st" | grep -Eq "^    x n7@r1 +pca \[stderiv\] +rat01-e +failed" \
	&& echo "$st" | grep -Eq "^    x n9@r1 +klustakwik \[stderiv\] +rat01-e +blocked +n7@r1 did not complete" \
	&& echo "$st" | grep -Eq "^    \+ n6@r1 +pca \[standard\] +rat01-e +done" \
	&& echo "$st" | grep -Eq "^    \+ n8@r1 +pca \[stderivex\] +rat01-e +done" \
	&& echo "$st" | grep -Eq "^    x n13 +lfp +rat01-es1s2 +blocked" \
	&& echo "$st" | grep -q "1 failed, 1[0-9] blocked"
check $? "a step fails (exit 1): status names it, the steps after it are blocked, the other PCA branches are done" "rc=$rc
$st"
out=$(start rat01); rc=$?
st=$(ndm status --short rat01)
[ $rc = 12 ] && echo "$st" | grep -q "^Stage:    paused at gate n11@r1"
check $? "run again without the failure: the failed step runs, the run breaks at the gate" "rc=$rc
$st"

# ── running, and interrupted ──────────────────────────────────────────────────
setup
export HOLD_KK="$W/go"
( bash "$SCRIPTS/ndm_start" rat01 >/dev/null 2>&1 </dev/null ) &
runner=$!
for _ in $(seq 100); do [ -e "$HOLD_KK.started" ] && break; sleep 0.1; done
st=$(ndm status rat01)
echo "$st" | grep -q "^Stage:    running n9@r1 (klustakwik, round 1 of 2) on rat01-e, since 20" \
	&& echo "$st" | grep -Eq "^    > n9@r1 +klustakwik \[stderiv\] +rat01-e +running" \
	&& echo "$st" | grep -q "^Progress: 8 of 24 steps done$"
check $? "while a step runs: status says running n9@r1, 8 of 24" "$st"
touch "$HOLD_KK"; wait $runner; unset HOLD_KK
st=$(ndm status --short rat01)
echo "$st" | grep -q "^Stage:    paused at gate n11@r1"
check $? "the step ended: paused at the gate" "$st"
# a run killed in a step leaves its "running" line; its process is gone
dead=$(bash -c 'echo $$')
printf 'n12@r1\trunning\t%s\tx\tx\t%s@%s\n' "$(date -Is)" "$dead" "$(hostname)" >> rat01/rat01.ndm.default.state
gate --release 'n11@r1' rat01 >/dev/null
awk -F'\t' -v OFS='\t' '$1 == "n11@r1" && $2 == "paused" { $2 = "done" } { print }' rat01/rat01.ndm.default.state > state.new \
	&& mv state.new rat01/rat01.ndm.default.state
st=$(ndm status rat01)
echo "$st" | grep -q "^Stage:    stopped before n12@r1 (stripdat, round 1 of 2) on rat01-e: it was interrupted$" \
	&& echo "$st" | grep -Eq "^    ~ n12@r1 +stripdat \[stderiv\] +rat01-e +interrupted"
check $? "a step recorded as running by a process that is gone: interrupted, it runs again" "$st"

# ── the run lock: one run of a session at a time ──────────────────────────────
setup
LOCK=rat01/rat01.ndm.lock
export HOLD_KK="$W/go"
( bash "$SCRIPTS/ndm_start" rat01 >/dev/null 2>&1 </dev/null ) &
runner=$!
for _ in $(seq 100); do [ -e "$HOLD_KK.started" ] && break; sleep 0.1; done
lines=$(wc -l < "$LOG")
IFS=$'\t' read -r opid ohost _rest < $LOCK/owner
IFS=$'\t' read -r spgid skey < $LOCK/step
[ -d $LOCK ] && kill -0 "$opid" && [ "$ohost" = "$(hostname)" ] && [ "$skey" = "n9@r1" ] && kill -0 -- "-$spgid"
check $? "while a step runs: the lock names the run (pid, host) and the step's process group" "$(cat $LOCK/owner $LOCK/step 2>&1)"
out=$(HOLD_KK= start rat01); rc=$?
[ $rc = 1 ] && echo "$out" | grep -q "another ndm_start (process $opid) is running on rat01; not started" \
	&& [ "$(wc -l < "$LOG")" = "$lines" ]
check $? "a second ndm_start: refused (exit 1), the first one's process named, nothing run" "rc=$rc
$out"
out=$(NDM_RERUN=1 HOLD_KK= start rat01); rc=$?
[ $rc = 1 ] && [ ! -e rat01/rat01.ndm.default.state.prev ]
check $? "also with NDM_RERUN=1: refused before the state is moved away" "rc=$rc
$out"
cp rat01.ndm.default.pipeline rat01.ndm.other.pipeline
out=$(NDM_PIPELINE=other HOLD_KK= start rat01); rc=$?
[ $rc = 1 ] && echo "$out" | grep -q "another ndm_start" && [ ! -e rat01/rat01.ndm.other.state ]
check $? "another pipeline of the same session (NDM_PIPELINE=other): refused too, the lock is the session's" "rc=$rc
$out"
out=$(HOLD_KK= start --unlock rat01); rc=$?
[ $rc = 1 ] && echo "$out" | grep -q "its ndm_start (process $opid) is running; stop that first" && [ -d $LOCK ]
check $? "ndm_start --unlock while the run lives: refused, the lock stays" "rc=$rc
$out"
# TERM: the step is stopped with the run, the lock released, the step shown as interrupted
kill -TERM "$opid"; wait $runner 2>/dev/null
# (a process that is over but not yet collected by init does not count as running)
running_in() { ps -A -o pgid= -o stat= | awk -v g="$1" '$1 == g && $2 !~ /^Z/ { f = 1 } END { exit !f }'; }
! running_in "$spgid" && [ ! -e $LOCK ]
check $? "TERM to ndm_start: its step's process group is stopped with it, the lock released" "$(ls rat01; ps -o pid,pgid,args -g "$spgid" 2>&1 | tail -3)"
unset HOLD_KK; rm -f "$W/go.started"
st=$(ndm status --short rat01)
echo "$st" | grep -q "^Stage:    stopped before n9@r1 (klustakwik, round 1 of 2) on rat01-e: it was interrupted$" && ! echo "$st" | grep -q "^Lock:"
check $? "status after that: stopped before n9@r1, interrupted; no lock left" "$st"

# several starts in the same instant: one runs, the others are refused (with and without a
# stale lock to take over first).  A lock being made is never taken for a stale one.
raced=""
for try in 1 2 3 4 5 6
do
	setup
	[ $((try % 2)) = 0 ] && { mkdir $LOCK; printf '999999\t%s\tx\tx\tdefault\n' "$(hostname)" > $LOCK/owner; }
	for k in 1 2 3; do ( bash "$SCRIPTS/ndm_start" rat01 > "o$k" 2>&1 </dev/null; echo $? > "r$k" ) & done
	wait
	ran=$(grep -c "^n3@r1 ndm_hipass" "$LOG"); got=$(cat r1 r2 r3 | sort | tr '\n' ' ')
	[ "$ran" = 1 ] && [ "$got" = "1 1 12 " ] && [ ! -e $LOCK ] && [ ! -e $LOCK.takeover ] || raced="$raced try $try: ran $ran, exit $got;"
done
[ -z "$raced" ]
check $? "three starts at once, six times (three with a stale lock): each time one runs and two are refused" "$raced"

# a lock left by a run that is gone (killed outright): taken over
dead=$(bash -c 'echo $$')
mkdir $LOCK && printf '%s\t%s\t%s\t%s\tdefault\n' "$dead" "$(hostname)" "Thu Dec 10 10:00:00 2026" "$(date -Is)" > $LOCK/owner
st=$(ndm status --short rat01)
echo "$st" | grep -q "^Lock:     left by an ndm_start that is gone; the next run removes it$"
check $? "a lock whose ndm_start is gone: status says the next run removes it" "$st"
out=$(start rat01); rc=$?
[ $rc = 12 ] && echo "$out" | grep -q "the lock of an ndm_start that is gone is removed" && [ ! -e $LOCK ]
check $? "the next run removes it, runs to the gate and leaves no lock" "rc=$rc
$out"
# the pid is in use again, by a process started at another time: still stale
mkdir $LOCK && printf '%s\t%s\t%s\t%s\tdefault\n' "$$" "$(hostname)" "Mon Jan  1 00:00:00 2001" "$(date -Is)" > $LOCK/owner
out=$(start rat01); rc=$?
[ $rc = 12 ] && [ ! -e $LOCK ]
check $? "the lock's pid belongs to a process started at another time (a recycled pid): stale, taken over" "rc=$rc
$out"
# its ndm_start is gone but the step it started runs on: not taken over
set -m; sleep 300 & orphan=$!; set +m
mkdir $LOCK && printf '%s\t%s\t%s\t%s\tdefault\n' "$dead" "$(hostname)" "Thu Dec 10 10:00:00 2026" "$(date -Is)" > $LOCK/owner
printf '%s\tn12@r1\n' "$orphan" > $LOCK/step
out=$(start rat01); rc=$?
st=$(ndm status --short rat01)
[ $rc = 1 ] && echo "$out" | grep -q "left step n12@r1 running (process group $orphan); not started" \
	&& echo "$st" | grep -q "^Lock:     an ndm_start that is gone left step n12@r1 running (process group $orphan)" && [ -d $LOCK ]
check $? "an ndm_start that is gone left its step running: the next run is refused, the group named; status says so" "rc=$rc
$out
$st"
out=$(start --unlock rat01); rc=$?
[ $rc = 1 ] && [ -d $LOCK ]
check $? "--unlock is refused too while that step runs" "rc=$rc
$out"
kill -TERM -- "-$orphan" 2>/dev/null; wait $orphan 2>/dev/null
out=$(start rat01); rc=$?
[ $rc = 12 ] && [ ! -e $LOCK ]
check $? "the step stopped: the next run takes the lock over" "rc=$rc
$out"
# a lock of another host is never taken over; --unlock removes it on the user's word
mkdir $LOCK && printf '%s\t%s\t%s\t%s\tdefault\n' "4242" "otherhost" "Thu Dec 10 10:00:00 2026" "$(date -Is)" > $LOCK/owner
out=$(start rat01); rc=$?
st=$(ndm status --short rat01)
[ $rc = 1 ] && echo "$out" | grep -q "rat01 is locked by an ndm_start on otherhost (process 4242); not started" \
	&& echo "$st" | grep -q "^Lock:     held by an ndm_start on otherhost (process 4242)" && [ -d $LOCK ]
check $? "a lock of another host: refused, never taken over; status names the host" "rc=$rc
$out
$st"
out=$(start --unlock rat01); rc=$?
[ $rc = 0 ] && [ ! -e $LOCK ] && echo "$out" | grep -q "removed on your word"
check $? "ndm_start --unlock rat01 removes it, and says whose it was" "rc=$rc
$out"
# NEGATIVE CONTROL: no lock: --unlock says so, a run goes ahead
out=$(start --unlock rat01); rc=$?
[ $rc = 0 ] && echo "$out" | grep -q "rat01: not locked"
check $? "NEGATIVE CONTROL: --unlock without a lock: 'not locked', exit 0" "rc=$rc
$out"

# ── the pipeline file in the session directory (where ndmanager saves it there) ─
setup
mv rat01.ndm.default.pipeline rat01/
out=$(start rat01); rc=$?
st=$(ndm status --short rat01 2>&1)
[ $rc = 12 ] && echo "$out" | grep -q "pipeline file 'rat01/rat01.ndm.default.pipeline'" \
	&& echo "$st" | grep -q "^Stage:    paused at gate n11@r1" && ! echo "$out" | grep -q "^mv:"
check $? "the pipeline file only in rat01/: ndm_start runs it (it ran the in-YAML steps before), status agrees" "rc=$rc
$out
$st"
sed 's/3\.5/3.0/' rat01/rat01.ndm.default.pipeline > rat01.ndm.default.pipeline
out=$(start rat01); rc=$?
st=$(ndm status --short rat01 2>&1)
echo "$out" | grep -q "two pipeline files differ: 'rat01.ndm.default.pipeline' (used) and 'rat01/rat01.ndm.default.pipeline' (not used)" \
	&& echo "$st" | grep -q "two pipeline files differ: rat01.ndm.default.pipeline (used, as by ndm_start)"
check $? "one beside the parameter file too, and different: that one is used, both commands say so" "$out
$st"
# the session's own copy of the parameter file (rat01/rat01.yaml) and the one beside the
# directory (rat01.yaml): which one changed since the last copy decides
echo "# written by a step" >> rat01/rat01.yaml
out=$(start rat01); rc=$?
grep -q "written by a step" rat01/rat01.yaml && ! echo "$out" | grep -Eq "both changed|copied to"
check $? "only the session's copy changed (a step wrote into it): kept and used, nothing said" "$out"
echo "# edited beside it" >> rat01.yaml
out=$(start rat01); rc=$?
echo "$out" | grep -q "'rat01.yaml' and 'rat01/rat01.yaml' were both changed since the last run" \
	&& echo "$out" | grep -q "is kept and used" && grep -q "written by a step" rat01/rat01.yaml && ! grep -q "edited beside it" rat01/rat01.yaml
check $? "both changed: the session's copy is kept and used, said, with the command to replace it" "$out"
cp rat01.yaml rat01/rat01.yaml
out=$(start rat01); rc=$?
! echo "$out" | grep -Eq "both changed|copied to"
check $? "NEGATIVE CONTROL: the copies agree again: nothing said" "$out"
echo "# a second edit beside it" >> rat01.yaml
out=$(start rat01); rc=$?
echo "$out" | grep -q "'rat01.yaml' changed since the last run: copied to 'rat01/'" && grep -q "a second edit beside it" rat01/rat01.yaml
check $? "only the file beside the directory changed: copied in, so the edit reaches the run without a terminal" "$out"

# a session from before the checksum (no .sum): the differing copy is kept, said once
/bin/rm rat01/rat01.ndm.template.sum; echo "# differs" >> rat01/rat01.yaml
out=$(start rat01); out2=$(start rat01)
echo "$out" | grep -q "'rat01/rat01.yaml' differs from 'rat01.yaml': it is kept and used" && ! echo "$out2" | grep -Eq "differs|both changed" \
	&& grep -q "# differs" rat01/rat01.yaml
check $? "no checksum yet (a session from before): the differing copy is kept and said once, then tracked" "$out
$out2"

# typed inside the session's directory
out=$(cd rat01 && bash "$SCRIPTS/ndm_start" 2>&1 </dev/null); rc=$?
[ $rc = 12 ] && echo "$out" | grep -q "run from .* (where rat01.yaml is)" && echo "$out" | grep -q "pipeline file" \
	&& [ ! -d rat01/rat01 ]
check $? "ndm_start typed inside rat01/: run from the directory above, as ndm_start rat01 there" "rc=$rc
$out"

# ── a gate that waits for a file: status says what opens it ───────────────────
setup
python3 - <<'PY'
p = "rat01.ndm.default.pipeline"; t = open(p).read()
assert "waitFor: manual" in t
open(p, "w").write(t.replace("waitFor: manual", "waitFor: 'newer:${base}.clu.*'"))
PY
start rat01 >/dev/null
st=$(ndm status --short rat01)
echo "$st" | grep -q "^Go on:    save a file matching rat01-e.clu.\* (the gate then opens by itself), or$" \
	&& echo "$st" | grep -q "^          ndm_gate --release 'n11@r1' rat01; then ndm_start rat01$"
check $? "a gate waiting for newer:\${base}.clu.*: status names the file that opens it, and the release" "$st"

# ── the Pipeline tab's run display says the same (ndmanager --pipeline-status) ─
ND=${NDMANAGER_BIN:-$(command -v ndmanager 2>/dev/null)}
if [ -n "$ND" ] && [ -x "$ND" ]
then
	export QT_QPA_PLATFORM=${QT_QPA_PLATFORM:-offscreen}
	setup
	out=$("$ND" --pipeline-status rat01.ndm.default.pipeline 2>/dev/null); rc=$?
	[ $rc = 0 ] && echo "$out" | grep -q "^Stage: not started; the first step is n2 (extractemg) on rat01  ·  0 of 24 steps done$" \
		&& [ "$(echo "$out" | grep -c ":pending$")" = 22 ] && ! echo "$out" | grep -q ":done$"
	check $? "Pipeline tab, before the run: not started, every mark pending" "rc=$rc
$out"
	start rat01 >/dev/null
	out=$("$ND" --pipeline-status rat01.ndm.default.pipeline "$W/run.png" 2>/dev/null); rc=$?
	[ $rc = 0 ] && echo "$out" | grep -q "^Stage: paused at gate n11@r1 (gate, round 1 of 2) on rat01-e, since .* — curate round 1 in Klusters.*  ·  9 of 24 steps done$" \
		&& echo "$out" | grep -qx "n11 r1:waiting" && echo "$out" | grep -qx "n11 r2:pending" \
		&& echo "$out" | grep -qx "n9 r1:done" && echo "$out" | grep -qx "n5 r1:done" \
		&& echo "$out" | grep -qx "n10 r2:pending" && echo "$out" | grep -qx "n13 r0:pending" \
		&& [ "$(echo "$out" | grep -c ":done$")" = 8 ] && [ -s "$W/run.png" ]
	check $? "Pipeline tab at the gate of round 1: the stage line of ndm status, a mark per node and round, the drawing" "rc=$rc
$out"
	# a node whose two rows differ shows the one that needs attention
	FAIL_PCA=n7@r2 start rat01 >/dev/null; gate --release 'n11@r1' rat01 >/dev/null; FAIL_PCA=n7@r2 start rat01 >/dev/null
	out=$("$ND" --pipeline-status rat01.ndm.default.pipeline 2>/dev/null)
	echo "$out" | grep -q "^Stage: stopped: n7@r2 (pca, round 2 of 2) on rat01-es1 failed" \
		&& echo "$out" | grep -qx "n7 r2:failed" && echo "$out" | grep -qx "n7 r1:done" \
		&& echo "$out" | grep -qx "n10 r2:blocked" && echo "$out" | grep -qx "n6 r2:done"
	check $? "a failed step in round 2: the node's round-2 mark is failed, round 1 stays done, the next node blocked" "$out"
	# NEGATIVE CONTROL: without ndm_pipeline.py on PATH there is no run display (exit 3), not a wrong one
	out=$(PATH="/usr/bin:/bin" "$ND" --pipeline-status rat01.ndm.default.pipeline 2>/dev/null); rc=$?
	[ $rc = 3 ] && [ -z "$out" ]
	check $? "NEGATIVE CONTROL: ndm_pipeline.py not on PATH: no stage line, exit 3" "rc=$rc $out"
else
	echo "  skip: the Pipeline tab's run display (no ndmanager binary: NDMANAGER_BIN)"
fi

# ── NEGATIVE CONTROL: no pipeline file of that name ───────────────────────────
out=$(ndm status --pipeline other rat01 2>&1); rc=$?
[ $rc = 1 ] && echo "$out" | grep -q "no pipeline file rat01.ndm.other.pipeline"
check $? "NEGATIVE CONTROL: --pipeline other: no such pipeline file, exit 1, named" "rc=$rc $out"
out=$(ndm status --nope rat01 2>&1); rc=$?
[ $rc = 2 ] && echo "$out" | grep -q "unknown option --nope"
check $? "an unknown option: exit 2 and the usage" "rc=$rc $out"

echo "test_ndm_status: $([ $fails = 0 ] && echo PASS || echo "FAIL ($fails)")"
[ $fails = 0 ]
