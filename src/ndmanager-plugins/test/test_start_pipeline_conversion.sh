#!/usr/bin/env bash
# Conversion steps as steps of a pipeline file's plan.
#
# The per-session plugins (ndm_ncs2dat ... ndm_resample) run once per raw piece
# of a session.  In a pipeline file they used to run before the plan, by plugin
# type and with the programs: values; now each node is a step: its own
# parameters, a state line per piece, failures that block what depends on it.
#
# Layout (a batch): Maze.yaml beside the data directory
# Maze-20260101-nlx/ with the raw files of two pieces, and the pipeline file
# Maze.ndm.default.pipeline: ndm_start -> ndm_ncs2dat (n2) -> ndm_mergedat
# (n3) -> ndm_hipass (n4), and a second ndm_ncs2dat node (n5) with other
# parameters.  ndm_start has no parameters: the raw pieces are found by the
# suffixes of the conversion nodes (n2: suffixes nlx).  ndm_ncs2dat, ndm_hipass are stand-ins that log what they were
# given; ndm_mergedat is the stand-in below, which uses the real
# outputs_exist of ndm_functions; ndm_start, ndm_pipeline.py are the real ones.
#
#   * each conversion node runs once per piece, with its node's parameters
#     (n2 reverse=false, n5 reverse=true: two nodes of one plugin differ);
#     NEGATIVE CONTROL: the programs: value (reverse=zzz) reaches neither;
#   * the state has a line per piece (n2/<piece>) and one for the step, and
#     `ndm status` lists the pieces under the step and counts the step done;
#   * a second run runs nothing again;
#   * a new raw piece is converted alone; the step made from the conversion
#     before is stale in that run and in every later one (ndm_start and ndm
#     status); NEGATIVE CONTROL: a state from before calls nothing stale;
#   * a piece that fails: the step is failed, the steps after it are not run,
#     the other node is; the next run runs only that piece again;
#   * a piece without input of this kind (exit 3) does not fail the step;
#   * the raw pieces are found by the conversion nodes' suffixes: a node's own,
#     else its plugin's entry in the session file; NEGATIVE CONTROL: none
#     anywhere is refused; and without a pipeline file nothing is run;
#   * overwrite: an output that exists is skipped by default (NEGATIVE
#     CONTROL) and replaced with overwrite=true on the node (put back when the
#     conversion then fails); once the step is
#     done in the run's state it is not replaced again;
#   * without raw pieces the conversion steps do nothing, and say so;
#   * the in-YAML graph (no pipeline file) still runs the plugins per piece
#     with the programs: values.
set -u
SCRIPTS="$(cd "$(dirname "$0")/../scripts" && pwd)"
python3 -c "import yaml" 2>/dev/null || { echo "SKIPPED: python3 with pyyaml is needed"; exit 0; }
TMP=$(mktemp -d) || exit 1
trap 'cd /; rm -rf "$TMP"' EXIT
fails=0
check() { if [ "$1" = 0 ]; then echo "  ok:   $2"; else echo "  FAIL: $2"; printf '%s\n' "${3:-}" | tail -14 | sed 's/^/        /'; fails=$((fails+1)); fi; }

mkdir -p "$TMP/bin"
export LOG="$TMP/log"
cat > "$TMP/bin/ndm_ncs2dat" <<'SH'
#!/usr/bin/env bash
source ndm_functions
program=$(basename $0)
session=$1
r=$(read_script_parameter $session reverse)
echo "${NDM_NODE:-none} $program $(basename $session) reverse=$r" >> "$LOG"
[ "${FAIL_PIECE:-}" = "$NDM_NODE" ] && exit 1
[ "${NOINPUT_PIECE:-}" = "$NDM_NODE" ] && exit $INPUTS_MISSING
exit 0
SH
cat > "$TMP/bin/ndm_mergedat" <<'SH'
#!/usr/bin/env bash
source ndm_functions
program=$(basename $0)
session=$1
ndm_overwrite=$(read_script_parameter $session overwrite)
outputs_exist $session.dat && exit $OUTPUTS_EXIST
[ "${FAIL_MERGE:-}" = "$NDM_NODE" ] && exit 1
echo "${NDM_NODE:-none} $program $(basename $session) wrote" >> "$LOG"
echo "made by ${NDM_NODE:-none}" > $session.dat
exit 0
SH
cat > "$TMP/bin/ndm_hipass" <<'SH'
#!/usr/bin/env bash
echo "${NDM_NODE:-none} ndm_hipass $(basename $1)" >> "$LOG"
exit 0
SH
chmod +x "$TMP/bin/"*
export PATH="$TMP/bin:$SCRIPTS:$PATH"
ndm() { bash "$SCRIPTS/ndm" "$@"; }
start() { bash "$SCRIPTS/ndm_start" "$@" 2>&1 </dev/null; }
B=Maze-20260101

