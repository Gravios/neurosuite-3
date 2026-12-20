#!/usr/bin/env bash
# yaml_write edits one scalar of a session YAML in place, and the steps call only YAML helpers
# that ndm_functions defines.
#
# ndm_aom2dat called yaml_write and ndm_pca_multichannel called read_xpath_int and
# read_xpath_count; nothing defined them, so bash printed "command not found" and the step went
# on with empty values.  This checks:
#   - yaml_write replaces a value and keeps the comments, the order and the other values;
#   - it adds a missing key to an existing block mapping;
#   - it refuses (non-zero, the file unchanged) a key path whose mapping is missing, and a session
#     with no parameter file -- NEGATIVE CONTROLS;
#   - every yaml_* / read_xpath_* name called by a script in scripts/ is a function ndm_functions
#     defines.
#
# Run from anywhere:  bash src/ndmanager-plugins/test/test_yaml_write.sh
set -u
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SCRIPTS="$HERE/../scripts"
TMP="$(mktemp -d)" || exit 1
trap 'rm -rf "${TMP:?}"' EXIT
cd "$TMP" || exit 1

cat > s.yaml <<'YAML'
# session
generalInfo:
  date: 2026-12-01
acquisitionSystem:
  # the rate of the .dat
  samplingRate: 20000  # Hz
  nBits: 16
YAML

fail=0; ran=0
check() {   # name expected actual
    ran=$((ran + 1))
    if [ "$2" == "$3" ]; then echo "  [PASS] $1"
    else echo "  [FAIL] $1: expected [$2], got [$3]"; fail=$((fail + 1)); fi
}

out=$(
    set +u      # ndm_functions runs without nounset, as in the ndm_* scripts
    source "$SCRIPTS/ndm_functions" >/dev/null 2>&1
    yaml_write s acquisitionSystem/samplingRate 30000 && echo "replace=0" || echo "replace=1"
    yaml_write s acquisitionSystem/nChannels 64 && echo "add=0" || echo "add=1"
    cp s.yaml before.yaml
    yaml_write s nothere/x 1 2>/dev/null && echo "missing=0" || echo "missing=1"
    cmp -s s.yaml before.yaml && echo "unchanged=yes" || echo "unchanged=no"
    yaml_write nosuchsession acquisitionSystem/nChannels 1 >/dev/null 2>&1 && echo "nofile=0" || echo "nofile=1"
    echo "rate=[$(yaml_read s //acquisitionSystem/samplingRate)]"
    echo "nch=[$(yaml_read s //acquisitionSystem/nChannels)]"
    echo "bits=[$(yaml_read s //acquisitionSystem/nBits)]"
)
get() { sed -n "s/^$1=//p" <<<"$out"; }

check "yaml_write replaces a value"                   "0"       "$(get replace)"
check "the new value reads back"                      "[30000]" "$(get rate)"
check "yaml_write adds a missing key to its mapping"  "0"       "$(get add)"
check "the added key reads back"                      "[64]"    "$(get nch)"
check "the other values stay"                         "[16]"    "$(get bits)"
check "the comments stay" "2" "$(grep -c -e '# the rate of the .dat' -e '# Hz' s.yaml)"
check "NEGATIVE CONTROL: a missing mapping is refused" "1"      "$(get missing)"
check "NEGATIVE CONTROL: ... and the file is unchanged" "yes"   "$(get unchanged)"
check "NEGATIVE CONTROL: no parameter file is refused" "1"      "$(get nofile)"

# Every YAML helper a step calls exists.
defined=$(bash -c "source '$SCRIPTS/ndm_functions' >/dev/null 2>&1; declare -F" | awk '{print $3}' | sort -u)
undefined=""
for f in "$SCRIPTS"/ndm_*; do
    [ -f "$f" ] || continue
    case "$f" in *.docbook|*.py|*.bash-completion) continue ;; esac
    # a shell call: the name, then an argument (a Python name inside a heredoc is followed by "(" or ",")
    for name in $(grep -v '^[[:space:]]*#' "$f" | grep -oE '\b(yaml_[a-z_]+|read_xpath_[a-z_]+)[[:space:]]+["$/[:alnum:]]' \
                  | sed -E 's/[[:space:]].*//' | sort -u); do
        grep -qx "$name" <<<"$defined" || undefined="$undefined $(basename "$f"):$name"
    done
done
check "every yaml_*/read_xpath_* a step calls is defined" "" "${undefined# }"

echo
[ $fail -eq 0 ] && echo "OK: $ran checks" || echo "FAILED: $fail of $ran"
exit $fail
