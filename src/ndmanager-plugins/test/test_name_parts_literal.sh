#!/usr/bin/env bash
# dirname_part / filename_part (ndm_functions) read a session name literally: a
# prefix holding a glob or regex character ([ ] * .) used to be taken as a
# pattern (the description came back as the whole name, or the prefix was
# globbed into the names of files in the current directory).  Run in a
# directory with files the glob r*t would match.  NEGATIVE CONTROL: ordinary
# names give the parts they always gave.
#
# Run from anywhere:  bash src/ndmanager-plugins/test/test_name_parts_literal.sh
set -u
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SCRIPTS="$HERE/../scripts"
TMP="$(mktemp -d)" || exit 1
trap 'rm -rf "$TMP"' EXIT
touch "$TMP/rat-a" "$TMP/rot-b"            # what the glob r*t would expand to
fails=0
check() { if [ "$2" = "$3" ]; then echo "  ok:   $1"; else echo "  FAIL: $1 (got '$2', want '$3')"; fails=$((fails + 1)); fi; }
p() {   # function part name
    ( cd "$TMP" && PATH="$SCRIPTS:$PATH" bash -c 'source ndm_functions >/dev/null 2>&1; "$1" "$2" "$3"' _ "$@" )
}
echo "directory names"
check "rat[1]-20120312-ripples-tmaze: description" "$(p dirname_part description 'rat[1]-20120312-ripples-tmaze')" ripples
check "rat[1]-20120312-ripples-tmaze: prefix"      "$(p dirname_part prefix 'rat[1]-20120312-ripples-tmaze')" 'rat[1]'
check "r*t-20120312-ripples-tmaze: prefix, not the files it matches" "$(p dirname_part prefix 'r*t-20120312-ripples-tmaze')" 'r*t'
check "r*t-20120312-ripples-tmaze: base"           "$(p dirname_part base 'r*t-20120312-ripples-tmaze')" 'r*t-20120312'
echo "file names"
check "r*t-20120312-01-ripples-tmaze.dat: nn"          "$(p filename_part nn 'r*t-20120312-01-ripples-tmaze.dat')" 01
check "r*t-20120312-01-ripples-tmaze.dat: description" "$(p filename_part description 'r*t-20120312-01-ripples-tmaze.dat')" ripples
check "rat.1-20120312-02-sleep-box.dat: suffix"        "$(p filename_part suffix 'rat.1-20120312-02-sleep-box.dat')" box
check "rat[1]-20120312-03-run.ab1.evt: description"    "$(p filename_part description 'rat[1]-20120312-03-run.ab1.evt')" run
echo "NEGATIVE CONTROL: ordinary names"
check "rat01-20120312-ripples-tmaze: description, suffix" \
      "$(p dirname_part description rat01-20120312-ripples-tmaze) $(p dirname_part suffix rat01-20120312-ripples-tmaze)" "ripples tmaze"
check "rat01-2012-03-12-04-a-b-c.dat: date, nn, description, suffix, base" \
      "$(p filename_part date rat01-2012-03-12-04-a-b-c.dat) $(p filename_part nn rat01-2012-03-12-04-a-b-c.dat) $(p filename_part description rat01-2012-03-12-04-a-b-c.dat) $(p filename_part suffix rat01-2012-03-12-04-a-b-c.dat) $(p filename_part base rat01-2012-03-12-04-a-b-c.dat)" \
      "2012-03-12 04 a-b c rat01-2012-03-12-04-a-b"
check "rat01-20120312-03-run.ab1.evt: extension, description" \
      "$(p filename_part extension rat01-20120312-03-run.ab1.evt) $(p filename_part description rat01-20120312-03-run.ab1.evt)" "evt run"
echo
[ $fails -eq 0 ] && echo "test_name_parts_literal: PASS" || echo "test_name_parts_literal: $fails FAIL"
exit $fails