setup() {   # [merge parameters]
	W=$(mktemp -d "$TMP/w.XXXX") || exit 1; cd "$W" || exit 1
	cat > Maze.yaml <<'EOF'
generalInfo:
  date: ~
acquisitionSystem: {nBits: 16, nChannels: 4, samplingRate: 20000}
programs:
  - name: ndm_start
    parameters: []
  - name: ndm_ncs2dat
    parameters:
      - {name: reverse, value: zzz}
EOF
	cat > Maze.ndm.default.pipeline <<EOF
nodes:
  - {id: n1, type: ndm_start}
  - {id: n2, type: ndm_ncs2dat, params: {reverse: 'false'${NODE_SUFFIXES-, suffixes: nlx}}}
  - {id: n3, type: ndm_mergedat, params: {${1:-overwrite: 'false'}}}
  - {id: n4, type: ndm_hipass}
  - {id: n5, type: ndm_ncs2dat, params: {reverse: 'true'}}
edges:
  - {from: n1, to: n2}
  - {from: n2, to: n3}
  - {from: n3, to: n4}
  - {from: n1, to: n5}
EOF
	mkdir $B-nlx
	: > $B-nlx/$B-01-nlx.ncs; : > $B-nlx/$B-02-nlx.ncs
	: > "$LOG"
}

# ── each node, each piece, the node's own parameters ──────────────────────────
setup
out=$(start Maze.yaml); rc=$?
expect="n2/$B-01 ndm_ncs2dat $B-01 reverse=false
n2/$B-02 ndm_ncs2dat $B-02 reverse=false
n3/$B-01 ndm_mergedat $B-01 wrote
n3/$B-02 ndm_mergedat $B-02 wrote
n4 ndm_hipass $B
n5/$B-01 ndm_ncs2dat $B-01 reverse=true
n5/$B-02 ndm_ncs2dat $B-02 reverse=true"
[ $rc = 0 ] && [ "$(sort "$LOG")" = "$(echo "$expect" | sort)" ]
check $? "each conversion node runs once per piece with its own parameters (n2 false, n5 true), then the plan goes on" "rc=$rc
$(cat "$LOG")
$out"
! grep -q "reverse=zzz" "$LOG"
check $? "NEGATIVE CONTROL: the programs: value (zzz) reaches neither node" "$(cat "$LOG")"
# n2 before n3 before n4 (the edges), piece by piece within a step
order=$(grep -n "" "$LOG" | grep -E "n2/$B-02|n3/$B-01|n4 " | cut -d: -f1 | tr '\n' ' ')
set -- $order; [ "$1" -lt "$2" ] && [ "$2" -lt "$3" ]
check $? "in plan order: every piece of n2, then n3, then n4" "$(cat "$LOG")"

st=$B/$B.ndm.default.state
[ "$(grep -c "^n2/$B-0[12]	done	" $st)" = 2 ] && grep -q "^n2	done	.*	$B-01 $B-02	" $st
check $? "the state: a line per piece (n2/<piece>) and the step's own, with the pieces it was made for" "$(cat $st)"
out=$(ndm status Maze.yaml)
echo "$out" | grep -q "^Stage:    finished$" && echo "$out" | grep -q "^Progress: 4 of 4 steps done$" \
	&& echo "$out" | grep -Eq "^    \+ n2 +ncs2dat +$B +done" && echo "$out" | grep -Eq "^        \+ $B-01 +done" \
	&& echo "$out" | grep -Eq "^        \+ $B-02 +done" && ! echo "$out" | grep -q " session"
check $? "ndm status: the conversion steps count as steps (4 of 4 done), their pieces listed under them" "$out"

: > "$LOG"
out=$(start Maze.yaml); rc=$?
[ $rc = 0 ] && [ ! -s "$LOG" ]
check $? "a second run runs nothing again" "$(cat "$LOG")
$out"

