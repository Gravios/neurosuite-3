#!/usr/bin/env bash
# ndm_extractspikes --resFile FILE: cut at the times in FILE as they are, wherever it
# is and whatever it is called, and write the waveforms beside it.
#   1. a name <base>.res[.<token>].<group>[.<tag>] gives the group and the output
#      <base>.spk.<method>.<group>[.<tag>] (+ .nst) in FILE's directory; the
#      session's own .res and .spk are not read or touched (they need not exist);
#   2. any other name needs --group N and gets <FILE>.spk.<method>;
#   3. refusals before any engine call: a missing or mis-sized file, --group
#      disagreeing with the name, an unnamed group without --group, together with
#      --stage / --res / --resMethod, on ndm_detectspikes, with super-sampling;
#   4. the post-extraction filter is not run;
#   5. negative control: without the flag the session's .res is cut.
#
# Run from anywhere:  bash src/ndmanager-plugins/test/test_extract_res_file.sh
set -u
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SCRIPTS="$HERE/../scripts"
TMP="$(mktemp -d)" || exit 1
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/bin" "$TMP/s" "$TMP/elsewhere"
for b in process_extractspikes process_extractspikes_sdiff process_extractspikes_stderiv; do
    cat > "$TMP/bin/$b" <<'ENGINE'
#!/bin/bash
stem="${@: -1}"; groups=0; chans=
while [ $# -gt 0 ]; do
    case "$1" in -c) chans="$2"; groups=$(echo "$2" | tr ':' '\n' | wc -l); shift 2 ;; *) shift ;; esac
done
for i in $(seq 1 $groups); do
    n=$(( $(wc -c < "$stem.res.$i") / 8 ))
    echo "res.$i $n $chans" >> "$ARGLOG"
    echo "new $n" > "$stem.spk.$i"; echo "nst $n" > "$stem.nst.$i"
done
exit 0
ENGINE
done
chmod +x "$TMP/bin/"*
cd "$TMP/s"
export ARGLOG="$TMP/args.log"
fails=0
check() { if eval "$1"; then echo "  ok:   $2"; else echo "  FAIL: $2"; fails=$((fails + 1)); fi; }
yaml() {
cat > s.yaml <<YAML
acquisitionSystem: {nBits: 16, nChannels: 8, samplingRate: 20000}
spikeDetection:
  channelGroups:
    - channels: [0, 1]
      nSamples: 32
      peakSampleIndex: 11
    - channels: [2, 3]
      nSamples: 32
      peakSampleIndex: 11
programs:
  - name: ndm_detectspikes
    parameters:
      - {name: method, value: standard, status: Optional}
  - name: ndm_extractspikes
    parameters:
      - {name: method, value: standard, status: Optional}
      - {name: dedupSamples, value: $1, status: Optional}
YAML
}
yaml -1
: > s.fil
mk() { head -c $(( $2 * 8 )) /dev/zero > "$1"; }
E="$TMP/elsewhere"
mk "$E/old.res.composite.2" 11; mk "$E/old.res.composite.2.x" 6; mk "$E/times.bin" 4
run() { rm -f "$ARGLOG"; PATH="$TMP/bin:$SCRIPTS:$PATH" bash "$SCRIPTS/ndm_extractspikes" s "$@" > out.log 2>&1; }
logged() { sort "$ARGLOG" 2>/dev/null | tr '\n' ' '; }

echo "a .res named <base>.res.<token>.<group>[.<tag>]:"
run --resFile "$E/old.res.composite.2"; st=$?
check '[ $st -eq 0 ] && [ "$(logged)" = "res.1 11 2,3 " ]' "cut at its times, with group 2's channels, though the session has no .res ($(logged))"
check '[ "$(cat "$E/old.spk.standard.2")" = "new 11" ] && [ "$(cat "$E/old.nst.standard.2")" = "nst 11" ]' "written beside it: old.spk/.nst.standard.2"
check '[ ! -e s.spk.standard.2 ] && [ ! -e s.res.standard.2 ]' "nothing written in the session"
run --res-file "$E/old.res.composite.2.x" --method stderiv_S1 --group 2; st=$?   # the kebab-case spelling (--resFile above: the old one)
check '[ $st -eq 0 ] && [ "$(logged)" = "res.1 6 2,3 " ] && [ "$(cat "$E/old.spk.stderiv_S1.2.x")" = "new 6" ]' "a tag is kept, --method names the output (old.spk.stderiv_S1.2.x)"

echo "any other name:"
run --resFile "$E/times.bin" --group 1; st=$?
check '[ $st -eq 0 ] && [ "$(logged)" = "res.1 4 0,1 " ] && [ "$(cat "$E/times.bin.spk.standard")" = "new 4" ]' "with --group: written as times.bin.spk.standard"
run --resFile "$E/times.bin"; st=$?
check '[ $st -ne 0 ] && [ ! -e "$ARGLOG" ] && grep -q -- "--group N" out.log' "without --group: refused"

echo "refusals:"
run --resFile "$E/none.res.2"; st=$?
check '[ $st -ne 0 ] && [ ! -e "$ARGLOG" ] && grep -q "does not exist" out.log' "a missing file"
head -c 12 /dev/zero > "$E/odd.res.2"
run --resFile "$E/odd.res.2"; st=$?
check '[ $st -ne 0 ] && [ ! -e "$ARGLOG" ] && grep -q "not a .res" out.log' "a size not a multiple of 8"
run --resFile "$E/old.res.composite.2" --group 1; st=$?
check '[ $st -ne 0 ] && [ ! -e "$ARGLOG" ] && grep -q "group 2" out.log' "--group disagreeing with the name"
for f in "--stage u" "--resMethod standard" "--res $E/times.bin"; do
    run --resFile "$E/old.res.composite.2" $f; st=$?
    check '[ $st -ne 0 ] && [ ! -e "$ARGLOG" ]' "with $f"
done
rm -f "$ARGLOG"; PATH="$TMP/bin:$SCRIPTS:$PATH" bash "$SCRIPTS/ndm_detectspikes" s --resFile "$E/old.res.composite.2" > out.log 2>&1; st=$?
check '[ $st -ne 0 ] && [ ! -e "$ARGLOG" ]' "on ndm_detectspikes"
run --resFile "$E/old.res.composite.2" --supersample 4; st=$?
check '[ $st -ne 0 ] && [ ! -e "$ARGLOG" ] && grep -q "super-sampled" out.log' "with super-sampling"

echo "the post-extraction filter:"
yaml 0
cp "$E/old.res.composite.2" "$TMP/before"
run --resFile "$E/old.res.composite.2"; st=$?
check '[ $st -eq 0 ] && grep -q "not run" out.log && cmp -s "$TMP/before" "$E/old.res.composite.2"' "not run; the file is unchanged"
yaml -1

echo "negative control, no --resFile:"
mk s.res.standard.1 3
run --group 1; st=$?
check '[ $st -eq 0 ] && [ "$(logged)" = "res.1 3 0,1 " ] && [ "$(cat s.spk.standard.1)" = "new 3" ]' "the session's .res is cut ($(logged))"

echo
[ $fails -eq 0 ] && echo "test_extract_res_file: PASS" || echo "test_extract_res_file: $fails FAIL"
exit $fails
