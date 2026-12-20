#!/usr/bin/env bash
# process_spikegrouper refuses a channel it cannot read in the session file.  It
# used to drop it without a word, leaving the group a channel short and every
# later channel position off by one.  Both readers are checked: the spike
# groups (spikeDetection, "- 3") and the anatomical groups ("- id: 3").
# A number must be the whole entry ("1x" is not 1).  NEGATIVE CONTROLS: the same
# file with numbers, and with numbers followed by a # comment, gets past them.
#
# Run from anywhere:  bash src/ndmanager-plugins/test/test_spikegrouper_bad_channel.sh
# (PROCESS_SPIKEGROUPER_BIN = the binary; ctest sets it, else the one on PATH)
set -u
BIN="${PROCESS_SPIKEGROUPER_BIN:-$(command -v process_spikegrouper || true)}"
if [ -z "$BIN" ] || [ ! -x "$BIN" ]; then echo "SKIPPED: no process_spikegrouper (build it or set PROCESS_SPIKEGROUPER_BIN)"; exit 0; fi
TMP="$(mktemp -d)" || exit 1
trap 'rm -rf "$TMP"' EXIT
head -c 64000 /dev/zero > "$TMP/s.fil"
yaml() {   # $1 = the second spike-group channel, $2 = the second anatomical channel
cat > "$TMP/s.yaml" <<YAML
anatomicalDescription:
  channelGroups:
    - channels:
        - id: 0
        - id: $2
spikeDetection:
  channelGroups:
    - channels:
        - 0
        - $1
      nSamples: 32
      peakSampleIndex: 16
YAML
}
fails=0
check() { if eval "$1"; then echo "  ok:   $2"; else echo "  FAIL: $2"; fails=$((fails + 1)); fi; }
run() { cp "$TMP/s.yaml" "$TMP/s.yaml.orig"; timeout 120 "$BIN" --fil "$TMP/s.fil" --yaml "$TMP/s.yaml" --nchannels 2 --sampling-rate 20000 --cpu > "$TMP/out.log" 2>&1; }
yaml "1x" 1; run; st=$?
check '[ $st -eq 1 ] && grep -q "spike group channel .*1x.* is not a channel number" "$TMP/out.log" && cmp -s "$TMP/s.yaml" "$TMP/s.yaml.orig"' \
      "a spike-group channel '1x': refused, the file untouched"
yaml 1 "one"; run; st=$?
check '[ $st -eq 1 ] && grep -q "anatomical group channel .*one.* is not a channel number" "$TMP/out.log"' "an anatomical channel 'one': refused"
yaml 1 1; run; st=$?
check '! grep -q "is not a channel number" "$TMP/out.log" && ! grep -q "no .* groups found" "$TMP/out.log"' \
      "NEGATIVE CONTROL: numbers get past both readers"
yaml "1   # ref" "1 # tip"; run; st=$?
check '! grep -q "is not a channel number" "$TMP/out.log"' "NEGATIVE CONTROL: a number with a trailing comment is read"
echo
[ $fails -eq 0 ] && echo "test_spikegrouper_bad_channel: PASS" || echo "test_spikegrouper_bad_channel: $fails FAIL"
exit $fails
