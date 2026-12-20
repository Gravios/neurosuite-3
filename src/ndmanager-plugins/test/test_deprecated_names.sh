#!/usr/bin/env bash
# The three deprecated ndm_custody names (2026-12-07) still answer as their
# replacements do, and each says it is deprecated on stderr the first time a
# run calls it, once.  NEGATIVE CONTROL: the replacements say nothing.
#
# Run from anywhere:  bash src/ndmanager-plugins/test/test_deprecated_names.sh
set -u
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SCRIPTS="$HERE/../scripts"
TMP="$(mktemp -d)" || exit 1
trap 'rm -rf "$TMP"' EXIT
: > "$TMP/s.clu.stderiv_C5.3"
fails=0
check() { if eval "$1"; then echo "  ok:   $2"; else echo "  FAIL: $2"; fails=$((fails + 1)); fi; }
run() { ( cd "$TMP" && bash -c "source '$SCRIPTS/ndm_custody'; program=t; $1" ) > "$TMP/out" 2> "$TMP/err"; }

run 'ndm_method_from_path s.clu.stderiv_C5.3; ndm_method_from_path s.clu.cmstd.4'
check '[ "$(cat "$TMP/out")" = "$(printf "stderiv_C5\ncmstd")" ]' "ndm_method_from_path answers as ndm_method_of"
check '[ $(grep -c "ndm_method_from_path is deprecated" "$TMP/err") -eq 1 ] && grep -q "use ndm_method_of" "$TMP/err"' "  ... and says once that it is deprecated, naming the replacement"
run 'ndm_resolve_method s clu 3 stderiv_C5; echo "rc=$?"; ndm_resolve_method s clu 3 standard; echo "rc=$?"'
check '[ "$(cat "$TMP/out")" = "$(printf "s.clu.stderiv_C5.3\nrc=0\ns.clu.standard.3\nrc=1")" ]' "ndm_resolve_method: the strict path, status 0 iff it exists"
check 'grep -q "ndm_resolve_method is deprecated" "$TMP/err"' "  ... and says it is deprecated"
run 'NDM_R_METHOD=cmstd; ndm_resolved_is_stderiv && echo yes; NDM_R_METHOD=standard; ndm_resolved_is_stderiv || echo no'
check '[ "$(cat "$TMP/out")" = "$(printf "yes\nno")" ] && [ $(grep -c "ndm_resolved_is_stderiv is deprecated" "$TMP/err") -eq 1 ]' \
      "ndm_resolved_is_stderiv answers as ndm_is_stderiv_method on NDM_R_METHOD, deprecated once"
run 'ndm_method_of s.clu.stderiv_C5.3; ndm_method_path s clu 3 x; ndm_is_stderiv_method cmstd'
check '[ ! -s "$TMP/err" ]' "NEGATIVE CONTROL: the replacements say nothing"
echo
[ $fails -eq 0 ] && echo "test_deprecated_names: PASS" || echo "test_deprecated_names: $fails FAIL"
exit $fails
