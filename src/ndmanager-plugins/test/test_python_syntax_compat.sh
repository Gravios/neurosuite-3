#!/usr/bin/env bash
# Every Python program in ndmanager-plugins/scripts parses under Python 3.10 / 3.11
# (Ubuntu 22.04's interpreter and the one after it).  f-string syntax that only
# 3.12 accepts -- the outer quote reused inside, a line break inside a
# replacement field -- made process_applydrift.py (ndm_applydrift) and
# collision_viewer.py fail to start there.  Uses the oldest python3.10 /
# python3.11 on PATH; SKIPPED when there is none.  NEGATIVE CONTROL: that
# interpreter refuses a 3.12-only f-string, so the check can fail.
#
# Run from anywhere:  bash src/ndmanager-plugins/test/test_python_syntax_compat.sh
set -u
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SCRIPTS="$HERE/../scripts"
PY=
for v in 3.10 3.11; do command -v "python$v" > /dev/null && { PY="python$v"; break; }; done
[ -n "$PY" ] || { echo "SKIPPED: no python3.10 or python3.11 on PATH"; exit 0; }
fails=0
check() { if eval "$1"; then echo "  ok:   $2"; else echo "  FAIL: $2"; fails=$((fails + 1)); fi; }
parses() { "$PY" -c 'import ast, sys; ast.parse(open(sys.argv[1], encoding="utf-8").read(), sys.argv[1])' "$1" 2> /dev/null; }
TMP="$(mktemp -d)" || exit 1
trap 'rm -rf "$TMP"' EXIT
printf 'r = {"i": 1}\nprint(f"{r["i"]}")\n' > "$TMP/new.py"
check '! parses "$TMP/new.py"' "NEGATIVE CONTROL: $PY refuses an f-string that reuses its outer quote"
n=0
for f in "$SCRIPTS"/*; do
    [ -f "$f" ] || continue
    case "$f" in *.py) ;; *) head -c 64 "$f" | grep -q '^#!.*python' || continue ;; esac
    n=$((n + 1))
    check 'parses "$f"' "$(basename "$f") parses under $PY"
done
echo
[ $fails -eq 0 ] && echo "test_python_syntax_compat: PASS ($n programs)" || echo "test_python_syntax_compat: $fails FAIL"
exit $fails
