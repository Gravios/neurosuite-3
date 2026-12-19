#!/usr/bin/env python3
"""The run-flow and loop fields of the Pipeline tab's inspector
(ndmanager --pipeline-links FILE flow:<node>.<field>=<value> ...).

  - rounds and base entered on a node are saved with it, each one edit of the
    plan, named and undone;
  - a rounds entry that is not a list of rounds is not taken, and said;
    NEGATIVE CONTROL: "1,3" is;
  - a loop id makes the loop (two rounds), a second node with the same id
    joins it, the loop's rounds and its table are saved with it;
  - a loop's rounds that are not a whole number of at least 1 are not taken;
  - rows make a multi-node; an edge from a row that is removed moves to the
    main port, and said;
  - a node taken out of its loop takes its table entries with it, and an
    empty loop goes;
  - while the pipeline runs, a run-flow entry is refused and the field shows
    the node again; NEGATIVE CONTROL: the same entry before the run is taken.

Needs the ndmanager binary (NDMANAGER_BIN, set by ctest, else on PATH) and
Qt's offscreen platform; SKIPPED without them.
"""
import os
import shutil
import subprocess
import sys
import tempfile

import yaml
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.abspath(os.path.join(HERE, "..", "scripts"))
fails = 0
YAML = "generalInfo:\n  date: ~\nacquisitionSystem: {nBits: 16, nChannels: 4, samplingRate: 20000}\nprograms: []\n"
PIPELINE = """nodes:
  - {id: n1, type: ndm_start, pos: [40, 40]}
  - {id: n2, type: ndm_hipass, pos: [300, 40], params: {highPassHz: '800'}}
  - {id: n3, type: ndm_detectspikes, pos: [560, 40], params: {method: cmstd, thresholdFactor: '1.3'}}
  - {id: n4, type: ndm_lfp, pos: [820, 40]}
edges:
  - {from: n1, to: n2}
  - {from: n2, to: n3}
  - {from: n3, to: n4}
"""
STEP = """#!/usr/bin/env bash
[ "$(basename "$0")" = ndm_hipass ] && sleep "${HIPASS_SLEEP:-0}"
exit 0
"""


