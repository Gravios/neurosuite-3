#!/usr/bin/env bash
# A step that asks for another step's parameter gets what that step's node was
# given in the pipeline, not the session file's entry.
#
# ndm_extractspikes names the .res it cuts at from ndm_detectspikes' method
# (read_script_parameter -s ndm_detectspikes).  A Detect Spikes node with its
# own method wrote <s>.res.<its method>.N, and the Extract Spikes nodes after
# it asked the session file, got another method, and stopped: no such .res.
# ndm_start now hands each step the parameters of the steps before it
# (NDM_UPSTREAM_PARAMS; ndm_pipeline.py upstream_params).
#
# Stand-ins: ndm_detectspikes writes s.res.<its method>.1; ndm_extractspikes
# asks ndm_detectspikes for its method through the real read_script_parameter
# and needs that .res; ndm_pca and ndm_fiber-kit log what is there.
# ndm_start, ndm_pipeline.py and ndm_functions are the real ones.
#
#   * the graph  detect -> extract x 2 -> pca x 2 -> fiber-kit  runs through:
#     both extractions find the .res of the node's method, and fiber-kit runs
#     after both branches, with both .spk there;
#   * NEGATIVE CONTROL: without NDM_UPSTREAM_PARAMS the session file answers;
#   * a node value that is empty is not a value: the session file answers;
#   * the nearest step of the type counts (a second detection after the first);
#   * two equally near steps: a parameter counts only where they agree;
#   * a step does not get its own type's parameters from a step before it.
set -u
SCRIPTS="$(cd "$(dirname "$0")/../scripts" && pwd)"
python3 -c "import yaml" 2>/dev/null || { echo "SKIPPED: python3 with pyyaml is needed"; exit 0; }
TMP=$(mktemp -d) || exit 1
trap 'cd /; rm -rf "$TMP"' EXIT
fails=0
check() { if [ "$1" = 0 ]; then echo "  ok:   $2"; else echo "  FAIL: $2"; printf '%s\n' "${3:-}" | tail -14 | sed 's/^/        /'; fails=$((fails+1)); fi; }

mkdir -p "$TMP/bin"
export LOG="$TMP/log"
cat > "$TMP/bin/ndm_detectspikes" <<'SH'
#!/usr/bin/env bash
source ndm_functions
program=$(basename $0); session=$1
m=$(read_script_parameter $session method)
echo "$NDM_NODE detect method=$m" >> "$LOG"
: > $session.res.$m.1
SH
cat > "$TMP/bin/ndm_extractspikes" <<'SH'
#!/usr/bin/env bash
source ndm_functions
program=$(basename $0); session=$1
m=$(read_script_parameter $session method)
det=$(read_script_parameter -s ndm_detectspikes -a "" $session method)
thr=$(read_script_parameter -s ndm_detectspikes -a "" $session thresholdFactor)
echo "$NDM_NODE extract method=$m detect=$det threshold=$thr" >> "$LOG"
[ -e $session.res.$det.1 ] || { echo_error "no $session.res.$det.1"; exit 1; }
: > $session.spk.$m.1
SH
for p in ndm_pca ndm_fiber-kit; do
	cat > "$TMP/bin/$p" <<'SH'
#!/usr/bin/env bash
source ndm_functions
program=$(basename $0); session=$1
echo "$NDM_NODE $program method=$(read_script_parameter $session method) spk: $(ls | grep '\.spk\.' | tr '\n' ' ')" >> "$LOG"
SH
done
chmod +x "$TMP/bin/"*
export PATH="$TMP/bin:$SCRIPTS:$PATH"
start() { bash "$SCRIPTS/ndm_start" "$@" 2>&1 </dev/null; }
setup() {   # the session file's ndm_detectspikes method
	W=$(mktemp -d "$TMP/w.XXXX") || exit 1; cd "$W" || exit 1
	cat > s.yaml <<YAML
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
      - {name: method, value: $1}
      - {name: thresholdFactor, value: 9}
YAML
	mkdir s; head -c 4000 /dev/urandom > s/s.dat
	: > "$LOG"
}

echo "detect -> two extractions -> two pca -> fiber-kit:"
setup standard
cat > s.ndm.default.pipeline <<'EOF_P'
nodes:
  - {id: n1, type: ndm_start}
  - {id: n3, type: ndm_detectspikes, base: root, params: {method: stderiv_S3, thresholdFactor: ''}}
  - {id: n4, type: ndm_extractspikes, base: root, params: {method: stderiv_S3}}
  - {id: n5, type: ndm_extractspikes, base: root, params: {method: standard}}
  - {id: n7, type: ndm_pca, base: root, params: {method: stderiv_S3}}
  - {id: n6, type: ndm_pca, base: root, params: {method: standard}}
  - {id: n8, type: ndm_fiber-kit, base: root}
