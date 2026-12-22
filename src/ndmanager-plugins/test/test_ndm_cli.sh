#!/usr/bin/env bash
# The ndm front end:
#   - `ndm list steps` names every ndm_* step scripts/CMakeLists.txt installs
#     (except the helpers and the deprecated aliases), and only those;
#   - `ndm <step> ...` runs ndm_<step> with the arguments; `ndm help <step>`
#     prints the step's own help; a mistyped step is refused with suggestions;
#   - `ndm init [flat|hierarchy] [session]` writes SESSION.yaml from the project
#     template, with the units databank key for hierarchy; an existing file,
#     a missing directory and a blank in the path are refused;
#   - `ndm configure [session]` starts ndmanager with the session;
#   - `ndm list probes|spikegroups|programs` read the session named after the
#     folder (or given), find probe files as ndm_setupgroups does, and show
#     estimated / template / missing files and where site positions come from;
#   - `ndm list groupids` and the bash completion: steps, a step's options
#     and their values from its usage line, session files, and the session's
#     spike-group numbers for the steps that take a group;
#   - the shared command-line lexicon (cli-lexicon): ndm version / doctor /
#     completion, ndm create = ndm init, --json on every listing (valid JSON,
#     the same steps as the table), -s/--session for the session, exit 2 for
#     a wrong command line.
# Run from anywhere:  bash src/ndmanager-plugins/test/test_ndm_cli.sh
set -u
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SCRIPTS="$(cd "$HERE/../scripts" && pwd)"
python3 -c "import yaml" 2>/dev/null || { echo "SKIPPED: python3 with pyyaml is needed"; exit 0; }
TMP="$(mktemp -d)" || exit 1
trap 'rm -rf "$TMP"' EXIT
fails=0
check() { if eval "$1"; then echo "  [PASS] $2"; else echo "  [FAIL] $2"; fails=$((fails + 1)); fi; }
export PATH="$SCRIPTS:$PATH"
ndm() { bash "$SCRIPTS/ndm" "$@"; }

# ── the step table against the install list ──
installed=$(awk '/^set\(_ndm_scripts/,/^\)/' "$SCRIPTS/CMakeLists.txt" | sed 's/#.*//' | tr ' ' '\n' \
            | grep '^ndm_' | grep -vxE 'ndm_functions|ndm_custody|ndm_extractspikes_sdiff|ndm_extractspikes_stderiv|ndm_pca_stderiv' \
            | sed 's/^ndm_//' | sort -u)
listed=$(ndm list steps | awk '/^  / { print $1 }' | sort)
check '[ -n "$installed" ] && [ "$installed" = "$listed" ]' "ndm list steps = the installed steps"
missing=""
for s in $listed; do [ -f "$SCRIPTS/ndm_$s" ] || missing="$missing $s"; done
check '[ -z "$missing" ]' "every listed step has a script${missing:+ (missing:$missing)}"

# ── help and dispatch ──
ndm help >"$TMP/h" 2>&1; rc=$?
check '[ $rc -eq 0 ] && grep -q "ndm configure" "$TMP/h" && grep -q "estimategeometry" "$TMP/h"' "ndm help: usage and the steps"
ndm >"$TMP/h0" 2>&1
check 'cmp -s "$TMP/h" "$TMP/h0"' "ndm alone = ndm help"
ndm help hipass >"$TMP/a" 2>&1; bash "$SCRIPTS/ndm_hipass" --help >"$TMP/b" 2>&1
check 'cmp -s "$TMP/a" "$TMP/b"' "ndm help hipass = ndm_hipass --help"
ndm ndm_hipass -h >"$TMP/c" 2>&1
check 'cmp -s "$TMP/a" "$TMP/c"' "ndm ndm_hipass -h works too"
( cd "$TMP" && ndm estimategeometry --bogus >"$TMP/d" 2>&1 ); rc=$?
check '[ $rc -ne 0 ] && grep -q "unknown option: --bogus" "$TMP/d" && grep -q "usage: ndm_estimategeometry" "$TMP/d"' \
      "ndm <step> passes the arguments on (the step itself refuses --bogus)"
ndm detctspikes >"$TMP/e" 2>&1; rc=$?
check '[ $rc -eq 2 ] && grep -q "did you mean: detectspikes" "$TMP/e"' "a mistyped step: refused, with suggestions"
ndm functions >/dev/null 2>&1; rc=$?
check '[ $rc -eq 2 ]' "a helper is not a step"
ndm list foo >/dev/null 2>&1; rc=$?
check '[ $rc -eq 2 ]' "ndm list foo: refused"

