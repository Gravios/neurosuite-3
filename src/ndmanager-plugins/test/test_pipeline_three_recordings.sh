#!/usr/bin/env bash
# The shipped pipeline files and the recording-size files on disk (.dat and .fil):
# three at most at every step -- the raw recording, the newest cleaned one and the
# .fil of the round that is being sorted -- and no .fil once the pipeline is done.
#
# Layout: rat01.yaml and rat01.ndm.default.pipeline (a copy of a file in
# templates/pipelines) beside the directory rat01/.  ndm_start, ndm_pipeline.py,
# ndm_gate and ndm_lineage are the real ones.  The steps are stand-ins that do
# with those files what the real steps do, and log the ones on disk as they end:
#   ndm_extractemg   makes rat01-e.dat, a copy (the raw recording stays);
#   ndm_hipass       makes <base>.fil;
#   ndm_stripdat     carries <base>.dat on as <base>s<r>.dat (in place) and
#                    removes <base>.fil (retireFil);
#   ndm_fiber-kit    as the rounds' merge (FK_ROUNDS_DO=merge) makes round 1's
#                    .fil again, as fiber-kit's merge does through `ndm_lineage
#                    refil` -- unless its overrides say FK_ROUNDS_REFIL=off;
#   every other step leaves them alone.
#
#   * each shipped file runs to its end through its gates; three such files at
#     most are on disk after any step; the merge runs on round 2's base while
#     that round's .fil is there, and leaves the files as they were; at the end
#     the raw recording and the last cleaned one are left, and no .fil;
#   * NEGATIVE CONTROL: with FK_ROUNDS_REFIL=off taken off the merge node, the
#     merge leaves four (round 1's .fil is back), and that .fil is left at the
#     end;
#   * a file with a last pass after its loop (a strip outside the loop, as in
#     two-round-cluster-morpho.pipeline): the pass filters the base the last
#     round made (three files), its strip carries the recording on once more
#     and removes that .fil (two), and the LFP is made from the base it made;
#     NEGATIVE CONTROL: with the pass's nodes disabled none of its steps runs
#     and the LFP is made from the last round's base.
set -u
SCRIPTS="$(cd "$(dirname "$0")/../scripts" && pwd)"
FILES="$(cd "$(dirname "$0")/../../.." && pwd)/templates/pipelines"
python3 -c "import yaml" 2>/dev/null || { echo "SKIPPED: python3 with pyyaml is needed"; exit 0; }
TMP=$(mktemp -d) || exit 1
trap 'cd /; rm -rf "$TMP"' EXIT
fails=0
check() { if [ "$1" = 0 ]; then echo "  ok:   $2"; else echo "  FAIL: $2"; printf '%s\n' "${3:-}" | tail -40 | sed 's/^/        /'; fails=$((fails+1)); fi; }

mkdir -p "$TMP/bin"
export LOG="$TMP/log"
stub() {   # name [what the step does with the files, before those on disk are logged]
	cat > "$TMP/bin/$1" <<SH
#!/usr/bin/env bash
source ndm_functions
program=\$(basename \$0)
session=\$1
${2:-}
echo "\${NDM_NODE:-none} \$program \$(basename \$session) | \$(cd "\$(dirname "\$session")" && ls | grep -E '\\.(dat|fil)\$' | tr '\\n' ' ')" >> "\$LOG"
exit 0
SH
	chmod +x "$TMP/bin/$1"
}
for s in ndm_detectspikes ndm_extractspikes ndm_pca ndm_klustakwik ndm_lfp; do stub $s; done
stub ndm_hipass 'cp "$session.dat" "$session.fil"'
stub ndm_extractemg 'c=$(ndm_lineage current "$session") || exit 1; [[ "$c" == "$session-e"* ]] && exit 0; cp "$session.dat" "$session-e.dat"; ndm_lineage record "$session-e" --parent "$session" --step ndm_extractemg --code e; ndm_lineage ensure-yaml "$session-e" >/dev/null'
stub ndm_stripdat 'r=$(read_script_parameter $session round); [ -n "$r" ] || r=${NDM_ROUND:-}; o=$(ndm_lineage strip-target "$session" $r) || exit 1; mv "$session.dat" "$o.dat"; rm -f "$session.fil"; ndm_lineage record "$o" --parent "$session" --step ndm_stripdat --code "s${o##*s}" --in-place; ndm_lineage ensure-yaml "$o" >/dev/null'
stub ndm_fiber-kit 'ov=$(read_script_parameter $session profileOverrides); case "$ov" in *FK_ROUNDS_DO=merge*) case "$ov" in *FK_ROUNDS_REFIL=off*) ;; *) cp "$session.dat" "${session%s[0-9]*}.fil" ;; esac ;; esac'

