#!/usr/bin/env bash
# What the Tab key does in ndmanager: every page and dialog, pressed key by key
# (ndmanager --focus-audit; doc/ndmanager/README.md, Keyboard).
#
#   * the audit of the template session with a pipeline finds no problem;
#   * the orders that were wrong: General information starts at the date, not
#     at the notes; a plugin's parameter table is followed by its buttons (Tab
#     from the Status menu of the last row skipped them); in the Pipeline tab
#     a node's parameter fields come before Run flow; Units starts at the
#     table; the Add-parameter dialog reaches Cancel and comes round;
#   * the text boxes let Tab go on (Notes, Description, the rows of a node);
#   * NEGATIVE CONTROL: the audit reports the problems planted in three
#     dialogs made wrong on purpose (NDM_FOCUS_AUDIT_SELFTEST): a stop above
#     the one before it and a text box that keeps Tab.
#
# Needs ndmanager (NDMANAGER_BIN or on PATH); skipped without it.
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../../.." && pwd)"
ND="${NDMANAGER_BIN:-$(command -v ndmanager || true)}"
if [ -z "$ND" ] || [ ! -x "$ND" ]; then echo "test_focus_audit: SKIPPED (ndmanager not found)"; exit 0; fi
TMP=$(mktemp -d) || exit 1
trap 'cd /; rm -rf "$TMP"' EXIT
fails=0
check() { if eval "$1"; then echo "  ok:   $2"; else echo "  FAIL: $2"; fails=$((fails + 1)); fi; }

cd "$TMP" || exit 1
cp "$ROOT/templates/template.yaml" rat01.yaml
cat > rat01.ndm.default.pipeline <<'PIPE'
nodes:
  - {id: n1, type: ndm_start, pos: [40, 80]}
  - {id: n2, type: ndm_hipass, pos: [260, 80], params: {filter: butterworth, highPassHz: '800'}}
edges:
  - {from: n1, to: n2}
loops: []
PIPE
export QT_QPA_PLATFORM=offscreen HOME="$TMP/home" XDG_RUNTIME_DIR="$TMP"
NDM_FOCUS_AUDIT_SELFTEST=1 "$ND" --focus-audit rat01.yaml > audit.txt 2> err.txt; rc=$?
page() { awk -v t="== $1" 'index($0, t) == 1 {p = 1; next} /^== / {p = 0} p' audit.txt; }
stop() { page "$1" | grep -n "^ *[0-9][0-9]*  .*$2" | head -n 1 | cut -d: -f1; }   # the line of a stop within its page

check '[ $rc = 0 ]' "the audit exits 0 (exit $rc)"
check 'grep -q "^== in all: 0 problem(s)$" audit.txt' "no problem on any page or in any dialog: $(grep '^== in all' audit.txt)"
[ $fails = 0 ] || grep "^  !" audit.txt | sort | uniq -c | head -n 12
check '[ "$(grep -c "^== page > " audit.txt)" -ge 60 ] && [ "$(grep -c "^== dialog > " audit.txt)" = 5 ]' \
	"every page and the five dialogs were walked ($(grep -c '^== page > ' audit.txt) pages)"
check '[ "$(grep -c "Tab comes in from" audit.txt)" -ge 60 ] && ! grep -q "could not be set" audit.txt' \
	"by pressing Tab, from the list of pages or the tab bar"

check 'page "page > General Information" | grep "^ *1  " | grep -q "QCalendar"' "General information starts at the date"
check '[ "$(page "page > General Information" | grep -c "^ *[0-9][0-9]*  ")" = 4 ]' "and Tab leaves Description and Notes (4 stops)"
check 'page "page > Acquisition System" | grep "^ *1  " | grep -q nbChannelsLineEdit' "Acquisition System starts at the number of channels"
check 'page "page > Unit List" | grep "^ *1  " | grep -q SafeTableWidget' "Units starts at the table"
t=$(stop "page > ndm_gate > Parameters" parameterTable); a=$(stop "page > ndm_gate > Parameters" addButton)
check '[ -n "$t" ] && [ -n "$a" ] && [ "$a" = $((t + 1)) ]' "a plugin's parameter table is followed by its Add button"
h=$(stop "page > PipelineDesignerPage" inspectorSection_parameters); f=$(stop "page > PipelineDesignerPage" inspectorSection_runflow)
check '[ -n "$h" ] && [ -n "$f" ] && [ $((f - h)) -ge 3 ] && ! page "page > PipelineDesignerPage" | sed -n "$((h + 1)),$((f - 1))p" | grep -qv QLineEdit' \
	"Pipeline tab: the node's parameter fields are between the Parameters and Run flow headers"
check 'page "page > PipelineDesignerPage" | sed -n "$((f + 1))p" | grep -q QPlainTextEdit && page "page > PipelineDesignerPage" | sed -n "$((f + 2))p" | grep -q QLineEdit' \
	"and Tab leaves the rows box"
check 'page "page > Spike" | grep "^ *[0-9][0-9]*  " | tail -n 1 | grep -q diffPatternButton' "Spike Groups: the Diff pattern button is the last stop"
check 'page "dialog > Add parameter" | grep -q "\"Cancel\"" && ! page "dialog > Add parameter" | grep -q "^  !"' "the Add-parameter dialog reaches Cancel"

check 'page "selftest > order" | grep -q "^  ! ORDER" && page "selftest > trap" | grep -q "^  ! TRAP" && grep -q "^== selftest: 2 of 2 planted problems found" audit.txt' \
	"NEGATIVE CONTROL: a stop above the one before it and a text box that keeps Tab are reported"

echo
if [ $fails = 0 ]; then echo "test_focus_audit: PASS"; else echo "test_focus_audit: FAIL ($fails)"; exit 1; fi
