#!/usr/bin/env bash
# dropLastChannel is off unless asked for.
#
# For a stderiv method ndm_pca dropped the channel the spatial derivative
# leaves over (N channels -> N-1 feature groups) unless dropLastChannel: false
# said otherwise.  The default is now to keep every channel.
#
#   * ndm_pca, nothing set: process_pca_stderiv gets -k and process_pca the
#     full width;  dropLastChannel: true: no -k, one channel fewer
#     (NEGATIVE CONTROL: the setting still does what it says);
#     dropLastChannel: false: as the default;
#   * a standard method never goes through the reduction, whatever is set;
#   * ndm_refeaturize, nothing set: follows the width of the .pca basis -- a
#     basis fit one channel narrower (the old default) is projected onto with
#     the drop, a full-width one without;  a value set in ndm_pca's block wins
#     over the basis.
#
# The engines are stand-ins that log their arguments; the scripts are the real ones.
set -u
SCRIPTS="$(cd "$(dirname "$0")/../scripts" && pwd)"
python3 -c "import yaml" 2>/dev/null || { echo "SKIPPED: python3 with pyyaml is needed"; exit 0; }
TMP=$(mktemp -d) || exit 1
trap 'cd /; rm -rf "$TMP"' EXIT
fails=0
check() { if eval "$1"; then echo "  ok:   $2"; else echo "  FAIL: $2"; fails=$((fails + 1)); sed 's/^/        /' "$TMP/s/out.log" 2>/dev/null | tail -6; cat "$ARGLOG" 2>/dev/null | sed 's/^/        /'; fi; }

mkdir -p "$TMP/bin" "$TMP/s"
export ARGLOG="$TMP/args.log"
for b in process_pca_stderiv process_pca process_refeaturize process_mergefeatures; do
	cat > "$TMP/bin/$b" <<'ENGINE'
#!/bin/bash
me=$(basename "$0")
echo "$me $*" >> "$ARGLOG"
case "$me" in
	process_pca)
		while [ $# -gt 0 ]; do [ "$1" = -f ] && { : > "$2"; : > "${2%.tmp}"; }; shift; done ;;
	process_mergefeatures) : > "$3" ;;
	*) echo data ;;
esac
exit 0
ENGINE
done
chmod +x "$TMP/bin/"*
cd "$TMP/s"
session() {   # ndm_pca's method, and the line that sets dropLastChannel ('' = not set)
	cat > s.yaml <<YAML
acquisitionSystem: {nBits: 16, nChannels: 8, samplingRate: 20000}
spikeDetection:
  channelGroups:
    - channels: [0, 1, 2, 3]
      nSamples: 32
      peakSampleIndex: 16
      nFeatures: 3
programs:
  - name: ndm_detectspikes
    parameters:
      - {name: method, value: stderiv_S3}
  - name: ndm_pca
    parameters:
      - {name: before, value: 8}
      - {name: after, value: 8}
      - {name: extra, value: false}
      - {name: method, value: $1}
$2
  - name: ndm_refeaturize
    parameters:
      - {name: method, value: $1}
YAML
}
head -c 80 /dev/zero > s.res.stderiv_S3.1
head -c 2560 /dev/zero > s.spk.stderiv_S3.1
head -c 2560 /dev/zero > s.spk.standard.1
pca() { rm -f "$ARGLOG" s.fet.* s.pca.*; PATH="$TMP/bin:$SCRIPTS:$PATH" bash "$SCRIPTS/ndm_pca" s 1 > out.log 2>&1; }
refeat() { rm -f "$ARGLOG" s.fet.*; PATH="$TMP/bin:$SCRIPTS:$PATH" bash "$SCRIPTS/ndm_refeaturize" s 1 > out.log 2>&1; }
width() { grep "^$1 " "$ARGLOG" | head -n 1 | sed -n 's/.* -n \([0-9]*\) .*/\1/p'; }
keeps() { grep "^process_pca_stderiv " "$ARGLOG" | grep -q -- " -k "; }

echo "ndm_pca:"
session stderiv_S3 ''
pca; st=$?
check '[ $st = 0 ] && keeps && [ "$(width process_pca)" = 4 ]' "nothing set: every channel is kept (-k, PCA on 4 channels)"
session stderiv_S3 '      - {name: dropLastChannel, value: true}'
pca; st=$?
check '[ $st = 0 ] && ! keeps && [ "$(width process_pca)" = 3 ]' "NEGATIVE CONTROL: dropLastChannel true drops one (no -k, PCA on 3 channels)"
session stderiv_S3 '      - {name: dropLastChannel, value: false}'
pca
check 'keeps && [ "$(width process_pca)" = 4 ]' "dropLastChannel false: as the default"
session standard '      - {name: dropLastChannel, value: true}'
pca; st=$?
check '[ $st = 0 ] && ! grep -q "^process_pca_stderiv" "$ARGLOG" && [ "$(width process_pca)" = 4 ]' "a standard method is not reduced, whatever is set"

echo "ndm_refeaturize, nothing set -- the basis decides:"
basis() { python3 -c "import struct,sys; open('s.pca.stderiv_S3.1','wb').write(struct.pack('<7i', 0x50434145, 1, int(sys.argv[1]), 16, 3, 8, 1))" "$1"; }
session stderiv_S3 ''
basis 3; refeat; st=$?
check '[ $st = 0 ] && ! keeps && [ "$(width process_refeaturize)" = 3 ]' "a basis one channel narrower than the group (fit with the drop): projected with the drop"
basis 4; refeat; st=$?
check '[ $st = 0 ] && keeps && [ "$(width process_refeaturize)" = 4 ]' "a full-width basis: every channel"
session stderiv_S3 '      - {name: dropLastChannel, value: true}'
basis 4; refeat
check '! keeps && [ "$(width process_refeaturize)" = 3 ]' "a value set in ndm_pca's block wins over the basis"

echo
if [ $fails = 0 ]; then echo "test_pca_drop_last_default: PASS"; else echo "test_pca_drop_last_default: FAIL ($fails)"; exit 1; fi