# ── a new raw piece: converted alone; what was made from the step is stale, and stays so ──
: > $B-nlx/$B-03-nlx.ncs
: > "$LOG"
out=$(start Maze.yaml); rc=$?
[ "$(grep -c "ndm_ncs2dat" "$LOG")" = 2 ] && grep -q "^n2/$B-03 " "$LOG" && grep -q "^n3/$B-03 ndm_mergedat" "$LOG" \
	&& ! grep -q "ndm_hipass" "$LOG" && echo "$out" | grep -q "n4 (ndm_hipass): done in an earlier run, from what n3 gave before it ran again: stale"
check $? "a third piece appears: only it is converted (by n2, n3, n5); n4, made from n3 before, is named stale" "rc=$rc
$(cat "$LOG")
$out"
out=$(start Maze.yaml); rc=$?
st2=$(ndm status Maze.yaml)
echo "$out" | grep -q "n4 (ndm_hipass): done in an earlier run, from what n3 gave before it ran again: stale" \
	&& echo "$st2" | grep -Eq "^    ~ n4 +hipass +$B +stale .*done before n3 ran again since" \
	&& echo "$st2" | grep -q "^Progress: 3 of 4 steps done (1 stale)$"
check $? "and in the next run too, and in ndm status: the state remembers which execution of n3 it was made from" "$out
$st2"
# NEGATIVE CONTROL: a state without that (as written before this change) calls nothing stale
cut -f1-7 $st > st.old && cp st.old $st
out=$(start Maze.yaml); rc=$?
! echo "$out" | grep -q "stale"
check $? "NEGATIVE CONTROL: a state from before (no record of what a step was made from): nothing is called stale" "$out"

# ── a piece fails: the step fails, what depends on it is not run ──────────────
setup
out=$(FAIL_PIECE=n2/$B-02 start Maze.yaml); rc=$?
[ $rc = 1 ] && grep -q "^n2/$B-01 " "$LOG" && ! grep -q "ndm_mergedat\|ndm_hipass" "$LOG" && grep -q "^n5/$B-02 " "$LOG" \
	&& echo "$out" | grep -q "n3 (ndm_mergedat): not run, n2 did not complete"
check $? "a piece of n2 fails (exit 1): n3 and n4 are not run, the other node n5 is" "rc=$rc
$(cat "$LOG")
$out"
out=$(ndm status Maze.yaml)
echo "$out" | grep -q "^Stage:    stopped: n2 (ncs2dat) on $B failed" && echo "$out" | grep -Eq "^        x $B-02 +failed" \
	&& echo "$out" | grep -Eq "^        \+ $B-01 +done" && echo "$out" | grep -Eq "^    x n3 +mergedat.* blocked"
check $? "ndm status: stopped at n2, the failed piece named, n3 blocked" "$out"
: > "$LOG"
out=$(start Maze.yaml); rc=$?
[ $rc = 0 ] && [ "$(grep -c "ndm_ncs2dat" "$LOG")" = 1 ] && grep -q "^n2/$B-02 " "$LOG" && grep -q "^n4 ndm_hipass" "$LOG"
check $? "the next run converts only the piece that failed, then goes on" "rc=$rc
$(cat "$LOG")"

# ── a piece without input of this kind does not fail the step ─────────────────
setup
out=$(NOINPUT_PIECE=n2/$B-01 start Maze.yaml); rc=$?
[ $rc = 0 ] && grep -q "^n4 ndm_hipass" "$LOG" && grep -q "^n2/$B-01	missing	" $B/$B.ndm.default.state
check $? "a piece with no input of this kind (exit 3): recorded as missing, the step is done, the plan goes on" "rc=$rc
$(cat "$LOG")"
out2=$(ndm status Maze.yaml)
echo "$out2" | grep -Eq "^        - $B-01 +no input of this kind" && echo "$out2" | grep -q "^Stage:    finished$"
check $? "ndm status says so for that piece" "$out2"

