#!/usr/bin/env bash
# process_pca's partial-window flags: -b, -a and -p go together; -p alone is
# allowed (the whole waveform, with a warning).  Every combination of the three
# is run on a small .spk; the refused ones must name what is missing and write
# nothing.  NEGATIVE CONTROLS: none of the flags, -p alone and all three run.
#
# Run from anywhere:  bash src/ndmanager-plugins/test/test_pca_window_args.sh
# (PROCESS_PCA_BIN = the binary to test; ctest sets it, else process_pca on PATH)
set -u
PCA="${PROCESS_PCA_BIN:-$(command -v process_pca || true)}"
if [ -z "$PCA" ] || [ ! -x "$PCA" ]; then echo "SKIPPED: no process_pca (build it or set PROCESS_PCA_BIN)"; exit 0; fi
TMP="$(mktemp -d)" || exit 1
trap 'rm -rf "$TMP"' EXIT
python3 - "$TMP/s.spk" <<'PY'
import sys, numpy as np
rng = np.random.default_rng(0)
t = np.arange(32)
w = -800 * np.exp(-((t - 12) / 3.0) ** 2)
x = rng.normal(0, 30, (60, 32, 2)) + w[None, :, None] * rng.uniform(0.5, 1.5, (60, 1, 2))
x.round().astype('<i2').tofile(sys.argv[1])
PY
fails=0
check() { if eval "$1"; then echo "  ok:   $2"; else echo "  FAIL: $2"; fails=$((fails + 1)); fi; }
run() {   # $1 = label, rest = window flags
    local label=$1; shift
    rm -f "$TMP/out"
    "$PCA" -f "$TMP/out" -n 2 -w 32 -d 3 "$@" "$TMP/s.spk" > "$TMP/$label.log" 2>&1
}
for combo in b a ba bp ap; do
    args=()
    case $combo in *b*) args+=(-b 6) ;; esac
    case $combo in *a*) args+=(-a 10) ;; esac
    case $combo in *p*) args+=(-p 12) ;; esac
    run "$combo" "${args[@]}"; st=$?
    label="${args[*]}"; label=$(echo "$label" | sed 's/ [0-9][0-9]*//g')
    want=""
    case $combo in *b*) : ;; *) want="$want -b" ;; esac
    case $combo in *a*) : ;; *) want="$want -a" ;; esac
    case $combo in *p*) : ;; *) want="$want -p" ;; esac
    check "[ $st -ne 0 ] && [ ! -e '$TMP/out' ] && grep -q 'needs -b, -a and -p together' '$TMP/$combo.log'" \
          "$label: refused, nothing written"
    for m in $want; do
        check "grep -q -- ' $m (' '$TMP/$combo.log'" "  ... and it names $m as missing"
    done
done
run none; st=$?
check "[ $st -eq 0 ] && [ -s '$TMP/out' ]" "no window flags: runs (the whole waveform)"
run p -p 12; st=$?
check "[ $st -eq 0 ] && [ -s '$TMP/out' ] && grep -q 'using entire waveform length' '$TMP/p.log'" "-p alone: runs, with the whole-waveform warning"
cp "$TMP/out" "$TMP/out.p"
run bap -b 6 -a 10 -p 12; st=$?
check "[ $st -eq 0 ] && [ -s '$TMP/out' ] && ! grep -q 'together' '$TMP/bap.log'" "-b -a -p: runs"
check "! cmp -s '$TMP/out' '$TMP/out.p'" "  ... on the partial window (its features differ from the whole waveform's)"
echo
[ $fails -eq 0 ] && echo "test_pca_window_args: PASS" || echo "test_pca_window_args: $fails FAIL"
exit $fails
