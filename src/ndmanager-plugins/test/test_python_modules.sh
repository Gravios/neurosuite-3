#!/usr/bin/env bash
# A Python package a step needs and python3 does not have (NumPy, on a machine
# where it was never installed, or in a run started outside the environment
# that has it) is said before the step spends any time, with how to get it.
#
#   * missing_python_modules names the packages python3 cannot import;
#     NEGATIVE CONTROL: none when it can;
#   * check_python_modules stops the step, naming the package, the apt and the
#     pip way to get it, and which python3 was asked;
#     NEGATIVE CONTROL: it lets the step go on when the package is there;
#   * ndm_start says so at the top of a run, and still runs the steps that do
#     not need it; NEGATIVE CONTROL: no such line when nothing is missing.
# python3 is the real one behind a wrapper that cannot import numpy.
set -u
SCRIPTS="$(cd "$(dirname "$0")/../scripts" && pwd)"
TMP=$(mktemp -d) || exit 1
trap 'cd /; rm -rf "$TMP"' EXIT
fails=0
check() { if [ "$1" = 0 ]; then echo "  ok:   $2"; else echo "  FAIL: $2"; printf '%s\n' "${3:-}" | tail -8 | sed 's/^/        /'; fails=$((fails+1)); fi; }
REAL=$(command -v python3)
"$REAL" -c "import numpy, yaml" 2>/dev/null || { echo "test_python_modules: SKIPPED (python3 here lacks numpy or PyYAML)"; exit 0; }
mkdir "$TMP/nonumpy" "$TMP/bin"
cat > "$TMP/nonumpy/python3" <<EOS
#!/usr/bin/env bash
# the real python3, without numpy
if [ "\${1:-}" = -c ] && [[ "\${2:-}" == *numpy* ]]; then echo "ModuleNotFoundError: No module named 'numpy'" >&2; exit 1; fi
exec "$REAL" "\$@"
EOS
chmod +x "$TMP/nonumpy/python3"
fn() { (PATH="$1:$SCRIPTS:$PATH"; program=ndm_test; . "$SCRIPTS/ndm_functions"; shift; "$@") 2>&1; }

out=$(fn "$TMP/nonumpy" missing_python_modules numpy yaml)
[ "$out" = numpy ]; check $? "missing_python_modules names the package python3 cannot import (numpy, not yaml)" "$out"
out=$(fn "$TMP/bin" missing_python_modules numpy yaml)
[ -z "$out" ]; check $? "NEGATIVE CONTROL: none when python3 has them" "$out"

out=$(fn "$TMP/nonumpy" eval 'check_python_modules numpy; echo "went on"')
rc=1; [[ "$out" == *"'numpy' are missing"* && "$out" == *"apt install python3-numpy"* && "$out" == *"pip install numpy"* \
      && "$out" == *"python3 is $TMP/nonumpy/python3"* && "$out" == *"ndmanager"* && "$out" != *"went on"* ]] && rc=0
check $rc "check_python_modules stops the step: the package, apt and pip, which python3, and ndmanager's environment" "$out"
out=$(fn "$TMP/bin" eval 'check_python_modules numpy yaml; echo "went on"')
[ "$out" = "went on" ]; check $? "NEGATIVE CONTROL: it lets the step go on when the packages are there" "$out"

# ── ndm_start ──
cat > "$TMP/bin/ndm_hipass" <<'EOS'
#!/usr/bin/env bash
echo "ndm_hipass $1" >> "$STEPLOG"
EOS
chmod +x "$TMP/bin/ndm_hipass"
session() {
	mkdir -p "$1/rat01"
	printf 'generalInfo:\n  date: ~\nacquisitionSystem: {nBits: 16, nChannels: 4, samplingRate: 20000}\nprograms: []\n' > "$1/rat01/rat01.yaml"
	printf 'nodes:\n  - {id: n1, type: ndm_start, pos: [40, 40]}\n  - {id: n2, type: ndm_hipass, pos: [300, 40]}\nedges:\n  - {from: n1, to: n2}\n' > "$1/rat01/rat01.ndm.default.pipeline"
}
session "$TMP/a"; session "$TMP/b"
out=$(cd "$TMP/a/rat01" && STEPLOG="$TMP/a.log" PATH="$TMP/nonumpy:$TMP/bin:$SCRIPTS:$PATH" bash "$SCRIPTS/ndm_start" rat01 2>&1 </dev/null); rc=$?
ok=1; [ $rc = 0 ] && [[ "$out" == *"'numpy' are missing: the steps that need them will fail"* ]] && grep -q "ndm_hipass rat01" "$TMP/a.log" 2>/dev/null && ok=0
check $ok "ndm_start says so at the top of the run, and still runs a step that does not need it" "rc=$rc
$out"
out=$(cd "$TMP/b/rat01" && STEPLOG="$TMP/b.log" PATH="$TMP/bin:$SCRIPTS:$PATH" bash "$SCRIPTS/ndm_start" rat01 2>&1 </dev/null); rc=$?
ok=1; [ $rc = 0 ] && [[ "$out" != *"are missing"* ]] && ok=0
check $ok "NEGATIVE CONTROL: no such line when nothing is missing" "rc=$rc
$out"

if [ $fails = 0 ]; then echo "test_python_modules: PASS"; else echo "test_python_modules: $fails FAIL"; fi
exit $fails
