#!/usr/bin/env bash
# ndm_extractspikes --stage TAG [--res FILE]: waveforms cut at a STAGE's spike times
# (another set of rows for a group, e.g. the union of two sorts) instead of the
# shared .res.
#   1. --res FILE --stage T --group N copies FILE to the stage's .res (the shared
#      .res's name + .T), hands it to the engine, and writes .spk/.nst.<method>.N.T;
#      the shared .res and .spk are untouched; the shared .res need not exist;
#   2. --stage T alone uses an existing stage .res, for every group that has one;
#      a missing one is an error naming the expected file;
#   3. a stage .res that differs from --res is replaced only with --force;
#   4. refusals before any engine call: --res without --stage, --res with no or
#      two groups, a missing or mis-sized --res, a bad tag, --stage on detection,
#      --stage with --supersample;
#   5. the post-extraction filter is not run on a stage;
#   6. negative control: without --stage the shared .res is used, as before.
# Runs the real ndm_extractspikes with stand-in engines that log the .res they get.
#
# Run from anywhere:  bash src/ndmanager-plugins/test/test_extract_stage.sh
set -u
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SCRIPTS="$HERE/../scripts"
TMP="$(mktemp -d)" || exit 1
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/bin" "$TMP/s"
for b in process_extractspikes process_extractspikes_sdiff process_extractspikes_stderiv; do
    cat > "$TMP/bin/$b" <<'ENGINE'
#!/bin/bash
# stand-in: log each group's .res (spike count, first time), write .spk/.nst with that count
stem="${@: -1}"; groups=0
while [ $# -gt 0 ]; do
    case "$1" in -c) groups=$(echo "$2" | tr ':' '\n' | wc -l); shift 2 ;; *) shift ;; esac
done
for i in $(seq 1 $groups); do
    n=$(( $(wc -c < "$stem.res.$i") / 8 ))
    echo "res.$i $n $(od -An -t d8 -N 8 "$stem.res.$i" | tr -d ' ')" >> "$ARGLOG"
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

