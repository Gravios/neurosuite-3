#!/usr/bin/env bash
# ndm_extractspikes --resMethod M: cut at <base>.res.<M>.N (or .res.<M>.N.<stage>
# under --stage) instead of the .res named from the session file's ndm_detectspikes
# method, which may not be the one on disk.
#   1. the session file says 'standard' and only .res.stderiv.N exists: without the
#      flag the run stops (the message names --res-method); with --resMethod stderiv
#      the engine cuts at .res.stderiv.N and --method still names the .spk;
#   2. with --stage: .res.stderiv.N.<stage> is read, or written from --res;
#   3. refusals before any engine call: the named .res missing, a bad token,
#      --resMethod on ndm_detectspikes, with super-sampling;
#   4. --check does not ask for the session-file-named .res under --resMethod;
#   5. negative control: without the flag the session-file-named .res is used.
#
# Run from anywhere:  bash src/ndmanager-plugins/test/test_extract_res_method.sh
set -u
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SCRIPTS="$HERE/../scripts"
TMP="$(mktemp -d)" || exit 1
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/bin" "$TMP/s"
for b in process_extractspikes process_extractspikes_sdiff process_extractspikes_stderiv; do
    cat > "$TMP/bin/$b" <<'ENGINE'
#!/bin/bash
stem="${@: -1}"; groups=0
while [ $# -gt 0 ]; do
    case "$1" in -c) groups=$(echo "$2" | tr ':' '\n' | wc -l); shift 2 ;; *) shift ;; esac
done
for i in $(seq 1 $groups); do
    n=$(( $(wc -c < "$stem.res.$i") / 8 ))
    echo "res.$i $n" >> "$ARGLOG"
    echo "new $n" > "$stem.spk.$i"; : > "$stem.nst.$i"
done
exit 0
ENGINE
done
chmod +x "$TMP/bin/"*
cd "$TMP/s"
export ARGLOG="$TMP/args.log"
fails=0
check() { if eval "$1"; then echo "  ok:   $2"; else echo "  FAIL: $2"; fails=$((fails + 1)); fi; }
cat > s.yaml <<'YAML'
acquisitionSystem: {nBits: 16, nChannels: 8, samplingRate: 20000}
spikeDetection:
  channelGroups:
    - channels: [0, 1]
      nSamples: 32
      peakSampleIndex: 11
programs:
  - name: ndm_detectspikes
    parameters:
      - {name: method, value: standard, status: Optional}
  - name: ndm_extractspikes
    parameters:
      - {name: method, value: standard, status: Optional}
      - {name: dedupSamples, value: -1, status: Optional}
YAML
: > s.fil
mk() { head -c $(( $2 * 8 )) /dev/zero > "$1"; }
mk s.res.stderiv.1 12
mk "$TMP/u.res" 7
run() { rm -f "$ARGLOG"; PATH="$TMP/bin:$SCRIPTS:$PATH" bash "$SCRIPTS/ndm_extractspikes" s "$@" > out.log 2>&1; }
logged() { sort "$ARGLOG" 2>/dev/null | tr '\n' ' '; }

echo "the session file names a .res that is not there:"
run --method standard --group 1; st=$?
check '[ $st -ne 0 ] && [ ! -e "$ARGLOG" ] && grep -q "s.res.standard.1" out.log && grep -q -- "--res-method" out.log' "without the flag: stops, and the message names --res-method"
run --method standard --group 1 --resMethod stderiv; st=$?
check '[ $st -eq 0 ] && [ "$(logged)" = "res.1 12 " ]' "--resMethod stderiv: cut at s.res.stderiv.1 ($(logged))"
check '[ "$(cat s.spk.standard.1)" = "new 12" ] && [ ! -e s.spk.stderiv.1 ]' "the .spk is named by --method (s.spk.standard.1)"
run --method standard --group 1 --resMethod=stderiv --force; st=$?
check '[ $st -eq 0 ] && [ "$(logged)" = "res.1 12 " ]' "--resMethod=stderiv spelling"

echo "with --stage:"
run --resMethod stderiv --stage u --res "$TMP/u.res" --group 1; st=$?
check '[ $st -eq 0 ] && [ "$(logged)" = "res.1 7 " ] && cmp -s "$TMP/u.res" s.res.stderiv.1.u && [ "$(cat s.spk.standard.1.u)" = "new 7" ]' "--res is kept as s.res.stderiv.1.u and cut there"
run --resMethod stderiv --stage u --group 1; st=$?
check '[ $st -eq 0 ] && [ "$(logged)" = "res.1 7 " ]' "--stage alone reads s.res.stderiv.1.u"

echo "refusals:"
run --resMethod sdiff --group 1; st=$?
check '[ $st -ne 0 ] && [ ! -e "$ARGLOG" ] && grep -q "s.res.sdiff.1 does not exist" out.log' "the named .res missing"
run --resMethod "std.x" --group 1; st=$?
check '[ $st -ne 0 ] && [ ! -e "$ARGLOG" ] && grep -q "not a method token" out.log' "a bad token"
rm -f "$ARGLOG"; PATH="$TMP/bin:$SCRIPTS:$PATH" bash "$SCRIPTS/ndm_detectspikes" s --resMethod stderiv > out.log 2>&1; st=$?
check '[ $st -ne 0 ] && [ ! -e "$ARGLOG" ] && grep -q "ndm_extractspikes only" out.log' "on ndm_detectspikes"
run --resMethod stderiv --supersample 4 --group 1; st=$?
check '[ $st -ne 0 ] && [ ! -e "$ARGLOG" ] && grep -q "super-sampled" out.log' "with super-sampling"

echo "--check:"
run --resMethod stderiv --group 1 --check; st=$?
check '[ $st -eq 0 ]' "passes under --resMethod"
run --group 1 --check; st=$?
check '[ $st -ne 0 ] && grep -q "s.res.standard.1" out.log' "negative control: fails without it"

echo "negative control, no --resMethod:"
mk s.res.standard.1 3
run --group 1; st=$?
check '[ $st -eq 0 ] && [ "$(logged)" = "res.1 3 " ]' "the session-file-named s.res.standard.1 is cut ($(logged))"

echo
[ $fails -eq 0 ] && echo "test_extract_res_method: PASS" || echo "test_extract_res_method: $fails FAIL"
exit $fails
