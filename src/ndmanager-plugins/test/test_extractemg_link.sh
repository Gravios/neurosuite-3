#!/usr/bin/env bash
# ndm_extractemg names the EMG-cleaned recording SESSION-e.dat (signal base,
# recorded in SESSION.lineage; naming: legacy keeps SESSION-emgclean.dat) and
# makes it reachable as SESSION.emgclean (a relative symlink), so a later
# step can read it with inputExtension: emgclean — after a run, on a re-run
# that finds every output present, and never over a regular file of that
# name.  process_extractemg is replaced by a stand-in that writes the files.
#
# Run from anywhere:  bash src/ndmanager-plugins/test/test_extractemg_link.sh
set -u
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SCRIPTS="$HERE/../scripts"
TMP="$(mktemp -d)" || exit 1
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/bin" "$TMP/s"
cat > "$TMP/bin/process_extractemg" <<'SH'
#!/bin/bash
base=${@: -1}
: > "$base-emgclean.dat"; : > "$base.res.emg.1"; : > "$base.spk.emg.1"; : > "$base.emg.1"
: > "$base.flat.emg.1"; : > "$base.env.emg.1"; : > "$base.bst.emg.1"
SH
chmod +x "$TMP/bin/"*
cd "$TMP/s"
: > s.dat
cat > s.yaml <<'YAML'
acquisitionSystem: {nChannels: 4, samplingRate: 20000, nBits: 16}
anatomicalDescription:
  channelGroups:
    - channels: [{id: 0, skip: 0}, {id: 1, skip: 0}, {id: 2, skip: 0}, {id: 3, skip: 0}]
spikeDetection:
  channelGroups:
    - channels: [0, 1, 2, 3]
      nSamples: 32
      peakSampleIndex: 16
probes:
  - {probeId: 1, probeFile: x.probe, channelOffset: 0, anatomicalGroups: [1]}
programs:
  - name: ndm_extractemg
    parameters: []
YAML

fail=0
check() {   # name expected actual
    if [ "$2" == "$3" ]; then echo "  [PASS] $1"
    else echo "  [FAIL] $1: expected [$2], got [$3]"; fail=$((fail + 1)); fi
}
run() { PATH="$TMP/bin:$SCRIPTS:$PATH" bash "$SCRIPTS/ndm_extractemg" s >run.log 2>&1; echo $?; }

check "run succeeds" 0 "$(run)"
check "s.emgclean links to s-e.dat (lineage naming)" "s-e.dat" "$(readlink s.emgclean 2>/dev/null)"
check "no s-emgclean.dat left" "absent" "$([ -e s-emgclean.dat ] && echo present || echo absent)"
check "s-e.yaml links to s.yaml" "s.yaml" "$(readlink s-e.yaml 2>/dev/null)"
check "s.lineage records s-e" "s-e ndm_extractemg" "$(python3 -c 'import yaml; e=yaml.safe_load(open("s.lineage"))[-1]; print(e["base"], e["step"])')"
rm -f s.emgclean
check "re-run with outputs present" 0 "$(run)"
check "link restored on re-run" "s-e.dat" "$(readlink s.emgclean 2>/dev/null)"
rm -f s.emgclean; echo keep > s.emgclean
run >/dev/null
check "a regular s.emgclean is left alone" "keep" "$(cat s.emgclean)"
rm -f s.emgclean
# a later step used s-e.dat in place: the lineage says the cleaning is done
mv s-e.dat s-es1.dat
PATH="$SCRIPTS:$PATH" ndm_lineage record s-es1 --parent s-e --step ndm_stripdat --code s1 --in-place
run >/dev/null
check "not re-run once s-e.dat became s-es1.dat" "absent" "$([ -e s-e.dat ] && echo present || echo absent)"
grep -q "nothing to do" run.log; check "says so" 0 $?
# ndm_lineage replay (NDM_REPLAY=1) makes it again, and records nothing new
before=$(cat s.lineage)
NDM_REPLAY=1 run >/dev/null
check "under replay: s-e.dat made again" "present" "$([ -e s-e.dat ] && echo present || echo absent)"
check "under replay: s.lineage unchanged" "same" "$([ "$(cat s.lineage)" = "$before" ] && echo same || echo changed)"
# naming: legacy keeps the old name
rm -f s-*.dat s.lineage s-e.yaml s-es1.yaml s.emgclean
python3 - s.yaml <<'PY'
import sys
p = sys.argv[1]; s = open(p).read()
open(p, "w").write(s.replace("    parameters: []", "    parameters:\n      - {name: naming, value: legacy, status: Optional}"))
PY
check "legacy run succeeds" 0 "$(run)"
check "legacy: s.emgclean links to s-emgclean.dat" "s-emgclean.dat" "$(readlink s.emgclean 2>/dev/null)"
check "NEGATIVE CONTROL: legacy writes no lineage" "absent" "$([ -e s.lineage ] && echo present || echo absent)"

[ $fail -eq 0 ] && echo "OK" || { echo "FAILED ($fail)"; sed 's/\x1b\[[0-9;]*m//g' run.log | tail -5; }
exit $fail
