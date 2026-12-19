#!/usr/bin/env python3
"""Undo and Redo in ndmanager's Pipeline tab
(ndmanager --pipeline-links FILE ... undo | redo | history).

  - each edit is a step, named from what it changed; Undo takes the steps
    back one by one to the pipeline as loaded, Redo makes them again;
  - NEGATIVE CONTROL: with no step left, Undo does nothing and says so;
  - a new edit after an Undo drops the steps that were taken back;
  - a profile, which sets several values, is one step;
  - Clear is a step: Undo brings the nodes, the edges and the file's leading
    comment back;
  - while the pipeline runs, a step of the plan is not taken back;
    NEGATIVE CONTROL: a moved node is;
  - a value that To Plugins list put onto the plugin's page and Undo then took
    back is pending for the page again;
  - an edit of the plan hides the run's marks, and Undo back to the plan
    that ran shows them again; NEGATIVE CONTROL: a moved node leaves them;
  - on a pipeline that has run, taking back a step of the plan is asked
    about first, as any edit is; answered no, it is not taken back.

Needs the ndmanager binary (NDMANAGER_BIN, set by ctest, else on PATH) and
Qt's offscreen platform; SKIPPED without them.
"""
import os
import re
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
PIPELINE = """# two steps, for the undo test
nodes:
  - {id: n1, type: ndm_start, pos: [40, 40]}
  - {id: n2, type: ndm_hipass, pos: [300, 40], params: {highPassHz: '800'}}
  - {id: n3, type: ndm_lfp, pos: [560, 40]}
  - {id: n4, type: ndm_detectspikes, pos: [560, 240], params: {method: cmstd, thresholdFactor: '1.3', detectArms: hybrid}}
edges:
  - {from: n1, to: n2}
  - {from: n2, to: n3}
"""
STEP = """#!/usr/bin/env bash
echo "$(basename "$0") on $1"
[ "$(basename "$0")" = ndm_hipass ] && sleep "${HIPASS_SLEEP:-0}"
exit 0
"""


