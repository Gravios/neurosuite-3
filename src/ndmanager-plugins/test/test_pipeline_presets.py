#!/usr/bin/env python3
"""The Pipeline tab's presets that are whole pipeline files (templates/pipelines).

  - the Preset combo lists the shipped files by their comment's first sentence, after the built-in chains;
  - choosing one brings its nodes, rows, loops and table, the file's comment with them, and Undo brings the
    graph before it back; Save writes the session's own file and never the template;
  - every shipped file is one ndm_start takes (ndm_pipeline.py check), and saving it as loaded keeps its plan;
  - the cluster-morpho pipeline: the profile, rounds reading fc_cluster_final, round 1 subtracting the sort the
    gate recorded;
  - in every shipped file the strip of the last round, and of no other, has stripRest windows;
  - in every shipped file the loop's strip takes the whole spike out (lowPart, which needs knn mode), and no
    strip without a sort has it;
  - the cluster-morpho pipeline's last pass: after the loop a high-pass, a detection, an extraction and a strip
    on the base the last round made, the strip without a sort (cluStage base, allowNoClusters yes) and in the
    next round, the LFP on the base it makes;
    NEGATIVE CONTROL: with those four nodes disabled the LFP is made from the last round's base;
  - in every shipped file the rounds' merge comes before the last round's strip, whatever order the file lists its
    nodes in (the strip retires the .fil the merge cuts records from);
    NEGATIVE CONTROL: without the edge between them the order is the order of the list;
  - in every shipped file the rounds' merge, and no other node, has FK_ROUNDS_REFIL=off: it makes no .fil again
    (test_pipeline_three_recordings.sh runs the files and counts the recordings);
  - the new fiber-kit run: start, one sort (profile cluster-gates, a prefix, on <session>-e), a gate that records
    no sort; NEGATIVE CONTROL: without the node's base it runs on the session itself;
  - the rules for "every shipped file" above are for the files with rounds (the cleaning pipelines);
  - NEGATIVE CONTROLS: a name that is no preset is refused; with an empty folder only the chains are listed.

Needs the ndmanager binary (NDMANAGER_BIN, set by ctest, else on PATH); SKIPPED without it.
"""
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import yaml

HERE = Path(__file__).resolve().parent
FILES = HERE.parents[2] / "templates" / "pipelines"
CHECKER = HERE.parent / "scripts" / "ndm_pipeline.py"
OWN = ("nodes:\n  - {id: n1, type: ndm_start, pos: [40, 40]}\n"
       "  - {id: n2, type: ndm_hipass, pos: [300, 40], params: {highPassHz: '800'}}\nedges:\n  - {from: n1, to: n2}\n")
fails = 0


