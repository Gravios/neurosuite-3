#!/usr/bin/env bash
# A step that ndm_start runs again makes its outputs again.
#
# Most steps skip when their output is there (outputs_exist, exit 10).  When
# ndm_start ran such a step again -- its node's parameters changed, or
# NDM_RERUN=1 -- the step skipped, and the state recorded it as done under the
# new parameters: the files were from the old ones.  Now a step run again is
# told to replace its outputs (NDM_OVERWRITE=1).
#
# Pipeline: ndm_start -> ndm_hipass (n2) -> ndm_klustakwik (n3) -> ndm_stripdat
# (n4).  The stand-ins write their parameter into their output: ndm_hipass
# (s.fil) and ndm_klustakwik (s.clu.1) through the real outputs_exist of
# ndm_functions, as the real steps do; ndm_stripdat has a rule of its own and
# keeps what is there (exit 10), as the real one does for a recording carried
# on in place.  ndm_start, ndm_pipeline.py and `ndm status` are the real ones.
#
#   * first run: the outputs are made; NEGATIVE CONTROL: a second run makes
#     nothing again;
#   * an output that is there before the first run is kept (NEGATIVE CONTROL:
#     a first run does not replace what it finds);
#   * n2's parameter changed: s.fil is made again with the new value;
#   * n3's parameter changed: the sort is made again and the one that was
#     there (it may be curated) is kept as s.clu.1.prev;
#   * n4's parameter changed, but the step keeps its output: said, the step
#     stays "changed" in the state and in `ndm status`, and the next run
#     tries again;
#   * NDM_RERUN=1: every output is made again;
#   * the warning: before any step runs, ndm_start says which steps are run
#     again and what becomes of their outputs (NDM_RERUN=1: all of them), and
#     `ndm status` says it before the run; NEGATIVE CONTROL: no warning when
#     nothing is run again.
set -u
SCRIPTS="$(cd "$(dirname "$0")/../scripts" && pwd)"
python3 -c "import yaml" 2>/dev/null || { echo "SKIPPED: python3 with pyyaml is needed"; exit 0; }
TMP=$(mktemp -d) || exit 1
trap 'cd /; rm -rf "$TMP"' EXIT
fails=0
check() { if [ "$1" = 0 ]; then echo "  ok:   $2"; else echo "  FAIL: $2"; printf '%s\n' "${3:-}" | tail -14 | sed 's/^/        /'; fails=$((fails+1)); fi; }

mkdir -p "$TMP/bin"
export LOG="$TMP/log"
maker() {   # plugin-name output-suffix
	cat > "$TMP/bin/$1" <<SH
#!/usr/bin/env bash
source ndm_functions
program=\$(basename \$0)
session=\$1
v=\$(read_script_parameter \$session value)
outputs_exist \$session.$2 && exit \$OUTPUTS_EXIST
echo "\$NDM_NODE \$program value=\$v" >> "\$LOG"
echo "value=\$v" > \$session.$2
exit 0
SH
	chmod +x "$TMP/bin/$1"
}
maker ndm_hipass fil
maker ndm_klustakwik clu.1
cat > "$TMP/bin/ndm_stripdat" <<'SH'
#!/usr/bin/env bash
source ndm_functions
program=$(basename $0)
session=$1
v=$(read_script_parameter $session value)
if [ -e $session.strip ]; then echo_message "$session.strip is there already; remove it to subtract again"; exit $OUTPUTS_EXIST; fi
echo "$NDM_NODE $program value=$v" >> "$LOG"
echo "value=$v" > $session.strip
exit 0
SH
chmod +x "$TMP/bin/ndm_stripdat"
export PATH="$TMP/bin:$SCRIPTS:$PATH"
ndm() { bash "$SCRIPTS/ndm" "$@"; }
start() { bash "$SCRIPTS/ndm_start" "$@" 2>&1 </dev/null; }

pipeline() {   # value of n2, n3, n4
	cat > s.ndm.default.pipeline <<EOF
nodes:
  - {id: n1, type: ndm_start}
  - {id: n2, type: ndm_hipass, base: root, params: {value: '$1'}}
  - {id: n3, type: ndm_klustakwik, base: root, params: {value: '$2'}}
  - {id: n4, type: ndm_stripdat, base: root, params: {value: '$3'}}
edges:
  - {from: n1, to: n2}
  - {from: n2, to: n3}
  - {from: n3, to: n4}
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
	pipeline a a a
	: > "$LOG"
}

setup
out=$(start s); rc=$?
[ $rc = 0 ] && [ "$(cat s/s.fil)" = "value=a" ] && [ "$(cat s/s.clu.1)" = "value=a" ] && [ "$(cat s/s.strip)" = "value=a" ]
check $? "first run: the three outputs are made" "rc=$rc
$out"
: > "$LOG"
out=$(start s); rc=$?
[ $rc = 0 ] && [ ! -s "$LOG" ] && ! echo "$out" | grep -qi "replaced\|made again\|replacing"
check $? "NEGATIVE CONTROL: a second run makes nothing again" "$out"