yaml() {   # $1 = dedupSamples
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
mkres() { python3 -c "import sys,numpy as np; np.arange($2, $2 + $3, dtype='<i8').tofile('$1')"; }   # file, first, count
mkres s.res.standard.1 1000 10; mkres s.res.standard.2 2000 20
echo old > s.spk.standard.1; echo old > s.spk.standard.2
mkres "$TMP/union.res" 500 37
cp s.res.standard.1 "$TMP/shared1.res"

run() { rm -f "$ARGLOG"; PATH="$TMP/bin:$SCRIPTS:$PATH" bash "$SCRIPTS/ndm_extractspikes" s "$@" > out.log 2>&1; }
logged() { sort "$ARGLOG" 2>/dev/null | tr '\n' ' '; }

echo "--res FILE --stage T --group N:"
run --stage union --res "$TMP/union.res" --group 1; st=$?
check '[ $st -eq 0 ] && [ "$(logged)" = "res.1 37 500 " ]' "the engine cuts at the given times ($(logged))"
check 'cmp -s "$TMP/union.res" s.res.standard.1.union' "they are kept as the stage's .res, s.res.standard.1.union"
check '[ "$(cat s.spk.standard.1.union)" = "new 37" ] && [ "$(cat s.nst.standard.1.union)" = "nst 37" ]' "the waveforms are the stage's: s.spk/.nst.standard.1.union"
check '[ "$(cat s.spk.standard.1)" = old ] && cmp -s s.res.standard.1 "$TMP/shared1.res"' "the shared .spk and .res are untouched"
check '[ ! -e s.spk.standard.2.union ]' "no other group is touched"
check 'grep -q "stage .union." out.log' "the run says it cuts at a stage's times"
mv s.res.standard.1 "$TMP/hold.res"; rm -f s.res.standard.1.union s.spk.standard.1.union
run --stage union --res "$TMP/union.res" -g 1; st=$?
check '[ $st -eq 0 ] && [ "$(logged)" = "res.1 37 500 " ] && [ -f s.res.standard.1.union ]' "the shared .res need not exist (named after it all the same)"
mv "$TMP/hold.res" s.res.standard.1

echo "--stage T alone:"
mkres s.res.standard.2.union 3000 5
run --stage union --force; st=$?
check '[ $st -eq 0 ] && [ "$(logged)" = "res.1 37 500 res.2 5 3000 " ]' "every group's stage .res is used ($(logged))"
check '[ "$(cat s.spk.standard.2.union)" = "new 5" ] && [ "$(cat s.spk.standard.2)" = old ]' "group 2's stage .spk written, its shared .spk kept"
run --stage union; st=$?
check '[ $st -eq 0 ] && [ ! -e "$ARGLOG" ] && grep -q "nothing to do" out.log' "without --force a stage whose .spk exist is not redone"
run --stage other --group 2; st=$?
check '[ $st -ne 0 ] && [ ! -e "$ARGLOG" ] && grep -q "s.res.standard.2.other" out.log' "a stage with no .res: error naming the expected file"

echo "a stage .res that differs from --res:"
mkres "$TMP/union2.res" 700 9
run --stage union --res "$TMP/union2.res" --group 1; st=$?
check '[ $st -ne 0 ] && [ ! -e "$ARGLOG" ] && cmp -s "$TMP/union.res" s.res.standard.1.union && grep -q -- "--force replaces it" out.log' "refused without --force, the stage .res kept"
run --stage union --res "$TMP/union2.res" --group 1 --force; st=$?
check '[ $st -eq 0 ] && [ "$(logged)" = "res.1 9 700 " ] && cmp -s "$TMP/union2.res" s.res.standard.1.union' "--force replaces it and re-cuts"
run --stage union --res "$TMP/union2.res" --group 1; st=$?
check '[ $st -eq 0 ] && [ "$(logged)" = "res.1 9 700 " ]' "the same file again: no refusal"

echo "refusals:"
run --res "$TMP/union.res" --group 1; st=$?
check '[ $st -ne 0 ] && [ ! -e "$ARGLOG" ] && grep -q "needs --stage" out.log' "--res without --stage"
run --stage u --res "$TMP/union.res"; st=$?
check '[ $st -ne 0 ] && [ ! -e "$ARGLOG" ] && grep -q "one group" out.log' "--res without --group"
run --stage u --res "$TMP/union.res" --group 1,2; st=$?
check '[ $st -ne 0 ] && [ ! -e "$ARGLOG" ] && grep -q "one group" out.log' "--res with two groups"
run --stage u --res "$TMP/none.res" --group 1; st=$?
check '[ $st -ne 0 ] && [ ! -e "$ARGLOG" ] && grep -q "does not exist" out.log' "a missing --res"
head -c 12 /dev/zero > "$TMP/odd.res"
run --stage u --res "$TMP/odd.res" --group 1; st=$?
check '[ $st -ne 0 ] && [ ! -e "$ARGLOG" ] && grep -q "not a .res" out.log' "a --res whose size is not a multiple of 8"
for bad in a.b 1x "a/b" ""; do
    run --stage "$bad" --group 1; st=$?
    check '[ $st -ne 0 ] && [ ! -e "$ARGLOG" ]' "tag '$bad' refused"
done
rm -f "$ARGLOG"; PATH="$TMP/bin:$SCRIPTS:$PATH" bash "$SCRIPTS/ndm_detectspikes" s --stage u > out.log 2>&1; st=$?
check '[ $st -ne 0 ] && [ ! -e "$ARGLOG" ] && grep -q "ndm_extractspikes only" out.log' "--stage on ndm_detectspikes"
run --stage union --supersample 4 --group 1; st=$?
check '[ $st -ne 0 ] && [ ! -e "$ARGLOG" ] && grep -q "super-sampled" out.log' "--stage with --supersample"
run --allMethods --stage union; st=$?
check '[ $st -ne 0 ] && [ ! -e "$ARGLOG" ]' "--stage with --allMethods"

echo "the post-extraction filter:"
yaml 0
cp s.res.standard.1.union "$TMP/before.res"
run --stage union --group 1; st=$?
check '[ $st -eq 0 ] && grep -q "Post-extraction filter.*not run" out.log && cmp -s "$TMP/before.res" s.res.standard.1.union' "not run on a stage; its .res is kept as given"
yaml -1

echo "--check:"
mv s.res.standard.1 "$TMP/hold.res"
run --stage union --group 1 --check; st=$?
check '[ $st -eq 0 ] && [ ! -e "$ARGLOG" ]' "with --stage the missing shared .res is not an error"
run --group 1 --check; st=$?
check '[ $st -ne 0 ] && grep -q "s.res.standard.1" out.log' "negative control: without --stage it is"
mv "$TMP/hold.res" s.res.standard.1

echo "negative control, no --stage:"
run --group 1; st=$?
check '[ $st -eq 0 ] && [ "$(logged)" = "res.1 10 1000 " ] && [ "$(cat s.spk.standard.1)" = "new 10" ]' "the shared .res is cut and the shared .spk written ($(logged))"

echo
[ $fails -eq 0 ] && echo "test_extract_stage: PASS" || echo "test_extract_stage: $fails FAIL"
exit $fails
