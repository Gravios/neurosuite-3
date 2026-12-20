#!/usr/bin/env bash
# ndm_detectspikes recenterTopChannels: the session parameter reaches the stderiv
# engine as -k N, is refused with a bad value, and is not passed when unset
# (negative control).  With another method the stderiv options are not used:
# named in one warning, none reaches the engine, the detection runs (NEGATIVE
# CONTROL: none set, no warning).  Runs the real ndm_detectspikes with a
# stand-in engine that logs its arguments.
#
# Run from anywhere:  bash src/ndmanager-plugins/test/test_detect_recenter_top.sh
set -u
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SCRIPTS="$HERE/../scripts"
TMP="$(mktemp -d)" || exit 1
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/bin" "$TMP/s"
for b in process_extractspikes process_extractspikes_sdiff process_extractspikes_stderiv; do
    cat > "$TMP/bin/$b" <<'ENGINE'
#!/bin/bash
echo "$(basename "$0") $*" >> "$ARGLOG"
stem="${@: -1}"; groups=0
while [ $# -gt 0 ]; do
    case "$1" in -c) groups=$(echo "$2" | tr ':' '\n' | wc -l); shift 2 ;; *) shift ;; esac
done
for i in $(seq 1 $groups); do head -c 16 /dev/zero > "$stem.res.$i"; : > "$stem.spk.$i"; done
exit 0
ENGINE
done
cat > "$TMP/bin/process_medianthreshold" <<'ENGINE'
#!/bin/bash
echo "10 10"
ENGINE
chmod +x "$TMP/bin/"*
cd "$TMP/s"
export ARGLOG="$TMP/args.log"
fails=0
check() { if eval "$1"; then echo "  ok:   $2"; else echo "  FAIL: $2"; fails=$((fails + 1)); fi; }
yaml() {   # $1 = method, $2 = extra parameter lines
cat > s.yaml <<YAML
acquisitionSystem: {nBits: 16, nChannels: 2, samplingRate: 20000}
spikeDetection:
  channelGroups:
    - channels: [0, 1]
      nSamples: 32
      peakSampleIndex: 11
programs:
  - name: ndm_detectspikes
    parameters:
      - {name: method, value: $1, status: Optional}
      - {name: thresholdFactor, value: 1.5, status: Mandatory}
      - {name: refractoryPeriod, value: 16, status: Mandatory}
      - {name: peakSearchLength, value: 32, status: Mandatory}
      - {name: start, value: 0, status: Mandatory}
      - {name: duration, value: 1, status: Mandatory}
$2
YAML
}
head -c 400000 /dev/zero > s.fil
run() { rm -f "$ARGLOG" s.res.*; PATH="$TMP/bin:$SCRIPTS:$PATH" bash "$SCRIPTS/ndm_detectspikes" s > out.log 2>&1; }

yaml stderiv_S3 "      - {name: recenterTopChannels, value: 2, status: Optional}"
run; st=$?
check '[ $st -eq 0 ] && grep -q "process_extractspikes_stderiv .*-k 2" "$ARGLOG"' "recenterTopChannels 2 reaches the engine as -k 2"
check 'grep -q "on the 2 strongest channels" out.log' "the run log says so"
yaml stderiv_S3 "      - {name: recenterTopChannels, value: 0, status: Optional}"
run; st=$?
check '[ $st -eq 0 ] && grep -q -- "-k 0" "$ARGLOG"' "0 is passed as -k 0 (all channels)"
yaml stderiv_S3 ""
run; st=$?
check '[ $st -eq 0 ] && [ -s "$ARGLOG" ] && ! grep -q -- " -k " "$ARGLOG"' "unset: no -k (negative control)"
yaml stderiv_S3 "      - {name: recenterTopChannels, value: two, status: Optional}"
run; st=$?
check '[ $st -ne 0 ] && [ ! -e "$ARGLOG" ] && grep -q "non-negative integer" out.log' "a bad value is refused before the engine"
yaml standard "      - {name: recenterTopChannels, value: 2, status: Optional}"
run; st=$?
check '[ $st -eq 0 ] && [ -s "$ARGLOG" ] && ! grep -q -- " -k " "$ARGLOG" && grep -q "not used with method .standard. (stderiv methods only): recenterTopChannels" out.log' "with method standard: not used, said by name, the detection runs without -k"
yaml standard "      - {name: thresholdNoise, value: stderiv, status: Optional}
      - {name: detectArms, value: hybrid, status: Optional}
      - {name: recenterMode, value: raw, status: Optional}
      - {name: recenterHalfWidth, value: 8, status: Optional}
      - {name: recenterTopChannels, value: 2, status: Optional}
      - {name: dedupSamples, value: 3, status: Optional}"
run; st=$?
check '[ $st -eq 0 ] && [ -s "$ARGLOG" ] && ! grep -q -- " -k \| -T \| -U " "$ARGLOG" && grep -q "stderiv methods only): thresholdNoise recenterMode recenterHalfWidth recenterTopChannels detectArms dedupSamples" out.log' "the stderiv options of the template with method standard: all named as not used, none reaches the engine"
yaml standard ""
run; st=$?
check '[ $st -eq 0 ] && ! grep -q "not used with method" out.log' "NEGATIVE CONTROL: method standard with none of them set: no such warning"

echo
[ $fails -eq 0 ] && echo "test_detect_recenter_top: PASS" || echo "test_detect_recenter_top: $fails FAIL"
exit $fails