# ── init ──
TPL="$SCRIPTS/../../../templates/template.yaml"
today=$(date +%Y-%m-%d)
mkdir -p "$TMP/init/rat01" "$TMP/init/sub"
(
cd "$TMP/init" || exit 1
ndm init rat01 >o1 2>&1; echo $? >rc1
grep -v '^  date:' "$TPL" >tpl.nodate; grep -v '^  date:' rat01.yaml >r1.nodate
ndm init rat01 >o2 2>&1; echo $? >rc2
cp rat01.yaml first.copy
ndm init hierarchy --force rat01 >o3 2>&1; echo $? >rc3
ndm init flat sub/day1.yaml >o4 2>&1; echo $? >rc4
cd rat01 && ndm init --hierarchy >../o5 2>&1; echo $? >../rc5
)
I="$TMP/init"
check '[ "$(cat $I/rc1)" = 0 ] && [ -f $I/first.copy ] && grep -q "wrote rat01.yaml" $I/o1' "ndm init rat01 writes rat01.yaml into the current folder, beside rat01/"
check 'cmp -s $I/tpl.nodate $I/r1.nodate && grep -qx "  date: $today" $I/rat01.yaml' "init: the template as it is, comments included, with today's date"
check '! grep -q "^databank:" $I/first.copy && grep -q "layout: flat" $I/o1' "init: flat by default (no databank key)"
check '[ "$(cat $I/rc2)" = 1 ] && grep -q "exists already" $I/o2 && cmp -s $I/first.copy $I/rat01.yaml.prev' "init: an existing file is refused; --force keeps it as .prev"
check '[ "$(cat $I/rc3)" = 0 ] && [ "$(grep -c "^databank: {layout: units, version: 1}$" $I/rat01.yaml)" = 1 ]' "init hierarchy: the units databank key, once"
check '[ "$(python3 "$SCRIPTS/ndm_databank" show "$I/rat01" 2>&1 | head -1 | grep -c "layout units, version 1")" = 1 ]' "init hierarchy: ndm_databank reads the session as units"
check 'python3 -c "import yaml,sys; d=yaml.safe_load(open(sys.argv[1])); assert list(d)[:2]==[\"parameters\",\"databank\"] and d[\"parameters\"][\"version\"]" $I/rat01.yaml' "init hierarchy: the key is after the parameters block, and the file parses"
check '[ "$(cat $I/rc4)" = 0 ] && [ -f $I/sub/day1.yaml ] && ! grep -q "^databank:" $I/sub/day1.yaml && [ ! -e $I/flat.yaml ]' "init flat PATH.yaml: written where the path says, no key"
check '[ "$(cat $I/rc5)" = 0 ] && grep -q "^databank: {layout: units" $I/rat01/rat01.yaml' "init --hierarchy alone: named after the current folder"
# a session called like a layout; refusals
( cd "$TMP/init/sub" && ndm init flat hierarchy >o 2>&1 && ndm init ./flat >>o 2>&1 )
check '[ -f $I/sub/hierarchy.yaml ] && ! grep -q "^databank:" $I/sub/hierarchy.yaml && [ -f $I/sub/flat.yaml ]' "init flat hierarchy / init ./flat: a session named like a layout"
( cd "$TMP/init" && ndm init nodir/x >e1 2>&1; echo $? >erc1; ndm init a b >e2 2>&1; echo $? >erc2
  ndm init --bogus >e3 2>&1; echo $? >erc3; ndm init hierarchy --flat z >e4 2>&1; echo $? >erc4
  ndm init --template none.yaml z >e5 2>&1; echo $? >erc5; : >y.yml; ndm init --force y >e6 2>&1; echo $? >erc6
  mkdir "a b"; cd "a b" && ndm init >../e7 2>&1; echo $? >../erc7 )
