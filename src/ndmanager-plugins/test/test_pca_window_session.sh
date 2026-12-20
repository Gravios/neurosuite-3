#!/usr/bin/env bash
# The PCA window from the session file: ndm_pca_window_args (ndm_functions), used by
# ndm_pca and ndm_pca_multichannel.  ndm_pca_multichannel passed an $options it
# never set, so process_pca_multichannel ran on the whole waveform whatever the
# session said.  Checks the helper (one value or one per group, a node of its own
# or ndm_pca's, super-sampled ticks) and ndm_pca_multichannel end to end with a
# stand-in engine that logs its arguments.  NEGATIVE CONTROLS: no before/after
# anywhere gives -p alone; a value missing for a group is left out.
#
# Run from anywhere:  bash src/ndmanager-plugins/test/test_pca_window_session.sh
set -u
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SCRIPTS="$HERE/../scripts"
TMP="$(mktemp -d)" || exit 1
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/bin"
cat > "$TMP/bin/process_pca_multichannel" <<'ENGINE'
#!/bin/bash
echo "process_pca_multichannel $*" >> "$ARGLOG"
while [ $# -gt 0 ]; do case "$1" in -f) : > "$2"; shift 2 ;; *) shift ;; esac; done
ENGINE
cat > "$TMP/bin/process_mergefeatures" <<'ENGINE'
#!/bin/bash
: > "${@: -1}"
ENGINE
chmod +x "$TMP/bin/"*
export ARGLOG="$TMP/args.log"
fails=0
check() { if eval "$1"; then echo "  ok:   $2"; else echo "  FAIL: $2"; fails=$((fails + 1)); fi; }
yaml() {   # $1 = ndm_pca parameter lines, $2 = ndm_pca_multichannel parameter lines
cat > "$TMP/s.yaml" <<YAML
acquisitionSystem: {nBits: 16, nChannels: 4, samplingRate: 20000}
spikeDetection:
  channelGroups:
    - channels: [0, 1]
      nSamples: 32
      peakSampleIndex: 16
    - channels: [2, 3]
      nSamples: 40
      peakSampleIndex: 20
programs:
  - name: ndm_pca
    parameters:
$1
      - {name: method, value: standard, status: Optional}
  - name: ndm_pca_multichannel
    parameters:
$2
      - {name: nothing, value: 0, status: Optional}
YAML
}
# the helper, as a given program (its node, then ALT_PROGRAM's)
win() {   # $1 = program, $2 = group, $3 = factor, $4 = fallback program ("" = none); as the steps call it
    ( cd "$TMP" && PATH="$SCRIPTS:$PATH" bash -c 'source ndm_functions >/dev/null 2>&1; program=$1; alt=(); [ -n "$4" ] && alt=(-a "$4")
      ndm_pca_window_args s.yaml "$2" "$3" "$(read_script_parameter "${alt[@]}" s.yaml before)" "$(read_script_parameter "${alt[@]}" s.yaml after)"' _ "$@" )
}
yaml "      - {name: before, value: 6, status: Optional}
      - {name: after, value: 10, status: Optional}" ""
check '[ "$(win ndm_pca 1 1 "")" = "-p 16 -b 6 -a 10" ]' "one value for every group: -p 16 -b 6 -a 10"
check '[ "$(win ndm_pca 2 1 "")" = "-p 20 -b 6 -a 10" ]' "group 2: its own peak"
check '[ "$(win ndm_pca 1 4 "")" = "-p 61 -b 24 -a 40" ]' "super-sampled x4: ticks ((16-1)*4+1, 6*4, 10*4)"
check '[ "$(win ndm_pca_multichannel 1 1 ndm_pca)" = "-p 16 -b 6 -a 10" ]' "another program reads ndm_pca's values"
check '[ "$(win ndm_pca_multichannel 1 1 "")" = "-p 16" ]' "NEGATIVE CONTROL: without the fallback, -p alone"
yaml "      - {name: before, value: [6, 8], status: Optional}
      - {name: after, value: [10], status: Optional}" "      - {name: before, value: 4, status: Optional}"
check '[ "$(win ndm_pca 2 1 "")" = "-p 20 -b 8 -a 10" ]' "one value per group (before [6, 8]: group 2 gets 8)"
check '[ "$(win ndm_pca_multichannel 2 1 ndm_pca)" = "-p 20 -b 4 -a 10" ]' "a node's own value wins over ndm_pca's"
yaml "      - {name: before, value: [6], status: Optional}
      - {name: after, value: '10 12', status: Optional}" ""
check '[ "$(win ndm_pca 2 1 "")" = "-p 20 -b 6 -a 12" ]' "a one-element list is for every group; a quoted list works too"
check '[ "$(win ndm_pca 3 1 "")" = "-b 6" ]' "NEGATIVE CONTROL: a group past the per-group list and the session's groups: only the value for every group"

echo "ndm_pca_multichannel end to end"
yaml "      - {name: before, value: 6, status: Optional}
      - {name: after, value: 10, status: Optional}" ""
for g in 1 2; do head -c 64 /dev/zero > "$TMP/s.spk.$g"; head -c 16 /dev/zero > "$TMP/s.res.$g"; done
( cd "$TMP" && PATH="$TMP/bin:$SCRIPTS:$PATH" bash "$SCRIPTS/ndm_pca_multichannel" s.yaml > run.log 2>&1 ); st=$?
check '[ $st -eq 0 ] && [ $(wc -l < "$ARGLOG") -eq 2 ]' "runs the engine once per group"
check 'grep -q -- "-g 1 .*-w 32 .*-p 16 -b 6 -a 10 " "$ARGLOG" && grep -q -- "-g 2 .*-w 40 .*-p 20 -b 6 -a 10 " "$ARGLOG"' \
      "each group's window reaches process_pca_multichannel"
check 'grep -q "PCA window -p 16 -b 6 -a 10" "$TMP/run.log"' "the run log says which window"
rm -f "$ARGLOG" "$TMP"/s.fetM.*
( cd "$TMP" && PATH="$TMP/bin:$SCRIPTS:$PATH" bash "$SCRIPTS/ndm_pca_multichannel" s.yaml 1 -- --varimax > run.log 2>&1 ); st=$?
check '[ $st -eq 0 ] && grep -q -- "-p 16 -b 6 -a 10 --varimax " "$ARGLOG"' "flags after -- still reach the engine"

echo
[ $fails -eq 0 ] && echo "test_pca_window_session: PASS" || echo "test_pca_window_session: $fails FAIL"
exit $fails