def check(what, ok, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    if not ok and detail:
        print("        " + str(detail)[-1800:].replace("\n", "\n        "))
    fails += not ok


def main():
    nd = os.environ.get("NDMANAGER_BIN") or shutil.which("ndmanager")
    if not nd or not os.path.isfile(nd):
        print("test_pipeline_undo: SKIPPED (ndmanager not found)")
        return 0
    with tempfile.TemporaryDirectory() as d:
        bindir = os.path.join(d, "bin")
        os.mkdir(bindir)
        for name in ("ndm_hipass", "ndm_lfp", "ndm_detectspikes"):
            path = os.path.join(bindir, name)
            Path(path).write_text(STEP)
            os.chmod(path, 0o755)
        base_env = dict(os.environ, QT_QPA_PLATFORM="offscreen", HOME=d,
                        PATH=os.pathsep.join([bindir, SCRIPTS, os.environ.get("PATH", "")]))

        def session(name):
            s = os.path.join(d, name, "rat01")
            os.makedirs(s)
            Path(os.path.join(s, "rat01.yaml")).write_text(YAML)
            Path(os.path.join(s, "rat01.ndm.default.pipeline")).write_text(PIPELINE)
            return s

        def tab(s, *ops, env=None):
            out = os.path.join(s, "saved.pipeline")
            r = subprocess.run([nd, "--pipeline-links", "rat01.ndm.default.pipeline", *ops, "save:" + out],
                               capture_output=True, text=True, env=dict(base_env, **(env or {})), cwd=s, timeout=240)
            lines = r.stdout.splitlines()
            saved = yaml.safe_load(Path(out).read_text()) if os.path.isfile(out) else {"nodes": [], "edges": []}
            node = {n["id"]: n for n in saved["nodes"]}
            return {"rc": r.returncode, "err": r.stderr, "text": Path(out).read_text() if os.path.isfile(out) else "",
                    "history": [x[9:] for x in lines if x.startswith("history: ")],
                    "did": [x for x in lines if x.startswith(("undo: ", "redo: "))],
                    "lock": [x[6:] for x in lines if x.startswith("lock: ")],
                    "node": node, "ids": sorted(node),
                    "hz": node.get("n2", {}).get("params", {}).get("highPassHz"),
                    "pos3": node.get("n3", {}).get("pos"),
                    "edges": [(e["from"], e["to"]) for e in saved.get("edges") or []]}

        edits = ["set:n2.highPassHz=700", "connect:n3>n4", "move:n3=900,300"]
        s = session("a")
        t = tab(s, *edits, "history")
        check("each edit is a step, named from what it changed",
              t["history"] == ["3/3 undo='move' redo=''"] and t["hz"] == "700", t["history"])
        t = tab(s, *edits, "undo", "undo", "history", "undo", "history")
        check("Undo takes the steps back one by one, to the pipeline as loaded",
              t["history"][1] == "1/3 undo='n2 highPassHz' redo='connect n3 to n4'"
              and t["history"][-1] == "0/3 undo='' redo='n2 highPassHz'" and t["hz"] == "800"
              and ("n3", "n4") not in t["edges"] and t["pos3"] == [560.0, 40.0], t)
        t = tab(s, *edits, "undo", "undo", "undo", "redo", "redo", "redo", "history")
        check("Redo makes them again",
              t["history"][-1] == "3/3 undo='move' redo=''" and t["hz"] == "700" and ("n3", "n4") in t["edges"]
              and t["pos3"] == [900.0, 300.0], t)
        t = tab(s, "undo", "history")
        check("NEGATIVE CONTROL: with no step left, Undo does nothing and says so",
              t["did"] == ["undo: not done"] and t["history"][-1].startswith("0/0") and t["hz"] == "800", t)
        t = tab(s, *edits, "undo", "undo", "set:n2.highPassHz=600", "history", "redo")
        check("a new edit after an Undo drops the steps that were taken back",
              t["history"][2] == "2/2 undo='n2 highPassHz' redo=''" and t["did"][-1] == "redo: not done"
              and t["hz"] == "600" and ("n3", "n4") not in t["edges"], t)

        t = tab(s, "profile:n4=standard", "history", "undo")
        p4 = t["node"]["n4"]["params"]
        one = tab(s, "profile:n4=standard")["node"]["n4"]["params"]
        check("a profile, which sets several values, is one step",
              t["history"][0].startswith("1/1 ") and p4.get("method") == "cmstd" and p4.get("detectArms") == "hybrid"
              and one.get("method") == "standard", (t["history"], p4, one))

        t = tab(s, "clear", "history")
        cleared = t["ids"]
        t2 = tab(s, "clear", "undo", "history")
        check("Clear is a step: Undo brings the nodes, the edges and the file's leading comment back",
              len(cleared) == 1 and t["history"][0].startswith("1/1 ") and t2["ids"] == ["n1", "n2", "n3", "n4"]
              and t2["edges"] == [("n1", "n2"), ("n2", "n3")] and "# two steps, for the undo test" in t2["text"]
              and "# two steps" not in t["text"], (cleared, t2["ids"], t2["edges"], t2["text"][:200]))

        # ── while it runs ──
        s = session("b")
        own = "save:" + os.path.join(s, "rat01.ndm.default.pipeline")
        t = tab(s, "set:n2.highPassHz=700", own, "run:nowait", "undo", "stop", env={"HIPASS_SLEEP": "60"})
        check("while the pipeline runs, a step of the plan is not taken back",
              t["did"] == ["undo: not done"] and t["hz"] == "700", t)
        s = session("b2")
        own = "save:" + os.path.join(s, "rat01.ndm.default.pipeline")
        t = tab(s, "move:n3=900,300", own, "run:nowait", "undo", "stop", env={"HIPASS_SLEEP": "60"})
        check("NEGATIVE CONTROL: a moved node is",
              t["did"] == ["undo: done"] and t["pos3"] == [560.0, 40.0], t)

        # ── after it ran ──
        s = session("c")
        own = "save:" + os.path.join(s, "rat01.ndm.default.pipeline")
        t = tab(s, "set:n2.highPassHz=700", own, "run", "lock", "undo", "lock")
        check("on a pipeline that has run, taking back a step of the plan is asked about; answered no, it stays",
              t["did"] == ["undo: not done"] and t["hz"] == "700" and len(t["lock"]) == 2
              and t["lock"][0].endswith("asked=0") and t["lock"][1].endswith("asked=1"), t)

        # ── the Plugins list after an Undo ──
        s = session("p")
        r = subprocess.run([nd, "--pipeline-links", "rat01.ndm.default.pipeline", "type:n2.highPassHz=700", "pending",
                            "apply", "pending", "undo", "pending", "redo", "pending"],
                           capture_output=True, text=True, env=base_env, cwd=s, timeout=120).stdout
        pending = [x[9:].strip() for x in r.splitlines() if x.startswith("pending:")]
        check("a value put onto the plugin's page (To Plugins list) and then taken back is pending for the page again, "
              "with the old value (NEGATIVE CONTROL: nothing is pending between the two); Redo likewise",
              pending == ["ndm_hipass.highPassHz=700", "", "ndm_hipass.highPassHz=800", "ndm_hipass.highPassHz=700"], r)

        # ── the run's marks follow the plan ──
        s = session("d")
        r = subprocess.run([nd, "--pipeline-links", "rat01.ndm.default.pipeline", "run", "lock", "model",
                            "answer:yes", "set:n2.highPassHz=700", "model", "undo", "lock", "model"],
                           capture_output=True, text=True, env=base_env, cwd=s, timeout=240).stdout
        marks = [int(x) for x in re.findall(r"marks=(\d+)", r)]
        check("an edit of the plan hides the run's marks (they are of another plan); Undo back to it shows them again",
              len(marks) == 3 and marks[0] > 0 and marks[1] == 0 and marks[2] == marks[0], r)
        r = subprocess.run([nd, "--pipeline-links", "rat01.ndm.default.pipeline", "lock", "model",
                            "move:n3=900,300", "lock", "model"],
                           capture_output=True, text=True, env=base_env, cwd=s, timeout=240).stdout
        marks = [int(x) for x in re.findall(r"marks=(\d+)", r)]
        check("NEGATIVE CONTROL: a moved node leaves the marks", len(marks) == 2 and marks[0] > 0 and marks[1] == marks[0], r)

    print("OK (0 failures)" if not fails else f"FAILED ({fails} failures)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