check '[ "$(cat $I/erc1)" = 1 ] && [ "$(cat $I/erc2)" = 2 ] && [ "$(cat $I/erc3)" = 2 ] && [ "$(cat $I/erc4)" = 2 ] && [ "$(cat $I/erc5)" = 1 ]' "init: no directory, two sessions, unknown option, two layouts, missing template are refused"
check '[ "$(cat $I/erc6)" = 1 ] && [ ! -e $I/y.yaml ] && [ "$(cat $I/erc7)" = 1 ] && grep -q blank $I/e7 && [ -z "$(ls "$I/a b")" ]' "init: an existing .yml and a path with a blank are refused, nothing written"
check '[ ! -e $I/z.yaml ] && [ -z "$(find $I -name "*.ndmtmp")" ]' "init: a refusal leaves no file"
# a template of one's own: its databank key is kept, or replaced by the layout named
printf 'parameters:\n  version: 1\ndatabank:\n  layout: units\n  version: 1\ngeneralInfo:\n  date: 2020-01-02\n' >"$I/own.yaml"
( cd "$TMP/init" && ndm init --template own.yaml k1 >/dev/null 2>&1; ndm init flat --template own.yaml k2 >/dev/null 2>&1
  NEUROSUITE_SESSION_TEMPLATE=$I/own.yaml ndm init hierarchy k3 >/dev/null 2>&1
  NEUROSUITE_SESSION_TEMPLATE=$I/nope.yaml ndm init k4 >e8 2>&1; echo $? >erc8 )
check 'cmp -s $I/own.yaml $I/k1.yaml' "init --template: a template with a key and a date is copied unchanged"
check '[ "$(grep -c "^databank" $I/k2.yaml)" = 1 ] && grep -qx "databank: {layout: flat, version: 1}" $I/k2.yaml && ! grep -q "^  layout" $I/k2.yaml' "init flat: the template's block-form key becomes flat"
check 'grep -qx "databank: {layout: units, version: 1}" $I/k3.yaml && [ "$(grep -c "^databank" $I/k3.yaml)" = 1 ] && grep -q "date: 2020-01-02" $I/k3.yaml' "init: NEUROSUITE_SESSION_TEMPLATE names the template"
check '[ "$(cat $I/erc8)" = 1 ] && [ ! -e $I/k4.yaml ]' "init: NEUROSUITE_SESSION_TEMPLATE naming no file is refused"
# an install: the template beside ndm under share/
mkdir -p "$TMP/inst2/bin" "$TMP/inst2/share/ndmanager/templates" "$TMP/inst2/w"
cp "$SCRIPTS/ndm" "$TMP/inst2/bin/"; printf 'parameters:\n  version: 1\n# installed\n' >"$TMP/inst2/share/ndmanager/templates/session-template.yaml"
( cd "$TMP/inst2/w" && env -u NEUROSUITE_SESSION_TEMPLATE XDG_DATA_HOME=/nonexistent XDG_DATA_DIRS=/nonexistent bash ../bin/ndm init hierarchy s >/dev/null 2>&1 )
check 'grep -q "^# installed" $TMP/inst2/w/s.yaml && [ "$(sed -n 3p $TMP/inst2/w/s.yaml)" = "databank: {layout: units, version: 1}" ]' "init: an install's template (share/ beside ndm) is found"
grep -q 'RENAME session-template.yaml' "$SCRIPTS/CMakeLists.txt"
check '[ $? -eq 0 ]' "the plugins install the project template for ndm init"

# ── configure ──
mkdir -p "$TMP/bin"
printf '#!/usr/bin/env bash\necho "ndmanager[$#] $*"\n' >"$TMP/bin/ndmanager"; chmod +x "$TMP/bin/ndmanager"
out=$(PATH="$TMP/bin:$PATH" ndm configure rat.yaml)
check '[ "$out" = "ndmanager[1] rat.yaml" ]' "ndm configure rat.yaml starts ndmanager with it"
out=$(PATH="$TMP/bin:$PATH" ndm configure)
check '[ "$out" = "ndmanager[0] " ]' "ndm configure alone: ndmanager opens the folder's session"

# ── list probes / spikegroups / programs on a session folder ──
S="$TMP/rat01"
mkdir -p "$S"
cat >"$S/rat01.yaml" <<'EOF'
acquisitionSystem: {nChannels: 24, samplingRate: 20000}
probes:
  - {probeId: 0, probeFile: rat01.probe.0.probe, channelOffset: 0}
  - {probeId: 1, probeFile: nowhere.probe, channelOffset: 8}
  - {probeId: 2, probeFile: tet.probe, channelOffset: 12}