# n2's parameter changed
pipeline b a a
: > "$LOG"
out=$(start s); rc=$?
[ "$(cat s/s.fil)" = "value=b" ] && grep -q "^n2 ndm_hipass value=b" "$LOG" && echo "$out" | grep -q "s.fil' exists: replaced (overwrite)"
check $? "n2's parameter changed: the step is run again and s.fil is made again (it used to be kept: 'exists, skipping')" "$(cat s/s.fil)
$out"
[ "$(cat s/s.clu.1)" = "value=a" ] && echo "$out" | grep -q "n3 (ndm_klustakwik): done in an earlier run, from what n2 gave before it ran again: stale"
check $? "the sort after it is not made again; it is named stale" "$out"
# the warning comes before any step runs, and names the step
first=$(echo "$out" | grep -n "REPLACING THEIR OUTPUTS: n2 (hipass)" | cut -d: -f1)
ran=$(echo "$out" | grep -n "n2 (ndm_hipass): its parameters or base changed" | cut -d: -f1)
[ -n "$first" ] && [ -n "$ran" ] && [ "$first" -lt "$ran" ] && echo "$out" | grep -q "1 step(s) changed since they ran and are run again" \
	&& echo "$out" | grep -q "A sort (.clu) is made anew; the one that is there (also a curated one) is kept as <file>.prev" \
	&& echo "$out" | grep -q "Files that can be made again (.fil, .fet, .lfp, ...) are removed"
check $? "before any step runs, ndm_start warns that the changed step is run again and replaces its outputs, and how" "$out"

# n3's parameter changed: the sort that was there is kept
echo "curated by hand" > s/s.clu.1
pipeline b c a
out=$(start s); rc=$?
[ "$(cat s/s.clu.1)" = "value=c" ] && [ "$(cat s/s.clu.1.prev)" = "curated by hand" ] \
	&& echo "$out" | grep -q "s.clu.1' exists: made again; the one that was there is kept as 's/s.clu.1.prev'\|s.clu.1.prev"
check $? "n3's parameter changed: the sort is made again, the one that was there (curated) is kept as s.clu.1.prev" "$(cat s/s.clu.1; cat s/s.clu.1.prev 2>&1)
$out"

# n4 keeps its output whatever it is told: not recorded as done under the new parameter
pipeline b c d
: > "$LOG"
out=$(start s); rc=$?
st=$(ndm status s)
echo "$st" | grep -q "^Warning:  the next run runs 1 changed step(s) again and replaces their outputs"
check $? "ndm status warns of it before the run: the next run replaces the outputs of the changed step" "$st"
[ "$(cat s/s.strip)" = "value=a" ] && ! grep -q "ndm_stripdat" "$LOG" \
	&& echo "$out" | grep -q "n4 (ndm_stripdat): run again, but it kept the outputs that were there" \
	&& echo "$st" | grep -Eq "^    ~ n4 +stripdat .* changed"
check $? "n4's parameter changed but the step keeps its output: said, and the step stays 'changed' (it used to be recorded as done)" "$out
$st"
out=$(start s); rc=$?
echo "$out" | grep -q "n4 (ndm_stripdat): its parameters or base changed since it ran; running it again" \
	&& echo "$out" | grep -q "run again, but it kept the outputs"
check $? "the next run tries again and says so again" "$out"
/bin/rm s/s.strip
: > "$LOG"
out=$(start s); rc=$?
st=$(ndm status s)
[ "$(cat s/s.strip)" = "value=d" ] && echo "$st" | grep -Eq "^    \+ n4 +stripdat .* done"
check $? "its output removed, as its message says: made with the new parameter, done" "$out
$st"

# NDM_RERUN=1 makes every output again
: > "$LOG"
echo "left by the run before" > s/s.fil
out=$(NDM_RERUN=1 start s); rc=$?
[ "$(cat s/s.fil)" = "value=b" ] && [ "$(cat s/s.clu.1)" = "value=c" ] && [ "$(grep -c "ndm_hipass\|ndm_klustakwik" "$LOG")" = 2 ] \
	&& echo "$out" | grep -q "n4 (ndm_stripdat): run again, but it kept the outputs" \
	&& echo "$out" | grep -q "NDM_RERUN=1: every step is run again and REPLACES ITS OUTPUTS in s/"
check $? "NDM_RERUN=1: warned first; the outputs are made again (they used to be kept); the step with a rule of its own keeps its output, said" "$(cat "$LOG")
$out"

# NEGATIVE CONTROL: an output found by a first run is kept
setup
echo "from before" > s/s.fil
out=$(start s); rc=$?
[ $rc = 0 ] && [ "$(cat s/s.fil)" = "from before" ] && echo "$out" | grep -q "s.fil' exists, skipping this step"
check $? "NEGATIVE CONTROL: an output that is there before the first run is kept (a first run replaces nothing)" "$(cat s/s.fil)
$out"

echo "test_start_pipeline_rerun_outputs: $([ $fails = 0 ] && echo PASS || echo "FAIL ($fails)")"
[ $fails = 0 ]
