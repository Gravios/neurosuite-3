#!/usr/bin/env bash
# ndm_start runs a session kept in one directory: rat01/rat01.yaml with its
# pipeline file, and no parameter file beside the directory (as ndmanager opens
# and saves a session).
#
#   * typed inside the directory, with or without the session's name: the
#     pipeline's step runs there, on the session, and the run state is written
#     in the directory;
#   * the session's parameter file is not written to (its date line included),
#     and nothing is put beside the directory;
#   * a second run runs nothing again (the state is found);
#   * NEGATIVE CONTROL: with a parameter file beside the directory too, that
#     one is the template, as before: the run goes from there and says so;
#   * NEGATIVE CONTROL: a directory that is not named like the parameter file
#     is not a session directory: refused, nothing run.
# ndm_start and ndm_pipeline.py are the real ones; the step is a stand-in.
set -u
SCRIPTS="$(cd "$(dirname "$0")/../scripts" && pwd)"
TMP=$(mktemp -d) || exit 1
trap 'cd /; rm -rf "$TMP"' EXIT
fails=0
check() { if [ "$1" = 0 ]; then echo "  ok:   $2"; else echo "  FAIL: $2"; printf '%s\n' "${3:-}" | tail -8 | sed 's/^/        /'; fails=$((fails+1)); fi; }
mkdir "$TMP/bin"
LOG="$TMP/steps.log"
cat > "$TMP/bin/ndm_hello" <<'EOS'
#!/usr/bin/env bash
echo "ndm_hello $1 in $(basename "$(pwd)")" >> "$STEPLOG"
EOS
chmod +x "$TMP/bin/ndm_hello"
start() { (cd "$1" && shift && STEPLOG="$LOG" PATH="$TMP/bin:$SCRIPTS:$PATH" bash "$SCRIPTS/ndm_start" "$@" 2>&1 </dev/null); }
session() {   # directory name [file stem]
	mkdir -p "$TMP/$1" && cd "$TMP/$1" || exit 1
	local stem=${2:-$(basename "$1")}
	printf 'generalInfo:\n  date: 1999-01-01\nacquisitionSystem: {nBits: 16, nChannels: 4, samplingRate: 20000}\nprograms: []\n' > "$stem.yaml"
	printf 'nodes:\n  - {id: n1, type: ndm_start}\n  - {id: n2, type: ndm_hello}\nedges:\n  - {from: n1, to: n2}\n' > "$stem.ndm.default.pipeline"
	cd "$TMP" || exit 1
}

session a/rat-20120316
cp "$TMP/a/rat-20120316/rat-20120316.yaml" "$TMP/before.yaml"
: > "$LOG"
out=$(start "$TMP/a/rat-20120316"); rc=$?
[ $rc = 0 ] && [ "$(cat "$LOG")" = "ndm_hello rat-20120316 in rat-20120316" ] && [ -f "$TMP/a/rat-20120316/rat-20120316.ndm.default.state" ]
check $? "typed inside the session's directory: the step runs there, the state is written there" "rc=$rc
$out
$(cat "$LOG")"
cmp -s "$TMP/a/rat-20120316/rat-20120316.yaml" "$TMP/before.yaml" && [ "$(ls "$TMP/a")" = "rat-20120316" ]
check $? "the session's parameter file is not written to (its date stays), nothing is put beside the directory" "$(ls "$TMP/a")
$(diff "$TMP/a/rat-20120316/rat-20120316.yaml" "$TMP/before.yaml")"
: > "$LOG"
out=$(start "$TMP/a/rat-20120316" rat-20120316); rc=$?
[ $rc = 0 ] && [ ! -s "$LOG" ] && echo "$out" | grep -q "done in an earlier run"
check $? "a second run, the session named: nothing runs again" "rc=$rc
$out"

# NEGATIVE CONTROL: a parameter file beside the directory is the template, as before
session b/rat01
cp "$TMP/b/rat01/rat01.yaml" "$TMP/b/rat01.yaml"
: > "$LOG"
out=$(start "$TMP/b/rat01"); rc=$?
[ $rc = 0 ] && echo "$out" | grep -q "run from .*/b (where rat01.yaml is)" && ! echo "$out" | grep -q "with its own" && [ -s "$LOG" ]
check $? "NEGATIVE CONTROL: with a parameter file beside the directory the run goes from there, as before" "rc=$rc
$out"

# NEGATIVE CONTROL: the directory is not named like the parameter file
session c/elsewhere rat02
: > "$LOG"
out=$(start "$TMP/c/elsewhere" rat02); rc=$?
[ $rc != 0 ] && [ ! -s "$LOG" ] && echo "$out" | grep -q "no session directory 'rat02'"
check $? "NEGATIVE CONTROL: a directory not named like the parameter file is refused, nothing run" "rc=$rc
$out"

echo
[ $fails = 0 ] && echo "test_start_own_directory: PASS" || { echo "test_start_own_directory: FAIL ($fails)"; exit 1; }
