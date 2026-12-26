#!/usr/bin/env bash
# The filter's settings (SESSION.fil.params) are the pipeline's: what the filter
# node of the session's pipeline file says for the signal base, also when
# ndm_hipass is typed by hand.  The pipeline file is only read.
#
# The real ndm_hipass, ndm_detectspikes, ndm_pipeline.py and ndm_lineage, with
# stand-in programs that write their arguments.  Pipeline: two filter nodes, n2
# in a loop of two rounds (420 Hz; 500 Hz in round 2) and n6 after it (600 Hz);
# the session file says 800 Hz.
#
# NEGATIVE CONTROLS: without a pipeline file the session file's 800 Hz; a base
# the filter nodes do not agree on; an unreadable pipeline file stops the step.
#
# Run from anywhere:  bash src/ndmanager-plugins/test/test_fil_settings_pipeline.sh
set -u
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SCRIPTS="$(cd "$HERE/../scripts" && pwd)"
TMP="$(mktemp -d)" || exit 1
trap 'rm -rf "$TMP"' EXIT
python3 -c 'import yaml' 2>/dev/null || { echo "test_fil_settings_pipeline: SKIPPED (PyYAML not installed)"; exit 0; }
mkdir -p "$TMP/bin" "$TMP/s"
printf '#!/bin/bash\necho "$*" > "${@: -1}"\n' > "$TMP/bin/process_butterworth"
printf '#!/bin/bash\necho 1,1:1,1\n' > "$TMP/bin/process_medianthreshold"
printf '#!/bin/bash\nb="${@: -1}"; for g in 1 2; do echo > "$b.res.$g"; echo > "$b.spk.$g"; done\n' > "$TMP/bin/process_extractspikes"
chmod +x "$TMP/bin/"*
export PATH="$TMP/bin:$SCRIPTS:$PATH"
unset NDM_NODE NDM_NODE_PARAMS NDM_UPSTREAM_PARAMS NDM_ROUND NDM_PIPELINE
cd "$TMP/s"
cat > s.yaml <<'Y'
acquisitionSystem: {nChannels: 4, samplingRate: 20000, nBits: 16}
spikeDetection:
  channelGroups:
    - {channels: [0, 1], nSamples: 32, peakSampleIndex: 16}
    - {channels: [2, 3], nSamples: 32, peakSampleIndex: 16}
programs:
  - name: ndm_hipass
    parameters:
      - {name: highPassHz, value: 800, status: Optional}
      - {name: order, value: 4, status: Optional}
  - name: ndm_detectspikes
    parameters:
      - {name: thresholdFactor, value: 1.5, status: Optional}
      - {name: refractoryPeriod, value: 25, status: Optional}
      - {name: peakSearchLength, value: 50, status: Optional}
      - {name: start, value: 0, status: Optional}
      - {name: duration, value: 1, status: Optional}
Y
cat > "$TMP/s.pipeline" <<'P'
nodes:
  - {id: n1, type: ndm_start, enabled: true, params: {}}
  - {id: n0, type: ndm_extractemg, enabled: true, params: {}}
  - {id: n2, type: ndm_hipass, enabled: true, params: {highPassHz: '420', lowPassHz: ''}}
  - {id: n3, type: ndm_detectspikes, enabled: true, params: {method: standard}}
  - {id: n4, type: ndm_stripdat, enabled: true, params: {round: '${round}'}}
  - {id: n6, type: ndm_hipass, enabled: true, params: {highPassHz: '600', lowPassHz: '6000'}}
edges:
  - {from: n1, to: n0}
  - {from: n0, to: n2}
  - {from: n2, to: n3}
  - {from: n3, to: n4}
  - {from: n4, to: n6}
loops:
  - {id: L1, rounds: 2, nodes: [n2, n3, n4], table: {n2.highPassHz: ['420', '500']}}
P
PIPE=s.ndm.default.pipeline
cp "$TMP/s.pipeline" $PIPE
sum0=$(cksum < $PIPE)
head -c 8000 /dev/urandom > s.dat
codes=""
for c in e s1 s2 s3; do
    ndm_lineage record "s-$codes$c" --parent "s${codes:+-$codes}" --step x --code $c -- true >/dev/null
    codes=$codes$c; cp s.dat s-$codes.dat; ndm_lineage ensure-yaml s-$codes >/dev/null
done

fail=0
check() {   # name status [detail]
    if [ "$2" = 0 ]; then echo "  [PASS] $1"
    else echo "  [FAIL] $1${3:+: $3}"; fail=$((fail + 1)); fi
}
has() { grep -qx "$2	$3" "$1.fil.params"; }
hipass() { bash "$SCRIPTS/ndm_hipass" "$@" 2>&1; }

