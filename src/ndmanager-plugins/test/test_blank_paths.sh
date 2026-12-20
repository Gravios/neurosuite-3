#!/usr/bin/env bash
# The ndm steps do not support a blank in a session's path, and say so before
# they read or write anything (ndm_refuse_blanks, called by ndm_resolve_session,
# ndm_concatenate and ndm_start).  Checked: a blank in the working directory, in
# the session file named on the command line, and for ndm_start's template.
# NEGATIVE CONTROL: the same session in a directory without blanks runs.
#
# Run from anywhere:  bash src/ndmanager-plugins/test/test_blank_paths.sh
set -u
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SCRIPTS="$HERE/../scripts"
TMP="$(mktemp -d)" || exit 1
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/bin" "$TMP/my session" "$TMP/plain"
for b in process_extractspikes process_extractspikes_sdiff process_extractspikes_stderiv; do
    cat > "$TMP/bin/$b" <<'ENGINE'
#!/bin/bash
echo "$(basename "$0") $*" >> "$ARGLOG"
stem="${@: -1}"; groups=0
while [ $# -gt 0 ]; do case "$1" in -c) groups=$(echo "$2" | tr ':' '\n' | wc -l); shift 2 ;; *) shift ;; esac; done
for i in $(seq 1 $groups); do head -c 16 /dev/zero > "$stem.res.$i"; : > "$stem.spk.$i"; done
ENGINE
done
printf '#!/bin/bash\necho "10 10"\n' > "$TMP/bin/process_medianthreshold"
chmod +x "$TMP/bin/"*
export ARGLOG="$TMP/args.log"
for d in "$TMP/my session" "$TMP/plain"; do
cat > "$d/s.yaml" <<'YAML'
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
      - {name: thresholdFactor, value: 1.5, status: Mandatory}
      - {name: refractoryPeriod, value: 16, status: Mandatory}
      - {name: peakSearchLength, value: 32, status: Mandatory}
      - {name: start, value: 0, status: Mandatory}
      - {name: duration, value: 1, status: Mandatory}
YAML
head -c 400000 /dev/zero > "$d/s.fil"
done
fails=0
check() { if eval "$1"; then echo "  ok:   $2"; else echo "  FAIL: $2"; fails=$((fails + 1)); fi; }
step() { local dir=$1; shift; rm -f "$ARGLOG"; ( cd "$dir" && PATH="$TMP/bin:$SCRIPTS:$PATH" bash "$SCRIPTS/$@" > "$TMP/out.log" 2>&1 ); }

step "$TMP/my session" ndm_detectspikes s; st=$?
check '[ $st -ne 0 ] && [ ! -e "$ARGLOG" ] && grep -q "has a blank in it" "$TMP/out.log" && ! ls "$TMP/my session"/s.res.* > /dev/null 2>&1' \
      "a session in 'my session': refused before the engine, nothing written"
step "$TMP" ndm_detectspikes "my session/s.yaml"; st=$?
check '[ $st -ne 0 ] && [ ! -e "$ARGLOG" ] && grep -q "my session/s.*has a blank" "$TMP/out.log"' "the session file named with a blank: refused"
cp "$TMP/plain/s.yaml" "$TMP/my session/t.yaml"
step "$TMP/my session" ndm_start t.yaml; st=$?
check '[ $st -ne 0 ] && grep -q "has a blank in it" "$TMP/out.log"' "ndm_start with its template under a blank: refused"
step "$TMP/plain" ndm_detectspikes s; st=$?
check '[ $st -eq 0 ] && [ -s "$ARGLOG" ] && ! grep -q "blank" "$TMP/out.log"' "NEGATIVE CONTROL: the same session in 'plain' runs"
echo
[ $fails -eq 0 ] && echo "test_blank_paths: PASS" || echo "test_blank_paths: $fails FAIL"
exit $fails