export PATH="$TMP/bin:$SCRIPTS:$PATH"
start() { bash "$SCRIPTS/ndm_start" "$@" 2>&1 </dev/null; }
gate() { bash "$SCRIPTS/ndm_gate" "$@" 2>&1; }

# run FILE: a fresh session, the pipeline file run to its end, every gate released as
# the run reaches it.  RC and OUT are the last run's; LOG has a line per step.
run() {
	W=$(mktemp -d "$TMP/w.XXXX") || exit 1; cd "$W" || exit 1
	cat > rat01.yaml <<'EOF'
generalInfo:
  date: ~
acquisitionSystem: {nBits: 16, nChannels: 4, samplingRate: 20000}
programs:
  - name: ndm_start
    parameters:
      - {name: wideband, value: false}
      - {name: events, value: false}
      - {name: video, value: false}
      - {name: concatenation, value: false}
      - {name: spikes, value: false}
      - {name: lfp, value: false}
      - {name: log, value: false}
EOF
	cp "$1" rat01.ndm.default.pipeline
	mkdir rat01 && head -c 8000 /dev/urandom > rat01/rat01.dat
	: > "$LOG"
	local n=0 key
	while :
	do
		OUT=$(start rat01); RC=$?
		[ $RC = 12 ] || break
		key=$(printf '%s\n' "$OUT" | sed -n 's/.*Paused at gate \([^ :]*\).*/\1/p' | tail -1)
		[ -n "$key" ] && gate --release "$key" rat01 >/dev/null || break
		n=$((n+1)); [ $n -lt 8 ] || break
	done
}
most() { awk -F' [|] ' '{ n = split($2, a, " "); if (n > m) m = n } END { print m + 0 }' "$LOG"; }
on_disk() { (cd "$W/rat01" && ls | grep -E '\.(dat|fil)$' | tr '\n' ' '); }
merge_of() { python3 -c '
import sys, yaml
d = yaml.safe_load(open(sys.argv[1]))
print(next(n["id"] for n in d["nodes"] if n["type"] == "ndm_fiber-kit"
           and "FK_ROUNDS_DO=merge" in str((n.get("params") or {}).get("profileOverrides", ""))))' "$1"; }
# pass_of FILE [OUT]: the ids of the nodes of the last pass -- the signal steps outside the
# loops, when a strip is among them -- in the file's order; with OUT, also writes the file
# with those nodes disabled.
pass_of() { python3 -c '
import sys, yaml
d = yaml.safe_load(open(sys.argv[1]))
inside = {m for lp in d.get("loops") or [] for m in lp["nodes"]}
ids = [n["id"] for n in d["nodes"] if n["id"] not in inside
       and n["type"] in ("ndm_hipass", "ndm_detectspikes", "ndm_extractspikes", "ndm_stripdat")]
if not any(n["type"] == "ndm_stripdat" for n in d["nodes"] if n["id"] in ids):
    ids = []
if len(sys.argv) > 2:
    for n in d["nodes"]:
        if n["id"] in ids:
            n["enabled"] = False
    open(sys.argv[2], "w").write(yaml.safe_dump(d, sort_keys=False))
print(" ".join(ids))' "$@"; }
# lfp_base FILE: the base the plan makes the LFP from, as a file name's stem
lfp_base() { python3 "$SCRIPTS/ndm_pipeline.py" plan "$1" | python3 -c '
import sys, json
steps = [json.loads(ln) for ln in sys.stdin if ln.startswith("{")]
print("rat01-" + next(s["base"] for s in steps if s["type"] == "ndm_lfp"))'; }

for f in "$FILES"/two-round-*.pipeline      # the cleaning pipelines; the others make no recording
do
	name=$(basename "$f"); merge=$(merge_of "$f")
	run "$f"
	[ $RC = 0 ] && [ "$(most)" = 3 ]
	check $? "$name: run to its end; three recording-size files at most after any step ($(most))" "rc=$RC
$OUT
$(cat "$LOG")"
	grep -q "^$merge@r2 ndm_fiber-kit rat01-es1 | rat01-es1.dat rat01-es1.fil rat01.dat $" "$LOG"
	check $? "... the merge ($merge) runs on round 2's base with that round's .fil on disk, and makes no other" "$(grep ndm_fiber-kit "$LOG")"
	last=$(on_disk); lfp=$(lfp_base "$f")
	[ "$last" = "$lfp.dat rat01.dat " ] && grep -q " ndm_lfp $lfp | $lfp.dat rat01.dat $" "$LOG"
	check $? "... at the end the raw recording and the last cleaned one, $lfp.dat, from which the LFP is made, and no .fil ($last)" "$(cat "$LOG")"

	sed 's/; FK_ROUNDS_REFIL=off//' "$f" > "$TMP/refil.pipeline"
	run "$TMP/refil.pipeline"
	[ $RC = 0 ] && ! cmp -s "$f" "$TMP/refil.pipeline" && [ "$(most)" = 4 ] \
		&& grep -q "^$merge@r2 ndm_fiber-kit rat01-es1 | rat01-e.fil rat01-es1.dat rat01-es1.fil rat01.dat $" "$LOG" \
		&& [[ "$(on_disk)" == rat01-e.fil\ * ]]
	check $? "NEGATIVE CONTROL: without FK_ROUNDS_REFIL=off the merge leaves four, and round 1's .fil stays to the end ($(on_disk))" "rc=$RC
$(cat "$LOG")"

	last_pass=$(pass_of "$f")
	[ -n "$last_pass" ] || continue
	run "$f"
	first=${last_pass%% *}; strip=${last_pass##* }
	[ $RC = 0 ] && [ "$lfp" = rat01-es1s2s3 ] \
		&& grep -q "^$first ndm_hipass rat01-es1s2 | rat01-es1s2.dat rat01-es1s2.fil rat01.dat $" "$LOG" \
		&& grep -q "^$strip ndm_stripdat rat01-es1s2 | rat01-es1s2s3.dat rat01.dat $" "$LOG" \
		&& [ "$(grep -c -E "^($(echo $last_pass | tr ' ' '|')) " "$LOG")" = "$(echo $last_pass | wc -w)" ]
	check $? "$name: the last pass ($last_pass) filters rat01-es1s2 (three files); its strip carries the recording on as rat01-es1s2s3.dat and removes that .fil (two)" "rc=$RC
$(cat "$LOG")"
	pass_of "$f" "$TMP/nopass.pipeline" >/dev/null
	run "$TMP/nopass.pipeline"
	[ $RC = 0 ] && ! grep -q -E "^($(echo $last_pass | tr ' ' '|')) " "$LOG" \
		&& grep -q " ndm_lfp rat01-es1s2 | rat01-es1s2.dat rat01.dat $" "$LOG" && [ "$(on_disk)" = "rat01-es1s2.dat rat01.dat " ]
	check $? "NEGATIVE CONTROL: with the pass's nodes disabled none of its steps runs, and the LFP is made from rat01-es1s2 ($(on_disk))" "rc=$RC
$(cat "$LOG")"
done

echo "test_pipeline_three_recordings: $([ $fails = 0 ] && echo PASS || echo "FAIL ($fails)")"
[ $fails = 0 ]
