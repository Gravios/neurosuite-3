#!/usr/bin/env bash
# A list of methods for the steps downstream of detection: "a, b", [a, b] in the
# session file or --method a,b runs the step once per method.
#   1. ndm_method_list: the tokens of every spelling, in order, each once;
#   2. ndm_for_each_method: one token returns it (NDM_ONE_METHOD) and the caller
#      goes on; several run the script once per token with --method TOKEN in
#      front of the original arguments (their own --method dropped, arguments
#      after -- kept), every token even after a failure, and exit with the
#      largest status;
#   3. ndm_extractspikes with a list (stand-in engines): one .spk per method;
#      ndm_detectspikes refuses a list; a list with --resFile is refused;
#   4. every downstream step (ndm_pca, ndm_refeaturize, ndm_reextractspikes,
#      ndm_alignspikes, ndm_klustakwik, ndm_subcluster_unmatched,
#      ndm_decomposecollisions, ndm_applydrift) runs once per method of a
#      session-file list and of a --method list;
#   5. negative control: one method runs the step once, as before.
#
# Run from anywhere:  bash src/ndmanager-plugins/test/test_method_list.sh
set -u
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SCRIPTS="$HERE/../scripts"
TMP="$(mktemp -d)" || exit 1
trap 'rm -rf "$TMP"' EXIT
fails=0
check() { if eval "$1"; then echo "  ok:   $2"; else echo "  FAIL: $2"; fails=$((fails + 1)); fi; }

echo "ndm_method_list:"
l() { ( cd "$TMP" && PATH="$SCRIPTS:$PATH" bash -c 'source ndm_functions >/dev/null 2>&1; ndm_method_list "$1" | tr "\n" " "' _ "$1" ); }
check '[ "$(l "standard")" = "standard " ]' "one token"
check '[ "$(l "standard, stderiv_C5")" = "standard stderiv_C5 " ]' "'standard, stderiv_C5'"
check '[ "$(l "['"'"'standard'"'"', '"'"'stderiv_C5'"'"']")" = "standard stderiv_C5 " ]' "a YAML list as the reader prints it"
check '[ "$(l "a,b a")" = "a b " ]' "a repeat is dropped"

echo "ndm_for_each_method:"
cat > "$TMP/stub" <<'STUB'
#!/bin/bash
echo "$*" >> "$TMP/stub.log"
case "$2" in bad) exit 3 ;; worse) exit 5 ;; esac
exit 0
STUB
fem() { ( cd "$TMP" && PATH="$SCRIPTS:$PATH" bash -c 'source ndm_functions >/dev/null 2>&1; v="$1"; shift; ndm_for_each_method "$v" "$TMP/stub" "$@"; echo "ONE=$NDM_ONE_METHOD"' _ "$@" ); }
export TMP
rm -f "$TMP/stub.log"; out=$(fem "standard" s 8 --method x 2>&1); st=$?
check '[ $st -eq 0 ] && echo "$out" | grep -q "ONE=standard" && [ ! -e "$TMP/stub.log" ]' "one token: returned, the script is not re-run"
rm -f "$TMP/stub.log"; out=$(fem "a, b" s 8 --method a,b --x -- --method keep 2>&1); st=$?
check '[ $st -eq 0 ] && ! echo "$out" | grep -q "ONE=" && [ "$(cat "$TMP/stub.log")" = "--method a s 8 --x -- --method keep
--method b s 8 --x -- --method keep" ]' "two tokens: one run each, --method in front, the old one dropped, after -- kept"
rm -f "$TMP/stub.log"; fem "bad, ok, worse" s >/dev/null 2>&1; st=$?
check '[ $st -eq 5 ] && [ $(wc -l < "$TMP/stub.log") -eq 3 ]' "every token runs after a failure; exit = the largest status ($st)"

