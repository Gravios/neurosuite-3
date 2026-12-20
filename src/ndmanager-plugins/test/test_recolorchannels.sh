#!/usr/bin/env bash
# ndm_recolorchannels edits the colors of a session YAML in place (it edited XML files only).
#
#   * -c 0-1,ff0000 -c 3,00FF00: color, anatomyColor and spikeColor of channels 0, 1 and 3 change
#     (block and flow entries alike), and NOTHING ELSE in the file -- comments, order, quoting of
#     the other values (a byte comparison with the expected text);
#   * SESSION alone finds SESSION.yaml;
#   * a channel without a color entry: a warning, the rest applied;
#   * NEGATIVE CONTROLS: SESSION.xml is refused with "ndm xml2yaml" and left as it was; a bad -c
#     (no color, a 5-digit color, LAST < FIRST) exits 1 and changes nothing; a YAML without the
#     colors list exits 1 and changes nothing.
set -u
SCRIPTS="$(cd "$(dirname "$0")/../scripts" && pwd)"
TMP=$(mktemp -d) || exit 1
trap 'rm -rf "$TMP"' EXIT
cd "$TMP"
fails=0
check() { if [ "$1" = 0 ]; then echo "  ok:   $2"; else echo "  FAIL: $2"; echo "$3" | tail -8 | sed 's/^/        /'; fails=$((fails+1)); fi; }
run() { PATH="$SCRIPTS:$PATH" bash "$SCRIPTS/ndm_recolorchannels" "$@" 2>&1; }

cat > s.yaml <<'EOF'
# the session
acquisitionSystem: {nChannels: 4}
neuroscope:
  channels:
    colors:
      - channel: 0          # first
        color: "#46b648"
        anatomyColor: "#46b648"
        spikeColor: '#46b648'
      - channel: 1
        color: "#46b648"
        anatomyColor: "#46b648"
        spikeColor: "#46b648"
      - {channel: 2, color: "#0000aa", anatomyColor: "#0000aa", spikeColor: "#0000aa"}
      - {channel: 3, color: "#0000aa", anatomyColor: "#0000aa", spikeColor: "#0000aa"}
programs: []
EOF
sed -e '7,9s/#46b648/#ff0000/; 9s/'"'"'#ff0000'"'"'/"#ff0000"/' -e '11,13s/#46b648/#ff0000/' \
    -e '15s/#0000aa/#00ff00/g' s.yaml > want.yaml
cp s.yaml orig.yaml
out=$(run -c 0-1,ff0000 -c 3,00FF00 s)
cmp -s s.yaml want.yaml
check $? "channels 0, 1, 3 recoloured (block and flow), nothing else changed; SESSION alone finds SESSION.yaml" "$out
$(diff want.yaml s.yaml)"

cp orig.yaml s.yaml
out=$(run -c 7,123456 -c 2,abcdef s.yaml); rc=$?
[ $rc = 0 ] && echo "$out" | grep -q "no colour entry for channel(s) 7" && grep -q '{channel: 2, color: "#abcdef", anatomyColor: "#abcdef", spikeColor: "#abcdef"}' s.yaml
check $? "a channel without an entry: warned, the others applied" "$out"

# NEGATIVE CONTROLS
cp orig.yaml s.yaml
echo '<parameters/>' > x.xml
out=$(run -c 0,ff0000 x.xml); rc=$?
[ $rc = 1 ] && echo "$out" | grep -q "ndm xml2yaml x.xml" && [ "$(cat x.xml)" = "<parameters/>" ]
check $? "NEGATIVE CONTROL: an XML file is refused, naming ndm xml2yaml, and not changed" "$out"
for bad in "0-3" "0-3,ff000" "3-1,ff0000"; do
    out=$(run -c "$bad" s.yaml); rc=$?
    [ $rc = 1 ] && cmp -s s.yaml orig.yaml
    check $? "NEGATIVE CONTROL: -c $bad: exit 1, file unchanged" "$out"
done
printf 'acquisitionSystem: {nChannels: 4}\n' > n.yaml; cp n.yaml n0.yaml
out=$(run -c 0,ff0000 n.yaml); rc=$?
[ $rc = 1 ] && echo "$out" | grep -q "no neuroscope: channels: colors:" && cmp -s n.yaml n0.yaml
check $? "NEGATIVE CONTROL: no colours list: exit 1, file unchanged" "$out"

[ $fails = 0 ] && echo PASSED || { echo "FAILED ($fails)"; exit 1; }