spikeDetection:
  channelGroups:
    - {channels: [0, 1, 2, 3, 4, 5, 6, 7], probeId: 0, shankIndex: 0, nSamples: 32, peakSampleIndex: 16}
    - {channels: [8, 9, 10, 11], probeId: 1, shankIndex: 0}
    - {channels: [12, 13, 14, 15], probeId: 2, shankIndex: 0}
    - {channels: [16, 17, 18, 20], sitePositions_um: [[0, 0], [0, 20], [0, 40], [0, 60]]}
    - {channels: [{id: 21, skip: 0}, {id: 22, skip: 1}, {id: 23, skip: 0}]}
programs:
  - name: ndm_hipass
    parameters:
      - {name: highPassHz, value: 800}
      - {name: outputExtension, value: ~}
EOF
cat >"$S/rat01.probe.0.probe" <<'EOF'
probeFile:
  model: octrode
  substrate: {material: wire-bundle}
  shanks: {count: 1}
  sites:
    count_per_shank: 8
    layout: octrode
    geometry: [[0, 0], [15, 0], [30, 0], [7, 13], [22, 13], [37, 13], [15, 26], [30, 26]]
    geometry_backup: [[0, 0], [0, 20], [0, 40], [20, 0], [20, 20], [20, 40], [40, 0], [40, 20]]
  estimate:
    0: {date: '2026-11-04', channels: [0, 1, 2, 3, 4, 5, 6, 7]}
EOF
cat >"$S/tet.probe" <<'EOF'
probeFile:
  vendor: general
  model: tetrode
  substrate: {material: wire-bundle}
  shanks: {count: 1}
  sites: {count_per_shank: 4, layout: tetrode, geometry: [[-18, 0], [-6, 0], [6, 0], [18, 0]]}
EOF
( cd "$S" && ndm list probes >"$TMP/p" 2>&1 ); rc=$?
check '[ $rc -eq 0 ] && grep -q "rat01.yaml: 3 probe(s)" "$TMP/p"' "list probes: the folder's session"
check 'grep -E "^  0 .*estimated 2026-11-04; geometry_backup" "$TMP/p" >/dev/null && grep -E "^  0 .* 1/0 " "$TMP/p" >/dev/null' \
      "... an estimated file, its backup and the group on it"
check 'grep -E "^  1 .*not found" "$TMP/p" >/dev/null' "... a missing file"
check 'grep -E "^  2 .*template" "$TMP/p" >/dev/null' "... a wire-bundle template"
( cd "$TMP" && ndm list spikegroups rat01/rat01.yaml >"$TMP/g" 2>&1 ); rc=$?
check '[ $rc -eq 0 ] && grep -q "5 spike group(s)" "$TMP/g"' "list spikegroups: a session given by path"

# ── list clusters: the sorts on disk, one sort's clusters ──
mkdir -p "$TMP/cl/rat07/units/probe_0000/spk_group_0002"
printf 'acquisitionSystem: {samplingRate: 1000}\n' >"$TMP/cl/rat07.yaml"
python3 - "$TMP/cl/rat07" <<'PY'
import sys
import numpy as np
d = sys.argv[1]
def clu(path, labels):
    np.array([len(set(labels)), *labels], "<i4").tofile(path)
clu(d + "/rat07.clu.stderiv.1.final", [0] + [1] * 3 + [2] * 5 + [9] * 11)     # 20 spikes
clu(d + "/rat07.clu.stderiv.1", [2] * 20)
clu(d + "/rat07-es1.clu.stderiv.1.r1", [3] * 4)
clu(d + "/rat07x.clu.stderiv.1.final", [5] * 7)                               # another session
clu(d + "/units/probe_0000/spk_group_0002/rat07.clu.stderiv.2.final", [4] * 6)
clu(d + "/rat07.clu.stderiv.1.final.prev", [2] * 20)
(np.arange(20, dtype="<i8") * 100).tofile(d + "/rat07.res.cmstd.1")           # 1.9 s at 1 kHz
open(d + "/rat07.clu.3", "w").write("2\n1\n5\n5\n")                          # the old text form
PY
( cd "$TMP/cl" && ndm list clusters rat07 --json >"$TMP/cj"; ndm list clusters rat07 >"$TMP/ct"
  ndm list clusters rat07 -g 1 --stage final >"$TMP/c1"; ndm list clusters rat07 --group=3 --json >"$TMP/c3"
  ndm list clusters rat07 -g 8 >"$TMP/c8"; ndm list clusters rat07 -g two >"$TMP/cx" 2>&1; echo $? >"$TMP/cxrc" )