# ── overwrite ─────────────────────────────────────────────────────────────────
setup
mkdir $B; echo "from before" > $B/$B-01.dat
out=$(start Maze.yaml); rc=$?
[ "$(cat $B/$B-01.dat)" = "from before" ] && [ "$(cat $B/$B-02.dat)" = "made by n3/$B-02" ]
check $? "NEGATIVE CONTROL: without overwrite an output that exists is kept (the step skips that piece)" "$(cat $B/$B-01.dat)
$out"
setup "overwrite: 'true'"
mkdir $B; echo "from before" > $B/$B-01.dat
out=$(start Maze.yaml); rc=$?
[ "$(cat $B/$B-01.dat)" = "made by n3/$B-01" ] && echo "$out" | grep -q "$B-01.dat' exists: replaced (overwrite)" && [ ! -e $B/$B-01.dat.prev ]
check $? "overwrite=true on the node: the output that exists is replaced, and said; nothing is left of the old one" "$(ls $B; cat $B/$B-01.dat)
$out"
# the step fails after setting the recording aside: the one that was there is put back
setup "overwrite: 'true'"
mkdir $B; echo "from before" > $B/$B-01.dat
out=$(FAIL_MERGE=n3/$B-01 start Maze.yaml); rc=$?
[ $rc = 1 ] && [ "$(cat $B/$B-01.dat)" = "from before" ] && [ ! -e $B/$B-01.dat.prev ] \
	&& echo "$out" | grep -q "$B-01.dat was not made again: the one that was there is put back"
check $? "the conversion fails after it set the recording aside: the recording that was there is put back, and said" "rc=$rc $(ls $B)
$out"
setup "overwrite: 'true'"
mkdir $B; echo "from before" > $B/$B-01.dat
start Maze.yaml >/dev/null
echo "edited after the run" > $B/$B-01.dat
: > "$LOG"
out=$(start Maze.yaml); rc=$?
[ "$(cat $B/$B-01.dat)" = "edited after the run" ] && [ ! -s "$LOG" ]
check $? "once the step is done in the run's state it is not run, and nothing replaced, again" "$(cat $B/$B-01.dat)
$(cat "$LOG")"
: > $B/$B.lineage
out=$(NDM_RERUN=1 start Maze.yaml); rc=$?
echo "$out" | grep -q "overwrite, and $B was cleaned since" && [ "$(cat $B/$B-01.dat)" = "made by n3/$B-01" ]
check $? "NDM_RERUN=1 with overwrite after a cleaning round (a .lineage is there): replaced, with the warning that what was cleaned is from the old data" "$out"

# ── no raw pieces (a session that starts from its .dat): nothing to do, said ──
setup
/bin/rm -r $B-nlx; mkdir $B
out=$(start Maze.yaml $B); rc=$?
st=$(ndm status Maze.yaml $B)
[ $rc = 0 ] && echo "$out" | grep -q "n2 (ndm_ncs2dat): no raw pieces to convert" && grep -q "^n4 ndm_hipass" "$LOG" \
	&& ! grep -q "ndm_ncs2dat" "$LOG" && echo "$st" | grep -Eq "^    \+ n2 +ncs2dat .*no raw pieces: nothing to convert"
check $? "no raw pieces: the conversion steps do nothing and say so (ndm_start and ndm status), the plan goes on" "rc=$rc
$out
$st"

# ── where the raw pieces come from: the conversion nodes' suffixes ───────────
# no node sets suffixes, the session file's ndm_ncs2dat entry does: that one is used
NODE_SUFFIXES= setup
printf '      - {name: suffixes, value: nlx}\n' >> Maze.yaml
out=$(start Maze.yaml); rc=$?
[ $rc = 0 ] && [ "$(grep -c "n2/$B-0[12] ndm_ncs2dat" "$LOG")" = 2 ]
check $? "a conversion node without suffixes: its plugin's entry in the session file gives them" "rc=$rc
$(cat "$LOG")
$out"
# no suffixes anywhere: the session directories cannot be found, and that is said
NODE_SUFFIXES= setup
out=$(start Maze.yaml); rc=$?
[ $rc != 0 ] && echo "$out" | grep -q "no conversion node with suffixes in the pipeline" && [ ! -s "$LOG" ]
check $? "NEGATIVE CONTROL: no suffixes on any conversion node: refused, naming that, nothing run" "rc=$rc
$out"

# ── no pipeline file: nothing is run (the programs: list is not a pipeline) ───
setup
rm Maze.ndm.default.pipeline
out=$(start Maze.yaml); rc=$?
[ $rc = 11 ] && echo "$out" | grep -q "no pipeline to run" && [ ! -s "$LOG" ]
check $? "no pipeline file: ndm_start stops (exit 11) and runs nothing" "rc=$rc
$(cat "$LOG")
$out"

echo "test_start_pipeline_conversion: $([ $fails = 0 ] && echo PASS || echo "FAIL ($fails)")"
[ $fails = 0 ]