echo "ndm_extractspikes / ndm_detectspikes:"
mkdir -p "$TMP/bin" "$TMP/s"
cat > "$TMP/bin/process_extractspikes" <<'ENGINE'
#!/bin/bash
stem="${@: -1}"; groups=0
while [ $# -gt 0 ]; do case "$1" in -c) groups=$(echo "$2" | tr ':' '\n' | wc -l); shift 2 ;; *) shift ;; esac; done
for i in $(seq 1 $groups); do echo spk > "$stem.spk.$i"; : > "$stem.nst.$i"; done
ENGINE
for b in process_extractspikes_sdiff process_extractspikes_stderiv; do cp "$TMP/bin/process_extractspikes" "$TMP/bin/$b"; done
chmod +x "$TMP/bin/"*
cd "$TMP/s"
yaml() {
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
      - {name: method, value: standard, status: Optional}
  - name: ndm_extractspikes
    parameters:
      - {name: method, value: $1, status: Optional}
      - {name: dedupSamples, value: -1, status: Optional}
$(for p in ndm_pca ndm_refeaturize ndm_reextractspikes ndm_alignspikes ndm_klustakwik ndm_subcluster_unmatched ndm_decomposecollisions ndm_applydrift; do printf '  - name: %s\n    parameters:\n      - {name: method, value: %s, status: Optional}\n' $p "$1"; done)
YAML
}
yaml "[standard, stderiv_S1]"
: > s.fil; head -c 16 /dev/zero > s.res.standard.1
x() { PATH="$TMP/bin:$SCRIPTS:$PATH" bash "$SCRIPTS/$1" s "${@:2}" > out.log 2>&1; }
x ndm_extractspikes; st=$?
check '[ $st -eq 0 ] && [ -f s.spk.standard.1 ] && [ -f s.spk.stderiv_S1.1 ]' "a session-file list: s.spk.standard.1 and s.spk.stderiv_S1.1"
rm -f s.spk.*; yaml standard
x ndm_extractspikes --method stderiv_S1,standard --force; st=$?
check '[ $st -eq 0 ] && [ -f s.spk.standard.1 ] && [ -f s.spk.stderiv_S1.1 ]' "--method stderiv_S1,standard: both"
rm -f s.spk.*
x ndm_extractspikes --force; st=$?
check '[ $st -eq 0 ] && [ -f s.spk.standard.1 ] && [ "$(ls s.spk.* | wc -l)" -eq 1 ]' "one method: one .spk (negative control)"
x ndm_detectspikes --method standard,stderiv_S1; st=$?
check '[ $st -ne 0 ] && grep -q "takes one method" out.log' "ndm_detectspikes refuses a list"
x ndm_extractspikes --method standard,stderiv_S1 --resFile s.res.standard.1; st=$?
check '[ $st -ne 0 ] && grep -q "not taken with --res-file" out.log' "a list with --resFile is refused"

echo "downstream steps (each fails here for want of inputs; what counts is one run per method):"
runs() { grep -c "^$1 --method \|header-$1" "$TMP/calls.log" 2>/dev/null; }
for p in ndm_pca ndm_refeaturize ndm_reextractspikes ndm_alignspikes ndm_klustakwik ndm_subcluster_unmatched ndm_decomposecollisions ndm_applydrift; do
    yaml '"standard, stderiv_S1"'
    x $p
    n=$(grep -c -- "$p --method .*exit status\|methods standard stderiv_S1 -- one run each" out.log)
    check 'grep -q "methods standard stderiv_S1 -- one run each" out.log && ! grep -q "method .standard, stderiv_S1. is not\|unknown method\|is not a method" out.log' "$p: a session-file list is split, one run per method"
    yaml standard
    x $p --method standard,stderiv_S1
    check 'grep -q "methods standard stderiv_S1 -- one run each" out.log' "$p: a --method list is split too"
    x $p --method standard
    check '! grep -q "one run each" out.log' "$p: one method is not (negative control)"
done

echo
[ $fails -eq 0 ] && echo "test_method_list: PASS" || echo "test_method_list: $fails FAIL"
exit $fails