check 'python3 - "$TMP/cj" <<PY
import json, sys
r = {(q["session"], q["group"], q["stage"]): (q["spikes"], {c["cluster"]: c["spikes"] for c in q["clusters"]}) for q in json.load(open(sys.argv[1]))}
assert r[("rat07", 1, "final")] == (20, {0: 1, 1: 3, 2: 5, 9: 11}), r
assert r[("rat07", 2, "final")] == (6, {4: 6}) and r[("rat07-es1", 1, "r1")] == (4, {3: 4}), r
assert r[("rat07", 3, "")] == (3, {1: 1, 5: 2}) and len(r) == 5, r
PY' "list clusters --json: every sort of the session, its derived recordings, a databank group folder and the text form; no other session, no .prev"
check 'grep -Eq "^  rat07 +1 +stderiv +final +20 +2 +1 +3 +8 " "$TMP/ct" && [ "$(grep -c "^  rat07" "$TMP/ct")" = 5 ]' "list clusters: a row per sort (spikes, clusters above 1, in 0, in 1, median)"
check 'grep -Eq "^  9 +11 +55.0 +5.79" "$TMP/c1" && grep -Eq "^  1 +3 +15.0 .*noise" "$TMP/c1" && ! grep -q median "$TMP/c1"' "list clusters -g 1 --stage final: the clusters of that sort, share and rate"
check 'grep -q "no .clu found for group 8" "$TMP/c8"' "list clusters: nothing for that group is said"
check '[ "$(cat "$TMP/cxrc")" = 2 ] && grep -q "is a number" "$TMP/cx"' "NEGATIVE CONTROL: -g two is refused, exit 2"
check 'grep -E "^  1 +0-7 +8 +32 +16 .*probe file \(estimated 2026-11-04\)" "$TMP/g" >/dev/null' "... channels, window, estimated geometry"
check 'grep -E "^  2 .*nowhere.probe not found" "$TMP/g" >/dev/null' "... a probe file not found"
check 'grep -E "^  3 .*probe file \(template\)" "$TMP/g" >/dev/null' "... a template"
check 'grep -E "^  4 +16-18,20 .*sitePositions_um" "$TMP/g" >/dev/null' "... channel ranges and inline positions"
check 'grep -E "^  5 +21-23 .* none +22$" "$TMP/g" >/dev/null' "... no geometry, a skipped channel"
( cd "$S" && ndm list programs >"$TMP/r" 2>&1 )
check 'grep -q "ndm_hipass  (1 of 2 parameters set)" "$TMP/r" && grep -q "highPassHz = 800" "$TMP/r"' "list programs: the values set"
( cd "$S" && ndm list programs | head -1 >/dev/null ) 2>"$TMP/pipe"
check '! grep -q Traceback "$TMP/pipe"' "a closed pipe (| head) is quiet"
( cd "$TMP" && ndm list probes >"$TMP/n" 2>&1 ); rc=$?
check '[ $rc -ne 0 ] && grep -q "no session given and no" "$TMP/n"' "no session in the folder: a clear error"

# ── group numbers and tab completion ──
( cd "$S" && ndm list groupids >"$TMP/ids" 2>&1 )
check '[ "$(cut -f1 "$TMP/ids" | tr "\n" " ")" = "1 2 3 4 5 " ] && grep -qxF "$(printf "4\t16-18,20")" "$TMP/ids"' \
      "list groupids: one number and channel range per group"
