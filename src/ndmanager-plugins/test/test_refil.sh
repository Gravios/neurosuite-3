#!/usr/bin/env bash
# ndm_lineage refil: a .fil the strip retired is made again with the settings
# it was made with (BASE.fil.params, written by ndm_hipass), from a replayed
# .dat that is removed again afterwards.  Runs the real ndm_hipass and
# ndm_lineage with a stand-in filter that writes its arguments into the .fil.
#
# NEGATIVE CONTROLS: without .fil.params the session's settings are used (and
# said); a failing filter leaves no replayed .dat behind.
#
# Run from anywhere:  bash src/ndmanager-plugins/test/test_refil.sh
set -u
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SCRIPTS="$(cd "$HERE/../scripts" && pwd)"
TMP="$(mktemp -d)" || exit 1
trap 'rm -rf "$TMP"' EXIT
python3 -c 'import yaml' 2>/dev/null || { echo "test_refil: SKIP (PyYAML not installed)"; exit 0; }
mkdir -p "$TMP/bin" "$TMP/s"
cat > "$TMP/bin/process_butterworth" <<'B'
#!/bin/bash
[ -n "${FAIL_FILTER:-}" ] && exit 1
out="${@: -1}"
echo "$*" > "$out"
B
chmod +x "$TMP/bin/"*
export PATH="$TMP/bin:$SCRIPTS:$PATH"
unset NDM_NODE NDM_NODE_PARAMS NDM_UPSTREAM_PARAMS NDM_ROUND
cd "$TMP/s"
cat > s.yaml <<'Y'
acquisitionSystem: {nChannels: 4, samplingRate: 20000, nBits: 16}
Y
head -c 4000 /dev/urandom > s.dat
cp s.dat s-e.dat
ndm_lineage record s-e --parent s --step ndm_extractemg --code e -- cp s.dat s-e.dat >/dev/null
ndm_lineage ensure-yaml s-e >/dev/null

fail=0
check() {   # name condition-status [detail]
    if [ "$2" = 0 ]; then echo "  [PASS] $1"
    else echo "  [FAIL] $1${3:+: $3}"; fail=$((fail + 1)); fi
}

# round 1's filter, set by its pipeline node (not the session's 800 Hz)
printf 'program: ndm_hipass\nhighPassHz\t1200\n' > n3.params
NDM_NODE_PARAMS="$PWD/n3.params" bash "$SCRIPTS/ndm_hipass" s-e >/dev/null 2>&1
grep -q -- "-l 1200" s-e.fil && grep -q "^highPassHz	1200$" s-e.fil.params && head -n1 s-e.fil.params | grep -qx "program: ndm_hipass"
check "ndm_hipass writes .fil.params with the settings it used (1200 Hz from the node)" $? "$(cat s-e.fil.params 2>&1)"

# the strip in place: s-e.dat becomes s-es1.dat, s-e.fil retired
mv s-e.dat s-es1.dat; rm s-e.fil
ndm_lineage record s-es1 --parent s-e --step ndm_stripdat --code s1 --in-place -- false >/dev/null

out=$(ndm_lineage refil s-e --dry-run 2>&1)
[ ! -e s-e.fil ] && [ ! -e s-e.dat ] && echo "$out" | grep -q "ndm_hipass s-e" && echo "$out" | grep -q "remove s-e.dat"
check "--dry-run: says what it would do, makes nothing" $? "$out"

out=$(ndm_lineage refil s-e 2>&1); st=$?
[ $st = 0 ] && grep -q -- "-l 1200" s-e.fil && [ ! -e s-e.dat ] && [ -e s-es1.dat ] && [ "$(echo "$out" | tail -n1)" = "s-e.fil" ] \
  && cmp -s s.dat s-es1.dat
check "refil: s-e.fil again at 1200 Hz from a replayed s-e.dat, which is removed; s-es1.dat untouched" $? "$out"

out=$(ndm_lineage refil s-e 2>&1)
echo "$out" | grep -q "on disk; nothing to do"
check "refil with the .fil on disk: nothing to do" $? "$out"

rm s-e.fil
out=$(ndm_lineage refil s-e --keep-dat 2>&1)
[ -e s-e.fil ] && [ -e s-e.dat ]
check "--keep-dat keeps the replayed .dat" $? "$out"
rm s-e.dat s-e.fil

out=$(FAIL_FILTER=1 ndm_lineage refil s-e 2>&1); st=$?
[ $st != 0 ] && [ ! -e s-e.dat ] && [ ! -e s-e.fil ] && echo "$out" | grep -q "ndm_hipass failed"
check "NEGATIVE CONTROL: the filter fails: an error, and no replayed .dat left" $? "$out"

mv s-e.fil.params keep.params
out=$(ndm_lineage refil s-e 2>&1); st=$?
[ $st = 0 ] && grep -q -- "-l 800" s-e.fil && echo "$out" | grep -q "no s-e.fil.params"
check "NEGATIVE CONTROL: no .fil.params: the session's settings (800 Hz), and a warning" $? "$out"
rm -f s-e.fil

printf 'program: ndm_hipass\ninputExtension\temgclean\n' > s-e.fil.params
out=$(ndm_lineage refil s-e 2>&1); st=$?
[ $st != 0 ] && echo "$out" | grep -q "filtered from .emgclean" && [ ! -e s-e.dat ]
check "a .fil filtered from another input than .dat: refused" $? "$out"

# --settings-only: the settings of a base that has no .fil, for a program that
# filters while it reads (core/signalfile.hpp)
ndm_lineage ensure-yaml s-es1 >/dev/null
NDM_NODE_PARAMS="$PWD/n3.params" bash "$SCRIPTS/ndm_hipass" --settings-only s-es1 >/dev/null 2>&1; st=$?
[ $st = 0 ] && [ ! -e s-es1.fil ] && head -n1 s-es1.fil.params | grep -qx "program: ndm_hipass" \
  && grep -qx "highPassHz	1200" s-es1.fil.params && grep -qx "nChannels	4" s-es1.fil.params && grep -qx "samplingRate	20000" s-es1.fil.params
check "--settings-only: the step's settings, the channels and the rate, and no .fil" $? "$(cat s-es1.fil.params 2>&1)"

printf 'program: ndm_hipass\nhighPassHz\t1111\n' > s-es1.fil.params
bash "$SCRIPTS/ndm_hipass" --settings-only s-es1 >/dev/null 2>&1; st=$?
[ $st = 0 ] && [ "$(cat s-es1.fil.params)" = "$(printf 'program: ndm_hipass\nhighPassHz\t1111\nnChannels\t4\nsamplingRate\t20000')" ]
check "... on settings that are there: kept, and the channels and the rate added" $? "$(cat s-es1.fil.params)"

rm s-es1.fil.params
printf 'program: ndm_hipass\nfilter\tmedian\nwindowHalfLength\t16\n' > median.params
out=$(NDM_NODE_PARAMS="$PWD/median.params" bash "$SCRIPTS/ndm_hipass" --settings-only s-es1 2>&1); st=$?
[ $st != 0 ] && [ ! -e s-es1.fil.params ] && echo "$out" | grep -q "median filter is not made while reading"
check "NEGATIVE CONTROL: --settings-only with the median filter: refused, nothing written" $? "$out"

[ $fail = 0 ] && echo "test_refil: PASS" || echo "test_refil: $fail FAILED"
exit $((fail > 0))
