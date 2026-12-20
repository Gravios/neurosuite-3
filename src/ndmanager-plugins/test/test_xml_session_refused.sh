#!/usr/bin/env bash
# XML parameter files are retired: a step whose session has only SESSION.xml
# stops before reading or writing anything, and names the converter.
#
#   * ndm_hipass s           with s.xml only  -> exit 1, "ndm xml2yaml s.xml", no .fil
#   * ndm_hipass s.xml       the same
#   * ndm_hipass (no arg)    in a folder named after the session, s.xml only -> the same
#   * NEGATIVE CONTROL: s.yaml beside a stale s.xml -> the step runs (the YAML is the session)
set -u
SCRIPTS="$(cd "$(dirname "$0")/../scripts" && pwd)"
TMP=$(mktemp -d) || exit 1
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/bin"
for b in process_butterworth process_medianfilter; do
    printf '#!/bin/bash\necho "%s ran"\n' "$b" > "$TMP/bin/$b"
done
chmod +x "$TMP/bin/"*
fails=0
check() { if [ "$1" = 0 ]; then echo "  ok:   $2"; else echo "  FAIL: $2"; echo "$3" | tail -5 | sed 's/^/        /'; fails=$((fails+1)); fi; }
XML='<?xml version="1.0"?><parameters><acquisitionSystem><nChannels>4</nChannels></acquisitionSystem></parameters>'

mkdir -p "$TMP/a" && cd "$TMP/a" && echo "$XML" > s.xml && head -c 800 /dev/zero > s.dat
for arg in s s.xml; do
    out=$(PATH="$TMP/bin:$SCRIPTS:$PATH" bash "$SCRIPTS/ndm_hipass" "$arg" 2>&1); rc=$?
    [ $rc = 1 ] && echo "$out" | grep -q "s.xml is a legacy XML parameter file" && echo "$out" | grep -q "ndm xml2yaml s.xml" \
        && [ ! -e s.fil ] && ! echo "$out" | grep -q " ran"
    check $? "ndm_hipass $arg with only s.xml: exit 1, names ndm xml2yaml, nothing run or written" "$out"
done

mkdir -p "$TMP/s" && cd "$TMP/s" && echo "$XML" > s.xml && head -c 800 /dev/zero > s.dat
out=$(PATH="$TMP/bin:$SCRIPTS:$PATH" bash "$SCRIPTS/ndm_hipass" 2>&1); rc=$?
[ $rc = 1 ] && echo "$out" | grep -q "ndm xml2yaml s.xml"
check $? "ndm_hipass with no argument, folder s holding only s.xml: refused the same way" "$out"

# NEGATIVE CONTROL: a YAML beside it is the session
printf 'acquisitionSystem: {nBits: 16, nChannels: 4, samplingRate: 20000}\nprograms:\n  - name: ndm_hipass\n    parameters: []\n' > s.yaml
out=$(PATH="$TMP/bin:$SCRIPTS:$PATH" bash "$SCRIPTS/ndm_hipass" s 2>&1); rc=$?
! echo "$out" | grep -q "legacy XML" && echo "$out" | grep -q "process_butterworth ran"
check $? "NEGATIVE CONTROL: s.yaml beside a stale s.xml: the step runs on the YAML" "$out"

[ $fails = 0 ] && echo PASSED || { echo "FAILED ($fails)"; exit 1; }