# The completion finds ndm and the steps on PATH as executables, as installed.
mkdir -p "$TMP/inst"
cp "$SCRIPTS"/ndm "$SCRIPTS"/ndm_* "$SCRIPTS"/*.py "$TMP/inst/" 2>/dev/null
chmod +x "$TMP/inst"/*
: >"$S/rat01.fil"; : >"$S/rat01.lfp"
comp() {   # comp WORD... : the completions of the last word, space-separated
    ( cd "$S" && PATH="$TMP/inst:$PATH" bash -c '
        shopt -s extglob
        source "$1"; shift
        COMP_WORDS=("$@"); COMP_CWORD=$(($# - 1)); COMPREPLY=()
        _ndm
        [ ${#COMPREPLY[@]} -gt 0 ] && printf "%s\n" "${COMPREPLY[@]}" | sort | tr "\n" " "' _ "$SCRIPTS/ndm.bash-completion" "$@" )
}
check '[ "$(comp ndm klusta)" = "klustakwik " ]' "completion: a step"
check '[ "$(comp ndm list cl)" = "clusters " ] && S="$TMP/cl" && [ "$(comp ndm list clusters rat07 --stage f)" = "final " ] && [ "$(comp ndm list clusters rat07 -g "")" = "1 2 3 " ]' "completion: list clusters, the stages and groups of the session's sorts"
S="$TMP/rat01"
check '[ "$(comp ndm klustakwik "")" = "1 2 3 4 5 rat01.yaml " ]' "completion: a group step offers the session and its groups"
check '[ "$(comp ndm pca rat01 "")" = "1 2 3 4 5 " ]' "completion: groups after the session"
check '[ -z "$(comp ndm pca rat01 3 "")" ]' "completion: one group only"
check '[ "$(comp ndm applydrift rat01 1 2 "")" = "1 2 3 4 5 " ]' "completion: target groups repeat (applydrift)"
check '[ "$(comp ndm hipass "")" = "rat01.yaml " ]' "completion: a step without groups offers the session only"
check '[ "$(comp ndm estimategeometry -)" = "--estimate-known --force --help --input-extension --layout --wire-diameter-um " ]' \
      "completion: a step's options, from its usage line"
check '[ "$(comp ndm detectspikes --m)" = "--method --method-order " ]' "completion: options parsed in ndm_functions (detect/extract)"
check '[ "$(comp ndm estimategeometry --layout "")" = "bundle free " ]' "completion: an option's choices"
check '[ "$(comp ndm klustakwik --method "")" = "cmstd sdiff standard stderiv stderivex " ]' "completion: --method"
check '[ "$(comp ndm pca 2 --method-order "")" = "0 1 2 3 " ]' "completion: --method-order"
x=$(comp ndm estimategeometry --input-extension "")
check 'printf "%s\n" $x | grep -qx fil && printf "%s\n" $x | grep -qx lfp && ! printf "%s\n" $x | grep -qx yaml' \
      "completion: --input-extension from the session's files (not the parameter file)"
check '! grep -ohE "usage: [^\"]*" "$SCRIPTS"/ndm_* "$SCRIPTS"/ndm_functions | grep -qE -- "--[a-z]+[A-Z]"' \
      "the steps' usage lines spell options in kebab-case (the camelCase forms are aliases)"
check '[ "$(comp ndm help locali)" = "localise " ]' "completion: help <step>"
check '[ "$(comp ndm ini)" = "init " ]' "completion: init"
mkdir -p "$S/dayfolder"
check '[ "$(comp ndm init "" | tr " " "\n" | grep -cxE "flat|hierarchy|dayfolder")" = 3 ]' "completion: init offers the layouts and the folders"
check '[ "$(comp ndm init flat "" | tr " " "\n" | grep -cxE "flat|hierarchy")" = 0 ] && comp ndm init flat "" | grep -qw dayfolder' "completion: after the layout, the folders only"
check '[ "$(comp ndm conf)" = "configure " ] && [ "$(comp ndm list sp)" = "spikegroups " ] && [ "$(comp ndm status --sh)" = "--short " ]' "completion: the fixed words (configure, list targets, status options)"
check '[ "$(comp ndm init --h)" = "--help --hierarchy " ]' "completion: init's options"

# ── the command-line lexicon ──
cd "$TMP"
ndm version > v.txt; rc=$?
check '[ $rc -eq 0 ] && grep -q "^neurosuite-3 [0-9]" v.txt && grep -q "contract" v.txt' "ndm version"
check 'ndm version --json | python3 -c "import json,sys; d=json.load(sys.stdin); assert d[\"version\"] and d[\"contract\"]"' "ndm version --json"
ndm version --bogus > /dev/null 2>&1; rc=$?
check '[ $rc -eq 2 ]' "ndm version --bogus: exit 2 (control)"
check 'ndm doctor --json | python3 -c "import json,sys; d=json.load(sys.stdin); assert d[\"checks\"] and \"problems\" in d"' "ndm doctor --json"
check 'ndm doctor | grep -q "the steps: all"' "ndm doctor finds every step"
check 'ndm completion bash | bash -n && ndm completion bash | head -1 | grep -q "completion for neurosuite-3 [0-9].* (ndm)"' \
      "ndm completion bash: a script, stamped with the version"
command -v zsh >/dev/null && check 'ndm completion zsh | zsh -n' "ndm completion zsh"
check 'HOME="$TMP/home" XDG_DATA_HOME= SHELL=/bin/bash ndm install completion -n | grep -q "would write $TMP/home/.local/share/bash-completion/completions/ndm" && [ ! -e "$TMP/home" ]' \
      "ndm install completion -n writes nothing"
check 'HOME="$TMP/home" XDG_DATA_HOME= SHELL=/bin/bash ndm completion install -n 2>&1 >/dev/null | grep -q "is now .ndm install completion." && [ ! -e "$TMP/home" ]' \
      "ndm completion install (the old form): works, with a note"
ndm install plugins > /dev/null 2>&1; rc=$?
check '[ $rc -eq 2 ]' "ndm install plugins: exit 2 (control)"
mkdir -p "$TMP/oh"; printf '%s\n' "# ndm tab completion (added by \`ndm completion install\`)" ". x" > "$TMP/oh/.bashrc"
HOME="$TMP/oh" XDG_DATA_HOME="$TMP/oh/data" SHELL=/bin/bash ndm install completion > /dev/null 2>&1
check '[ "$(grep -c "ndm tab completion" "$TMP/oh/.bashrc")" = 1 ]' "a line from the old form counts: no second one"
# -s/--session for a step: ndm puts the session where the step takes it (a stub step prints its arguments)
mkdir -p "$TMP/stub"
for st in zzecho databank gate; do
    printf '#!/usr/bin/env bash\nprintf "%%s|" "$@"\n' > "$TMP/stub/ndm_$st"; chmod +x "$TMP/stub/ndm_$st"
done
sp() { PATH="$TMP/stub:$PATH" ndm "$@"; }
check '[ "$(sp zzecho -s rat.yaml 3 --force)" = "rat.yaml|3|--force|" ]' "ndm STEP -s S: the session first"
check '[ "$(sp zzecho 3 --session=rat.yaml)" = "rat.yaml|3|" ]' "ndm STEP --session=S"
check '[ "$(sp zzecho 3 -- -s x)" = "3|--|-s|x|" ]' "ndm STEP: -s after -- is the program's"
check '[ "$(sp zzecho 3 --force)" = "3|--force|" ]' "ndm STEP without -s: the arguments unchanged (control)"
cp "$SCRIPTS/ndm" "$TMP/stub/ndm"            # beside the stubs: a step beside ndm is found first
check '[ "$(bash "$TMP/stub/ndm" databank show -s rat.yaml)" = "show|rat.yaml|" ]' \
      "ndm databank VERB -s S: the session after the verb"
check '[ "$(bash "$TMP/stub/ndm" gate --list -s rat.yaml)" = "--list|rat.yaml|" ]' "ndm gate ... -s S: the session last"
sp zzecho -s > /dev/null 2>&1; rc=$?
check '[ $rc -eq 2 ]' "ndm STEP -s without a session: exit 2"
check '! grep -l "usage: [^\"]*\[parameter-file\]" "$SCRIPTS"/ndm_* > /dev/null' "the steps' usage lines say [session]"
check '[ "$(ndm list steps --json | python3 -c "import json,sys; print(len(json.load(sys.stdin)))")" = "$(ndm list steps | grep -c "^  ")" ]' \
      "ndm list steps --json: the same steps as the table"
mkdir -p "$TMP/lx/rat02"; cd "$TMP/lx"
ndm create -s rat02.yaml > /dev/null 2>&1
check '[ -f rat02.yaml ]' "ndm create -s SESSION = ndm init SESSION"
check 'ndm list programs -s rat02.yaml --json | python3 -c "import json,sys; assert isinstance(json.load(sys.stdin), list)"' \
      "ndm list programs -s SESSION --json"
check 'ndm list spikegroups --session=rat02.yaml --json | python3 -c "import json,sys; assert isinstance(json.load(sys.stdin), list)"' \
      "ndm list spikegroups --session=SESSION --json"
ndm list programs -s > /dev/null 2>&1; rc=$?
check '[ $rc -eq 2 ]' "-s without a session: exit 2"
check '[ "$(comp ndm ver)" = "version " ] && [ "$(comp ndm completion "")" = "bash zsh " ]' "completion: version, completion's words"
check '[ "$(comp ndm inst)" = "install " ] && [ "$(comp ndm install "")" = "completion " ] && [ "$(comp ndm install completion --sh)" = "--shell " ]' \
      "completion: ndm install completion"
cd "$HERE"

[ $fails -eq 0 ] && { echo "OK (0 failures)"; exit 0; }
echo "FAILED ($fails)"; exit 1