def check(what, ok, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    if not ok and detail:
        print("        " + str(detail)[-1600:].replace("\n", "\n        "))
    fails += not ok


def main():
    nd = os.environ.get("NDMANAGER_BIN") or shutil.which("ndmanager")
    if not nd or not os.path.isfile(nd):
        print("test_pipeline_run_flow: SKIPPED (ndmanager not found)")
        return 0
    with tempfile.TemporaryDirectory() as d:
        bindir = os.path.join(d, "bin")
        os.mkdir(bindir)
        for name in ("ndm_hipass", "ndm_detectspikes", "ndm_lfp"):
            path = os.path.join(bindir, name)
            Path(path).write_text(STEP)
            os.chmod(path, 0o755)
        base_env = dict(os.environ, QT_QPA_PLATFORM="offscreen", HOME=d,
                        PATH=os.pathsep.join([bindir, SCRIPTS, os.environ.get("PATH", "")]))
        count = [0]

        def tab(*ops, env=None, pipeline=PIPELINE):
            count[0] += 1
            s = os.path.join(d, "s%d" % count[0], "rat01")
            os.makedirs(s)
            Path(os.path.join(s, "rat01.yaml")).write_text(YAML)
            Path(os.path.join(s, "rat01.ndm.default.pipeline")).write_text(pipeline)
            out = os.path.join(s, "saved.pipeline")
            r = subprocess.run([nd, "--pipeline-links", "rat01.ndm.default.pipeline", *ops, "save:" + out],
                               capture_output=True, text=True, env=dict(base_env, **(env or {})), cwd=s, timeout=240)
            saved = yaml.safe_load(Path(out).read_text()) if os.path.isfile(out) else {}
            lines = r.stdout.splitlines()
            return {"rc": r.returncode, "out": r.stdout + r.stderr,
                    "node": {n["id"]: n for n in saved.get("nodes") or []},
                    "loops": {l["id"]: l for l in saved.get("loops") or []},
                    "edges": [(e["from"], e["to"], e.get("row", 0)) for e in saved.get("edges") or []],
                    "notice": [x[8:] for x in lines if x.startswith("notice: ")],
                    "refused": [x for x in lines if x.startswith("refused: ")],
                    "history": [x[9:] for x in lines if x.startswith("history: ")],
                    "model": [x for x in lines if x.startswith("model: ")]}

        t = tab("flow:n3.rounds=2", "flow:n3.base=es1", "history", "model")
        check("rounds and base entered on a node are saved with it: two edits of the plan, named, asked about",
              t["node"]["n3"].get("rounds") == "2" and t["node"]["n3"].get("base") == "es1"
              and t["history"] == ["2/2 undo='run flow of n3' redo=''"] and "plan=2" in t["model"][0]
              and "unannounced=0" in t["model"][0], t["out"])
        t = tab("flow:n3.rounds=2", "undo")
        check("and undone", not t["node"]["n3"].get("rounds"), t["node"]["n3"])

        t = tab("flow:n3.rounds=x9")
        check("a rounds entry that is not a list of rounds is not taken, and said",
              not t["node"]["n3"].get("rounds") and any("is not a list of rounds" in n for n in t["notice"]), t["out"])
        t = tab("flow:n3.rounds=1,3")
        check("NEGATIVE CONTROL: '1,3' is taken", t["node"]["n3"].get("rounds") == "1,3" and not t["notice"], t["out"])

        loop = ["flow:n2.loop=L1", "flow:n3.loop=L1", "flow:n3.looprounds=3",
                "flow:n3.table=n3.thresholdFactor = 1.5 | 1.3 | 1.2"]
        t = tab(*loop, "inspect:n3")
        l1 = t["loops"].get("L1", {})
        check("a loop id makes the loop, a second node joins it; its rounds and its table are saved with it",
              l1.get("nodes") == ["n2", "n3"] and l1.get("rounds") == 3
              and l1.get("table") == {"n3.thresholdFactor": ["1.5", "1.3", "1.2"]}, (t["loops"], t["out"]))
        t = tab(*loop[:2], "flow:n3.looprounds=0")
        check("a loop's rounds that are not a whole number of at least 1 are not taken, and said",
              t["loops"].get("L1", {}).get("rounds") == 2 and any("not a whole number of at least 1" in n for n in t["notice"]),
              (t["loops"], t["out"]))
        t = tab(*loop, "flow:n3.loop=", "flow:n2.loop=")
        check("a node taken out of its loop takes its table entries with it; an empty loop goes",
              not t["loops"], t["loops"])
        t = tab(*loop, "flow:n3.loop=")
        check("NEGATIVE CONTROL: the loop stays while a node is in it, without the entries of the one that left",
              t["loops"].get("L1", {}).get("nodes") == ["n2"] and not t["loops"]["L1"].get("table"), t["loops"])

        rows = PIPELINE.replace("  - {from: n3, to: n4}\n", "  - {from: n3, to: n4, row: 2}\n").replace(
            "params: {method: cmstd, thresholdFactor: '1.3'}}",
            "params: {method: cmstd, thresholdFactor: '1.3'}, rows: [{thresholdFactor: '1.3'}, {thresholdFactor: '1.5'}]}")
        t = tab("flow:n3.rows=thresholdFactor=1.3\\nthresholdFactor=1.5\\nthresholdFactor=1.7", pipeline=rows)
        check("rows make a multi-node: a third row is saved, the edge from row 2 stays on it",
              len(t["node"]["n3"].get("rows") or []) == 3 and ("n3", "n4", 2) in t["edges"] and not t["notice"],
              (t["node"]["n3"], t["edges"], t["out"]))
        t = tab("flow:n3.rows=thresholdFactor=1.3", pipeline=rows)
        check("an edge from a row that is removed moves to the main port, and said",
              len(t["node"]["n3"].get("rows") or []) == 1 and ("n3", "n4", 0) in t["edges"]
              and any("moved to its main port" in n for n in t["notice"]), (t["edges"], t["out"]))

        t = tab("run:nowait", "flow:n3.rounds=2", "flow:n3.base=es1", "inspect:n3", "stop", env={"HIPASS_SLEEP": "60"})
        check("while the pipeline runs a run-flow entry is refused: the node is as it was",
              not t["node"]["n3"].get("rounds") and not t["node"]["n3"].get("base")
              and any("is running" in n for n in t["notice"]), t["out"])
        t = tab("flow:n3.rounds=2")
        check("NEGATIVE CONTROL: the same entry is taken when it does not run", t["node"]["n3"].get("rounds") == "2", t["out"])

    print("OK (0 failures)" if not fails else f"FAILED ({fails} failures)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