edges:
  - {from: n1, to: n3}
  - {from: n3, to: n4}
  - {from: n3, to: n5}
  - {from: n4, to: n7}
  - {from: n5, to: n6}
  - {from: n7, to: n8}
  - {from: n6, to: n8}
loops: []
EOF_P
out=$(start s); rc=$?
check $([ $rc = 0 ] && grep -q "^n4 extract method=stderiv_S3 detect=stderiv_S3 " "$LOG" && grep -q "^n5 extract method=standard detect=stderiv_S3 " "$LOG"; echo $?) \
	"both extractions are told the Detect node's method (the session file says standard)" "$out
$(cat "$LOG")"
check $([ -e s/s.spk.stderiv_S3.1 ] && [ -e s/s.spk.standard.1 ] && [ "$(tail -n 1 "$LOG")" = "n8 ndm_fiber-kit method= spk: s.spk.standard.1 s.spk.stderiv_S3.1 " ]; echo $?) \
	"fiber-kit runs last, after both branches, with both .spk there" "$(cat "$LOG")"
check $(grep -q "^n4 extract .* threshold=9$" "$LOG"; echo $?) \
	"an empty value on the Detect node is not a value: the session file's answers (thresholdFactor 9)" "$(cat "$LOG")"
check $(bash "$SCRIPTS/ndm" status s | grep -q "Progress: 6 of 6 steps done"; echo $?) "ndm status: 6 of 6 steps done" "$(bash "$SCRIPTS/ndm" status s)"

echo "NEGATIVE CONTROL -- the step on its own, outside ndm_start:"
( cd s && : > "$LOG" && ndm_extractspikes s >/dev/null 2>&1; echo $? > ../rc )
check $([ "$(cat rc)" != 0 ] && grep -q "detect=standard " "$LOG"; echo $?) \
	"without NDM_UPSTREAM_PARAMS the session file's method is read (and its .res is not there)" "$(cat "$LOG")"

echo "which step counts:"
plan_up() { python3 - "$SCRIPTS" "$1" <<'PY'
import sys, json
sys.path.insert(0, sys.argv[1])
import ndm_pipeline as P
nodes, edges, loops = P.load(sys.argv[2])
steps = P.plan(nodes, edges, loops)
for k, v in P.upstream_params(steps).items():
    print(k, json.dumps(v, sort_keys=True))
PY
}
cat > p.pipeline <<'EOF_P'
nodes:
  - {id: n1, type: ndm_start}
  - {id: a, type: ndm_detectspikes, params: {method: A, thresholdFactor: '2'}}
  - {id: b, type: ndm_detectspikes, params: {method: B}}
  - {id: x, type: ndm_extractspikes, params: {method: standard}}
  - {id: c, type: ndm_detectspikes, params: {method: C, thresholdFactor: '2', start: '5'}}
  - {id: d, type: ndm_detectspikes, params: {method: C, thresholdFactor: '3'}}
  - {id: y, type: ndm_pca}
edges:
  - {from: n1, to: a}
  - {from: a, to: b}
  - {from: b, to: x}
  - {from: n1, to: c}
  - {from: n1, to: d}
  - {from: c, to: y}
  - {from: d, to: y}
loops: []
EOF_P
up=$(plan_up p.pipeline)
check $(echo "$up" | grep -qx 'x {"ndm_detectspikes": \[\["method", "B"\]\]}'; echo $?) \
	"the nearest step of the type: x, after a then b, gets b's (not a's thresholdFactor either)" "$up"
check $(echo "$up" | grep -qx 'y {"ndm_detectspikes": \[\["method", "C"\]\]}'; echo $?) \
	"two equally near: only what both set to one value (method; not thresholdFactor, not start)" "$up"
check $(echo "$up" | grep -qx 'b {}' && echo "$up" | grep -qx 'a {}'; echo $?) \
	"a step is not given its own type's parameters from the step before it" "$up"
D=$(mktemp -d "$TMP/e.XXXX") || exit 1; python3 "$SCRIPTS/ndm_pipeline.py" emit p.pipeline "$D" > emit.out
n=$(grep -n "^x	" emit.out | cut -d: -f1)
check $([ "$(cat "$D/$n.upstream")" = "program: ndm_detectspikes
method	B" ] && [ "$(head -n 1 "$D/$n.params")" = "program: ndm_extractspikes" ]; echo $?) \
	"emit writes it beside the step's own parameters (<n>.upstream)" "$(cat "$D/$n.upstream")"

echo
if [ $fails = 0 ]; then echo "test_start_pipeline_upstream: PASS"; else echo "test_start_pipeline_upstream: FAIL ($fails)"; exit 1; fi