def check(what, ok, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    if not ok and detail:
        print("        " + str(detail)[-1500:].replace("\n", "\n        "))
    fails += not ok


def plan(path):
    """What the file says, without the places of its nodes."""
    d = yaml.safe_load(Path(path).read_text())
    nodes = {n["id"]: (n["type"], {k: str(v) for k, v in (n.get("params") or {}).items() if v not in (None, "")},
                       [{k: str(v) for k, v in r.items() if v not in (None, "")} for r in n.get("rows") or []],
                       str(n.get("rounds") or ""))
             for n in d["nodes"]}
    loops = [(x["id"], int(x["rounds"]), sorted(x["nodes"]),
              {k: [str(v) for v in q] for k, q in (x.get("table") or {}).items()}) for x in d.get("loops") or []]
    return nodes, sorted((e["from"], e["to"], int(e.get("row") or 0)) for e in d["edges"]), loops


def in_loop(doc):
    """The ids of the nodes a pipeline file's loops hold."""
    return {m for lp in doc.get("loops") or [] for m in lp["nodes"]}


def merge_and_strip(doc):
    """The rounds' merge node and the rounds' strip node of a pipeline file (the strip in the loop; one after
    the loop is the last pass's)."""
    merge = next(n["id"] for n in doc["nodes"] if n["type"] == "ndm_fiber-kit"
                 and "FK_ROUNDS_DO=merge" in str((n.get("params") or {}).get("profileOverrides", "")))
    return merge, next(n["id"] for n in doc["nodes"] if n["type"] == "ndm_stripdat" and n["id"] in in_loop(doc))


def planned(doc, d):
    """The steps ndm_pipeline.py plans for `doc`."""
    import json
    f = Path(d) / "variant.pipeline"
    f.write_text(yaml.safe_dump(doc, sort_keys=False))
    r = subprocess.run([sys.executable, str(CHECKER), "plan", str(f)], capture_output=True, text=True)
    return [json.loads(ln) for ln in r.stdout.splitlines() if ln.startswith("{")]


def order(doc, d):
    """In the plan of `doc`: (position of the merge in the last round, position of that round's strip, whether the
    strip waits for the merge, whether every step has its own key)."""
    steps = planned(doc, d)
    merge, strip = merge_and_strip(doc)
    last = max(s["round"] for s in steps)
    keys = [s["key"] for s in steps]
    im, i_s = keys.index(f"{merge}@r{last}"), keys.index(f"{strip}@r{last}")
    return im, i_s, f"{merge}@r{last}" in steps[i_s]["deps"], len(keys) == len(set(keys))


def main():
    every = sorted(FILES.glob("*.pipeline"))
    files = [f for f in every if (yaml.safe_load(f.read_text()) or {}).get("loops")]     # the cleaning pipelines
    check("three pipeline files ship, two of them with rounds", len(every) >= 3 and len(files) == 2, every)
    for f in every:
        r = subprocess.run([sys.executable, str(CHECKER), "check", str(f)], capture_output=True, text=True)
        check(f"{f.name}: ndm_start takes it", r.returncode == 0 and not r.stdout.strip(), r.stdout + r.stderr)
    nodes, _edges, loops = plan(FILES / "two-round-cluster-morpho.pipeline")
    fk = [p for t, p, _r, _n in nodes.values() if t == "ndm_fiber-kit"]
    check("cluster-morpho: the profile, updated with fiber-kit, and `rounds` on fc_cluster_final",
          any(p.get("profile") == "cluster-morpho" and p.get("profileUpdate") == "auto" for p in fk)
          and any("FK_ROUNDS_IN=fc_cluster_final" in p.get("profileOverrides", "") for p in fk), fk)
    new, _e, new_loops = plan(FILES / "fiber-kit-new-run.pipeline")
    fk = [(p, yaml.safe_load((FILES / "fiber-kit-new-run.pipeline").read_text())["nodes"][1].get("base")) for t, p, _r, _n in new.values()
          if t == "ndm_fiber-kit"]
    gate = [p for t, p, _r, _n in new.values() if t == "ndm_gate"]
    check("the new fiber-kit run: one sort with the cluster-gates profile, a prefix and a file of its own, on the "
          "recording with the EMG removed; nothing else but the start and a gate that records no sort",
          len(fk) == 1 and fk[0][0].get("profile") == "cluster-gates" and fk[0][0].get("prefix") == "r1_"
          and fk[0][0].get("profileFile") == "fiber-kit-new-run.yaml" and fk[0][1] == "e" and not new_loops
          and sorted(t for t, _p, _r, _n in new.values()) == ["ndm_fiber-kit", "ndm_gate", "ndm_start"]
          and len(gate) == 1 and gate[0].get("curatedStage") == "none", (fk, gate))
    with tempfile.TemporaryDirectory() as d:
        steps = planned(yaml.safe_load((FILES / "fiber-kit-new-run.pipeline").read_text()), d)
        check("... planned: the sort runs on <session>-e, the gate after it",
              [(s["type"], s["base"]) for s in steps] == [("ndm_fiber-kit", "e"), ("ndm_gate", "-")]
              and steps[1]["deps"] == [steps[0]["key"]], [(s["type"], s["base"], s["deps"]) for s in steps])
        there = [dict(s["params"]).get("prefix") for s in steps if s["type"] == "ndm_fiber-kit"]
        check("... and the node's prefix is among what the step is given", there == ["r1_"], there)
        moved = yaml.safe_load((FILES / "fiber-kit-new-run.pipeline").read_text())
        del moved["nodes"][1]["base"]
        check("NEGATIVE CONTROL: without the node's base the sort runs on the session itself",
              [(s["type"], s["base"]) for s in planned(moved, d)][0] == ("ndm_fiber-kit", "-"))
    strip = next(i for i, n in nodes.items() if n[0] == "ndm_stripdat" and i in loops[0][2])
    check("... round 1 subtracts the sort the gate recorded, round 2 stage r1",
          loops[0][3].get(f"{strip}.cluStage") == ["", "r1"], loops)
    for f in files:
        nodes_f, _e, loops_f = plan(f)
        strips = [i for i, n in nodes_f.items() if n[0] == "ndm_stripdat" and loops_f and i in loops_f[0][2]]
        rest = [loops_f[0][3].get(f"{i}.stripRest") for i in strips] if loops_f else []
        check(f"{f.name}: only the last round's strip takes the spikes of no unit out (stripRest: no, then windows)",
              len(strips) == 1 and rest == [["no"] * (loops_f[0][1] - 1) + ["windows"]]
              and "stripRest" not in nodes_f[strips[0]][1], rest)
        low = {i: (n[1].get("lowPart"), n[1].get("subtractionMode")) for i, n in nodes_f.items() if n[0] == "ndm_stripdat"}
        check(f"{f.name}: the loop's strip takes the whole spike out (lowPart yes, knn), a strip without a sort does not",
              len(strips) == 1 and low.pop(strips[0]) == ("yes", "knn") and all(v[0] is None for v in low.values()), low)

    with tempfile.TemporaryDirectory() as d:
        for f in files:
            doc = yaml.safe_load(f.read_text())
            merge, strip = merge_and_strip(doc)
            moved = dict(doc, nodes=[n for n in doc["nodes"] if n["id"] != merge] + [n for n in doc["nodes"] if n["id"] == merge])
            cut = dict(moved, edges=[e for e in doc["edges"] if (e["from"], e["to"]) != (merge, strip)])
            a, b, c = order(doc, d), order(moved, d), order(cut, d)
            check(f"{f.name}: the merge ({merge}) comes before the last round's strip ({strip}), also listed after it",
                  a[0] < a[1] and b[0] < b[1] and a[2] and b[2] and a[3] and b[3], (a, b))
            check("... NEGATIVE CONTROL: without the edge between them, listed after the strip it is planned after it",
                  len(cut["edges"]) == len(doc["edges"]) - 1 and c[0] > c[1] and not c[2], c)
            refil = [n["id"] for n in doc["nodes"]
                     if "FK_ROUNDS_REFIL=off" in str((n.get("params") or {}).get("profileOverrides", ""))]
            check(f"{f.name}: the merge, and no other node, makes no .fil again (FK_ROUNDS_REFIL=off)",
                  refil == [merge], refil)

        doc = yaml.safe_load((FILES / "two-round-cluster-morpho.pipeline").read_text())
        _merge, strip = merge_and_strip(doc)
        after = [n["id"] for n in doc["nodes"] if n["id"] not in in_loop(doc)
                 and n["type"] in ("ndm_hipass", "ndm_detectspikes", "ndm_extractspikes", "ndm_stripdat")]

        def tail(steps):
            return [(s["type"], s["base"]) for s in steps if not s["round"] and s["type"] != "ndm_extractemg"]
        steps = planned(doc, d)
        check("cluster-morpho: the last pass after the loop: high-pass, detection, extraction and strip on es1s2, "
              "the LFP on es1s2s3",
              tail(steps) == [("ndm_hipass", "es1s2"), ("ndm_detectspikes", "es1s2"), ("ndm_extractspikes", "es1s2"),
                              ("ndm_stripdat", "es1s2"), ("ndm_lfp", "es1s2s3")]
              and len({s["key"] for s in steps}) == len(steps), tail(steps))
        last = dict(next((s for s in reversed(steps) if s["type"] == "ndm_stripdat"), {"params": []})["params"])
        check("... its strip takes every detection out without a sort (cluStage base, allowNoClusters yes; raw "
              "waveforms of method standard), in the next round",
              last.get("cluStage") == "base" and last.get("allowNoClusters") == "yes" and not last.get("round")
              and last.get("method") == "standard", last)
        off = dict(doc, nodes=[dict(n, enabled=False) if n["id"] in after else n for n in doc["nodes"]])
        steps_off = planned(off, d)
        check("NEGATIVE CONTROL: with the pass's four nodes disabled the LFP is made from es1s2 and waits for the "
              "last round's strip",
              len(after) == 4 and tail(steps_off) == [("ndm_lfp", "es1s2")]
              and steps_off[-1]["deps"] == [f"{strip}@r2"], (after, tail(steps_off), steps_off[-1]["deps"] if steps_off else None))

    nd = os.environ.get("NDMANAGER_BIN") or shutil.which("ndmanager")
    if not nd or not os.path.isfile(nd):
        print("test_pipeline_presets: the combo SKIPPED (ndmanager not found)")
        return 1 if fails else 0
    before = {f: hashlib.sha256(f.read_bytes()).hexdigest() for f in every}
    with tempfile.TemporaryDirectory() as d:
        own = Path(d, "rat01.ndm.default.pipeline")
        own.write_text(OWN)
        os.mkdir(os.path.join(d, "none"))

        def nd_run(*args, folder=FILES):
            env = dict(os.environ, QT_QPA_PLATFORM="offscreen", HOME=d, NEUROSUITE_PIPELINE_TEMPLATES=str(folder))
            return subprocess.run([nd, "--pipeline-links", str(own), *args], capture_output=True, text=True, env=env,
                                  cwd=d, timeout=180)

        def listed(r):
            return [x[len("preset: "):] for x in r.stdout.splitlines() if x.startswith("preset: ")]
        names = listed(nd_run("presets"))
        check("the combo lists them after the chains, by their first sentence",
              names[-3:] == ["A new fiber-kit sort of the spikes already detected", "Two cleaning rounds",
                             "Two cleaning rounds with the cluster-morpho sort"]
              and names[0].startswith("Pipeline A"), names)
        check("NEGATIVE CONTROL: with an empty folder only the chains",
              listed(nd_run("presets", folder=Path(d, "none"))) == names[:len(names) - len(every)])
        for f in every:
            out = Path(d, "out.pipeline")
            r = nd_run(f"preset:{f.stem}", f"save:{out}")
            check(f"{f.name}: chosen and saved, the same nodes, rows, edges, loops and table",
                  r.returncode == 0 and plan(out) == plan(f), r.stdout + r.stderr)
            check("... and its comment", out.read_text().splitlines()[0] == f.read_text().splitlines()[0])
        r = nd_run(f"preset:{names[-1]}", "undo", f"save:{d}/undone.pipeline")
        check("chosen by its name in the combo; Undo brings the graph before it back",
              r.returncode == 0 and "undo: done" in r.stdout and plan(f"{d}/undone.pipeline") == plan(own),
              r.stdout + r.stderr)
        check("the session's own file is written only by Save", own.read_text() == OWN)
        r = nd_run("preset:nothing")
        check("NEGATIVE CONTROL: no such preset is refused", r.returncode == 1 and "no preset 'nothing'" in r.stdout + r.stderr,
              r.stdout + r.stderr)
    check("the shipped files are unchanged", before == {f: hashlib.sha256(f.read_bytes()).hexdigest() for f in every})
    print("test_pipeline_presets: " + ("PASS" if not fails else f"FAIL ({fails} failed)"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
