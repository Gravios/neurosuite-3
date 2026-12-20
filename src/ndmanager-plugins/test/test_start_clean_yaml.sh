#!/usr/bin/env bash
# ndm_start and ndm_clean on YAML only (their XML branches are gone).
#
# ndm_start, a pipeline with no step (ndm_start alone), a dated folder:
#   * the template's generalInfo date is set from the folder name;
#   * run again on the folder: the folder's YAML differs only in its date line, so no "modified"
#     warning -- the diff that checks it split its pattern and always failed, so every re-run warned
#     and stopped on `mv -i`;
#   * NEGATIVE CONTROL: the folder's YAML edited (nChannels) -> the warning;
#   * a template with only TPL.xml is refused with "ndm xml2yaml TPL.xml";
#   * NEGATIVE CONTROL: without a pipeline file nothing is run or set up: exit 11, the file
#     named, no folder YAML -- the session file's programs: list is not a pipeline.
# ndm_clean in a folder of per-session files:
#   * parameterFiles (default true) deletes the per-session .yaml/.yml, keeps SESSION.yaml, and
#     leaves a legacy .xml alone;
#   * NEGATIVE CONTROL: parameterFiles: false keeps them; its old name xml: false does too.
set -u
SCRIPTS="$(cd "$(dirname "$0")/../scripts" && pwd)"
TMP=$(mktemp -d) || exit 1
trap 'cd /; rm -rf "$TMP"' EXIT
fails=0
check() { if [ "$1" = 0 ]; then echo "  ok:   $2"; else echo "  FAIL: $2"; echo "$3" | tail -6 | sed 's/^/        /'; fails=$((fails+1)); fi; }
run() { (cd "$1" && shift && PATH="$SCRIPTS:$PATH" bash "$@" 2>&1 </dev/null); }

cd "$TMP"
cat > tpl.yaml <<'EOF'
generalInfo:
  date: ~
acquisitionSystem: {nBits: 16, nChannels: 4, samplingRate: 20000}
programs:
  - name: ndm_start
    parameters: []
EOF
# ndm_start runs a pipeline and nothing else: one with ndm_start alone has no
# step, and still sets up the folder
printf 'nodes:\n  - {id: n1, type: ndm_start}\nedges: []\n' > tpl.ndm.default.pipeline
mkdir rat-20120316
out=$(run . "$SCRIPTS/ndm_start" tpl.yaml rat-20120316); rc=$?
[ $rc = 0 ] && grep -q "^  date: 2012-03-16$" rat-20120316/rat-20120316.yaml
check $? "the folder's YAML is the template, its date from the folder name" "$out"
out=$(run . "$SCRIPTS/ndm_start" tpl.yaml rat-20120316); rc=$?
[ $rc = 0 ] && ! echo "$out" | grep -q "modified since"
check $? "re-run: only the date line differs, no 'modified' warning" "$out"
f=rat-20120316/rat-20120316.yaml; sed 's/nChannels: 4/nChannels: 8/' "$f" > "$f.new" && mv "$f.new" "$f"
out=$(run . "$SCRIPTS/ndm_start" tpl.yaml rat-20120316)
echo "$out" | grep -q "modified since last batch processing"
check $? "NEGATIVE CONTROL: the folder's YAML edited: the warning" "$out"
mkdir np && cp tpl.yaml np/np.yaml && mkdir np/rat-20120317
printf '  - name: ndm_lfp\n    parameters: []\n' >> np/np.yaml
out=$(run np "$SCRIPTS/ndm_start" np.yaml rat-20120317); rc=$?
[ $rc = 11 ] && echo "$out" | grep -q "no pipeline to run: 'np.ndm.default.pipeline'" && [ ! -e np/rat-20120317/rat-20120317.yaml ]
check $? "NEGATIVE CONTROL: without a pipeline file nothing is run or set up (exit 11, the file named)" "rc=$rc
$out"
mkdir x && echo '<parameters/>' > x/old.xml
out=$(run x "$SCRIPTS/ndm_start" old.xml); rc=$?
[ $rc = 1 ] && echo "$out" | grep -q "ndm xml2yaml old.xml"
check $? "a template with only old.xml is refused, naming ndm xml2yaml" "$out"

clean_dir() {   # name  ndm_clean-parameter-lines
    mkdir -p "$1" && cd "$1"
    printf 'acquisitionSystem: {nBits: 16, nChannels: 4, samplingRate: 20000}\nprograms:\n  - name: ndm_clean\n    parameters:\n      - {name: wideband, value: false}\n      - {name: hipass, value: false}\n%s' "$2" > "$1.yaml"
    : > "$1-a.yaml"; : > "$1-b.yml"; : > "$1-c.xml"; : > "$1.xml"
    cd ..
}
clean_dir d1 ""
out=$(run d1 "$SCRIPTS/ndm_clean"); 
[ -f d1/d1.yaml ] && [ ! -e d1/d1-a.yaml ] && [ ! -e d1/d1-b.yml ] && [ -f d1/d1-c.xml ] && [ -f d1/d1.xml ]
check $? "ndm_clean: per-session .yaml/.yml deleted, SESSION.yaml kept, the .xml files left alone" "$out
$(ls d1)"
clean_dir d2 "      - {name: parameterFiles, value: false}
"
out=$(run d2 "$SCRIPTS/ndm_clean")
[ -f d2/d2-a.yaml ] && [ -f d2/d2-b.yml ]
check $? "NEGATIVE CONTROL: parameterFiles: false keeps them" "$out"
clean_dir d3 "      - {name: xml, value: false}
"
out=$(run d3 "$SCRIPTS/ndm_clean")
[ -f d3/d3-a.yaml ] && [ -f d3/d3-b.yml ]
check $? "its old name, xml: false, keeps them too" "$out"

[ $fails = 0 ] && echo PASSED || { echo "FAILED ($fails)"; exit 1; }
