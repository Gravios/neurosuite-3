#!/usr/bin/env bash
# The method aliases in the steps: cmstd (stderiv_S3 + the detection preset),
# bare stderiv (stderiv_C6: the sdiffPairs expressions, refused without them) and
# stderivex (stderiv_C6_D34, a feature space).  Runs the real ndm_detectspikes /
# ndm_extractspikes with stand-in engines that log their arguments.  Negative
# controls: stderiv_S3 gets none of the preset; a node value overrides it.
#
# Run from anywhere:  bash src/ndmanager-plugins/test/test_method_aliases.sh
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
yaml() {   # $1 = method, $2 = sdiffPairs ("" = none), $3 = extra parameter lines
local pairs=""
[ -n "$2" ] && pairs="      sdiffPairs: \"$2\""
cat > s.yaml <<YAML
acquisitionSystem: {nBits: 16, nChannels: 3, samplingRate: 20000}
spikeDetection:
  channelGroups:
    - channels: [0, 1, 2]
      nSamples: 32
      peakSampleIndex: 11
$pairs
programs:
  - name: ndm_detectspikes
    parameters:
      - {name: method, value: $1, status: Optional}
      - {name: thresholdFactor, value: 1.5, status: Mandatory}
      - {name: refractoryPeriod, value: 16, status: Mandatory}
      - {name: peakSearchLength, value: 32, status: Mandatory}
      - {name: start, value: 0, status: Mandatory}
      - {name: duration, value: 1, status: Mandatory}
$3
YAML
}
head -c 600000 /dev/zero > s.fil
detect() { rm -f "$ARGLOG" s.res.*; PATH="$TMP/bin:$SCRIPTS:$PATH" bash "$SCRIPTS/ndm_detectspikes" s "$@" > out.log 2>&1; }
extract() { rm -f "$ARGLOG"; PATH="$TMP/bin:$SCRIPTS:$PATH" bash "$SCRIPTS/ndm_extractspikes" s "$@" > out.log 2>&1; }
has() { grep -q -- "$1" "$ARGLOG"; }
EXPR="c0 - (c1 + c2)/2, c1 - (c0 + c2)/2, c2 - c1"

echo "cmstd: stderiv_S3 with the detection preset"
yaml cmstd "" ""
detect; st=$?
check '[ $st -eq 0 ] && has "process_extractspikes_stderiv .*-d 3"' "runs the stderiv engine at order 3"
check 'has "-T stderiv" && has "-C raw" && has "-W 8" && has "-k 2" && has " -H" && has "-U 3"' \
      "the preset reaches the engine: -T stderiv -C raw -W 8 -k 2 -H -U 3"
check '! has " -P "' "no sdiffPairs pattern (S3)"
check '[ -f s.res.cmstd.1 ]' "writes .res.cmstd.1"
check 'grep -q "Detection preset cmstd" out.log' "the run log lists the preset"

echo "cmstd with node values: the node wins"
yaml cmstd "$EXPR" "      - {name: recenterHalfWidth, value: 5, status: Optional}
      - {name: dedupSamples, value: -1, status: Optional}
      - {name: detectArms, value: stderiv, status: Optional}"
detect; st=$?
check '[ $st -eq 0 ] && has "-W 5" && ! has "-W 8"' "recenterHalfWidth 5 overrides 8"
check '! has " -U " && ! has " -H"' "dedupSamples -1 and detectArms stderiv override theirs"
check 'has "-C raw" && has "-k 2" && has "-T stderiv"' "the rest of the preset stays"
check '! has " -P "' "a session pattern stays unused under cmstd"

echo "negative control: stderiv_S3 has no preset"
yaml stderiv_S3 "" ""
detect; st=$?
check '[ $st -eq 0 ] && has "-d 3" && ! has " -C " && ! has " -W " && ! has " -k " && ! has " -H" && ! has " -T "' \
      "stderiv_S3: none of -C -W -k -H -T"
check 'has "-U 0" && ! grep -q "Detection preset" out.log' "the plain default dedup (-U 0), no preset line"

echo "bare stderiv = stderiv_C6"
yaml stderiv "" ""
detect; st=$?
check '[ $st -ne 0 ] && [ ! -e "$ARGLOG" ] && grep -q "no spike group defines sdiffPairs" out.log' \
      "without sdiffPairs: refused before the engine"
yaml stderiv "$EXPR" ""
detect; st=$?
check '[ $st -eq 0 ] && has " -P " && ! has " -d " && [ -f s.res.stderiv.1 ]' "with expressions: -P, no -d, .res.stderiv.1"
yaml stderiv "0-1+2,1-0+2,2-1" ""
detect; st=$?
check '[ $st -ne 0 ] && [ ! -e "$ARGLOG" ] && grep -q "imply order 5" out.log' \
      "an older-form (order 5) pattern: refused (name it stderiv_C5)"
yaml stderiv_C5 "0-1+2,1-0+2,2-1" ""
detect; st=$?
check '[ $st -eq 0 ] && has " -P "' "the same pattern under stderiv_C5 runs (a written kind wins)"

echo "stderivex and malformed aliases"
yaml stderiv "$EXPR" ""
detect
extract --method stderivex; st=$?
check '[ $st -ne 0 ] && [ ! -e "$ARGLOG" ] && grep -q "names a feature space" out.log && grep -q "method stderiv" out.log' \
      "extracting stderivex is refused, naming its waveform method stderiv"
extract --method stderivex_C5; st=$?
check '[ $st -ne 0 ] && grep -q "stderivex is stderiv_C6_D34" out.log' "stderivex_C5: refused with the alias's meaning"
extract --method cmstd_S2; st=$?
check '[ $st -ne 0 ] && grep -q "cmstd is stderiv_S3" out.log' "cmstd_S2: refused with the alias's meaning"

echo
[ $fails -eq 0 ] && echo "test_method_aliases: PASS" || echo "test_method_aliases: $fails FAIL"
exit $fails
