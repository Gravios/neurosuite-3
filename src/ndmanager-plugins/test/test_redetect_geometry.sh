#!/usr/bin/env bash
# ndm_redetectspikes cuts each spike group with its own window: groups of equal
# (nSamples, peakSampleIndex) run in one process_extractspikes call, each call
# with its groups' channels and thresholds, and each group's files are renamed to
# that group.  It ran every group with group 1's -w / -p.  Stand-in engines log
# their arguments; the stand-in extractor writes, per group it was given, a .spk
# naming its call and the channels it got, which the stand-in merger records.
# NEGATIVE CONTROL: groups of one geometry run in one call, as before.
#
# Run from anywhere:  bash src/ndmanager-plugins/test/test_redetect_geometry.sh
set -u
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SCRIPTS="$HERE/../scripts"
TMP="$(mktemp -d)" || exit 1
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/bin" "$TMP/s"
cat > "$TMP/bin/process_medianfilter" <<'ENGINE'
#!/bin/bash
cp "${@: -2:1}" "${@: -1}"
ENGINE
cat > "$TMP/bin/process_medianthreshold" <<'ENGINE'
#!/bin/bash
# one threshold per channel, groups separated by ':' -- 10 x the group's number
cat > /dev/null
while [ $# -gt 0 ]; do case "$1" in -c) c=$2; shift 2 ;; *) shift ;; esac; done
out= ; g=0
IFS=':' read -r -a grps <<< "$c"
for x in "${grps[@]}"; do g=$((g + 1)); IFS=',' read -r -a ch <<< "$x"
	v= ; for _ in "${ch[@]}"; do v="$v,$((10 * g))"; done; out="$out:${v#,}"; done
echo "${out#:}"
ENGINE
cat > "$TMP/bin/process_extractspikes" <<'ENGINE'
#!/bin/bash
echo "process_extractspikes $*" >> "$ARGLOG"
stem="${@: -1}"; args="$*"
while [ $# -gt 0 ]; do case "$1" in -c) c=$2; shift 2 ;; -w) w=$2; shift 2 ;; *) shift ;; esac; done
IFS=':' read -r -a grps <<< "$c"; i=0
for x in "${grps[@]}"; do i=$((i + 1)); : > "$stem.res.$i"; echo "w=$w ch=$x" > "$stem.spk.$i"; done
ENGINE
cat > "$TMP/bin/process_mergespikes" <<'ENGINE'
#!/bin/bash
for spec in "$@"; do IFS=':' read -r base clean grp ns nch <<< "$spec"
	echo "group $grp ns=$ns: $(cat "$clean.spk.$grp")" >> "$MERGELOG"; done
exit 2
ENGINE
chmod +x "$TMP/bin/"*
export ARGLOG="$TMP/args.log" MERGELOG="$TMP/merge.log"
fails=0
check() { if eval "$1"; then echo "  ok:   $2"; else echo "  FAIL: $2"; fails=$((fails + 1)); fi; }
yaml() {   # $1 $2 $3 = "nSamples peakSampleIndex" of groups 1-3
set -- $1 $2 $3
cat > "$TMP/s/s.yaml" <<YAML
acquisitionSystem: {nBits: 16, nChannels: 6, samplingRate: 20000}
spikeDetection:
  channelGroups:
    - {channels: [0, 1], nSamples: $1, peakSampleIndex: $2}
    - {channels: [2, 3], nSamples: $3, peakSampleIndex: $4}
    - {channels: [4, 5], nSamples: $5, peakSampleIndex: $6}
programs:
  - name: ndm_hipass
    parameters:
      - {name: windowHalfLength, value: 10, status: Optional}
  - name: ndm_detectspikes
    parameters:
      - {name: thresholdFactor, value: 2, status: Mandatory}
      - {name: refractoryPeriod, value: 16, status: Mandatory}
      - {name: peakSearchLength, value: 32, status: Mandatory}
      - {name: start, value: 0, status: Mandatory}
      - {name: duration, value: 1, status: Mandatory}
YAML
}
run() { rm -f "$ARGLOG" "$MERGELOG"; head -c 480000 /dev/zero > "$TMP/s/s-spkclean.dat"
        ( cd "$TMP/s" && PATH="$TMP/bin:$SCRIPTS:$PATH" bash "$SCRIPTS/ndm_redetectspikes" s.yaml > out.log 2>&1 ); }

echo "groups 1 and 3 share a window, group 2 has its own"
yaml "32 16" "40 20" "32 16"
run; st=$?
check '[ $st -eq 0 ] && [ $(wc -l < "$ARGLOG") -eq 2 ]' "two calls, one per geometry"
check 'grep -q -- "-c 0,1:4,5 -w 32 -p 16 -t 20.000000,20.000000:60.000000,60.000000 " "$ARGLOG"' \
      "groups 1 and 3: their channels, window 32/16, their thresholds"
check 'grep -q -- "-c 2,3 -w 40 -p 20 -t 40.000000,40.000000 " "$ARGLOG"' "group 2: its channels, window 40/20, its thresholds"
check 'grep -qx "group 1 ns=32: w=32 ch=0,1" "$MERGELOG" && grep -qx "group 2 ns=40: w=40 ch=2,3" "$MERGELOG" && grep -qx "group 3 ns=32: w=32 ch=4,5" "$MERGELOG"' \
      "each group merges the files cut for it"
check 'grep -q "once per geometry" "$TMP/s/out.log"' "the run log says why"
check '! ls "$TMP"/s/s-spkclean-tmp* > /dev/null 2>&1' "no temporary files left"

echo "NEGATIVE CONTROL: one geometry"
yaml "32 16" "32 16" "32 16"
run; st=$?
check '[ $st -eq 0 ] && [ $(wc -l < "$ARGLOG") -eq 1 ] && grep -q -- "-c 0,1:2,3:4,5 -w 32 -p 16 " "$ARGLOG"' "one call with every group"
check '[ $(wc -l < "$MERGELOG") -eq 3 ] && ! grep -q "once per geometry" "$TMP/s/out.log"' "every group merged, no geometry note"

echo
[ $fails -eq 0 ] && echo "test_redetect_geometry: PASS" || echo "test_redetect_geometry: $fails FAIL"
exit $fails