# ── set by hand, from the pipeline ──
out=$(hipass --settings-only s-e); st=$?
[ $st = 0 ] && has s-e highPassHz 420 && has s-e lowPassHz 0 && has s-e order 4 && [ ! -e s-e.fil ] && echo "$out" | grep -q "node n2@r1 of $PIPE"
check "--settings-only: the pipeline's 420 Hz, not the session file's 800; what the node leaves open is the session file's" $? "$out"
hipass --settings-only s-es1 >/dev/null; hipass --settings-only s-es1s2 >/dev/null
has s-es1 highPassHz 500 && has s-es1s2 highPassHz 600 && has s-es1s2 lowPassHz 6000
check "each base has its own node's: round 2's value, and the node after the loop" $? "$(cat s-es1.fil.params s-es1s2.fil.params)"
hipass s-es1s2 >/dev/null
grep -q -- "-l 600 -u 6000" s-es1s2.fil && has s-es1s2 highPassHz 600
check "ndm_hipass typed by hand makes the .fil with them too" $? "$(cat s-es1s2.fil 2>&1)"

# ── the pipeline changes ──
printf 'recording\ts.dat\nsubtract\tx.sub.1\n' >> s-e.fil.params
sed "s/highPassHz: '420', lowPassHz: ''/highPassHz: '450', lowPassHz: ''/; s/\['420', '500'\]/['450', '500']/; s/highPassHz: '600'/highPassHz: '650'/" "$TMP/s.pipeline" > $PIPE
sum1=$(cksum < $PIPE)
out=$(bash "$SCRIPTS/ndm_detectspikes" s-e --method standard 2>&1); st=$?
[ $st = 0 ] && has s-e highPassHz 420 && echo "$out" | grep -q "highPassHz 420 -> 450" && echo "$out" | grep -q "ndm_hipass --settings-only s-e"
check "a step typed by hand reads with the settings that are there, and says that the pipeline has others" $? "$out"
out=$(hipass --settings-only s-e); st=$?
[ $st = 0 ] && has s-e highPassHz 450 && has s-e recording s.dat && has s-e subtract x.sub.1 && echo "$out" | grep -q "highPassHz 420 -> 450"
check "--settings-only takes the new ones, says what changed, and keeps what is filtered (recording, subtract)" $? "$out"
cp s-e.fil.params before; out=$(hipass --settings-only s-e); cmp -s before s-e.fil.params && ! echo "$out" | grep -q "Changed"
check "... and a second time changes nothing" $? "$out"
out=$(hipass --settings-only s-es1s2); st=$?
[ $st = 0 ] && has s-es1s2 highPassHz 600 && echo "$out" | grep -q "highPassHz 600 -> 650"
check "while there is a .fil its .fil.params stay what it was made with, and the difference is said" $? "$out"

# ── in a run ──
rm -f s-e.res.* ; sed 's/450/470/' "$TMP/s/s-e.fil.params" | grep -v -e recording -e subtract > x && mv x s-e.fil.params
python3 "$SCRIPTS/ndm_pipeline.py" emit $PIPE "$TMP/emit" > "$TMP/steps"
k=$(awk -F'\t' '$1 == "n3@r1" { print $5 }' "$TMP/steps")
out=$(NDM_NODE=n3@r1 NDM_NODE_PARAMS=$k NDM_UPSTREAM_PARAMS=${k%.params}.upstream bash "$SCRIPTS/ndm_detectspikes" s-e 2>&1); st=$?
[ $st = 0 ] && has s-e highPassHz 450 && echo "$out" | grep -q "highPassHz 470 -> 450"
check "a step of a run sets them to its filter node's before it reads" $? "$out"

[ "$(cksum < $PIPE)" = "$sum1" ] && ! ls | grep -q "pipeline.*\(partial\|prev\|~\)"
check "the pipeline file was never written" $? "$(ls)"

# ── NEGATIVE CONTROLS ──
out=$(hipass --settings-only s-es1s2s3); st=$?
[ $st = 0 ] && has s-es1s2s3 highPassHz 800 && echo "$out" | grep -q "differ, and none runs on s-es1s2s3"
check "a base no filter node runs on, and the nodes differ: the session file's 800 Hz, and it says so" $? "$out"
echo "nodes: [" > $PIPE; rm -f s-es1s2s3.fil.params
out=$(hipass --settings-only s-es1s2s3); st=$?
[ $st != 0 ] && [ ! -e s-es1s2s3.fil.params ] && echo "$out" | grep -q "cannot be read"
check "a pipeline file that cannot be read: an error, nothing written" $? "$out"
rm $PIPE s-e.fil.params
hipass --settings-only s-e >/dev/null; has s-e highPassHz 800
check "no pipeline file: the session file's 800 Hz" $? "$(cat s-e.fil.params 2>&1)"
sed "s/'420'/'333'/g" "$TMP/s.pipeline" > ../s.ndm.other.pipeline
NDM_PIPELINE=other hipass --settings-only s-e >/dev/null; has s-e highPassHz 333
check "NDM_PIPELINE names another pipeline, beside the session directory" $? "$(cat s-e.fil.params)"

[ "$sum0" != "$sum1" ] || fail=$((fail + 1))
[ $fail = 0 ] && echo "test_fil_settings_pipeline: PASS" || echo "test_fil_settings_pipeline: $fail FAILED"
exit $((fail > 0))
