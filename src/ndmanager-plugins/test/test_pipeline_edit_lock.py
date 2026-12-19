#!/usr/bin/env python3
"""Editing a pipeline that is running, or that has run in part, in ndmanager's
Pipeline tab (ndmanager --pipeline-links FILE lock | answer:yes|no | set: ...).

A session kept in one directory; ndm_start and ndm_pipeline.py are the real
ones, the steps are stand-ins.

  - a pipeline that has not run is free: an edit is made, nothing is asked;
  - while a step runs the pipeline is locked: a parameter set, a value typed
    into the inspector and a new connection are refused, and the saved file
    holds none of them; NEGATIVE CONTROL: a node can still be moved, and the
    running node stays marked after the move;
  - a value set on the plugin's page is not carried onto the nodes of a
    running pipeline (NEGATIVE CONTROL: it is when none runs);
  - an edit made before a run began in a terminal cannot be saved under that
    run, and no further edit is taken;
  - after the run (steps done) an edit is asked about first: answered no, it
    is not made; answered yes, it is made, and the next edit is not asked
    about again; NEGATIVE CONTROL: moving a node asks nothing;
  - a run paused at a manual gate does not lock: edits are asked about, as
    for any pipeline that has run in part.

Needs the ndmanager binary (NDMANAGER_BIN, set by ctest, else on PATH) and
Qt's offscreen platform; SKIPPED without them.
"""
import os
import shutil
import subprocess
import sys
import tempfile
import time

import yaml
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.abspath(os.path.join(HERE, "..", "scripts"))
fails = 0

YAML = "generalInfo:\n  date: ~\nacquisitionSystem: {nBits: 16, nChannels: 4, samplingRate: 20000}\nprograms: []\n"
PIPELINE = ("nodes:\n  - {id: n1, type: ndm_start, pos: [40, 40]}\n"
            "  - {id: n2, type: ndm_hipass, pos: [300, 40], params: {highPassHz: '800'}}\n"
            "%s  - {id: n3, type: ndm_lfp, pos: [820, 40]}\n  - {id: n4, type: ndm_clean, pos: [820, 240]}\n"
            "edges:\n  - {from: n1, to: n2}\n%s")
PLAIN = PIPELINE % ("", "  - {from: n2, to: n3}\n")
GATED = PIPELINE % ("  - {id: n5, type: ndm_gate, pos: [560, 40], params: {waitFor: manual}}\n",
                    "  - {from: n2, to: n5}\n  - {from: n5, to: n3}\n")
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
        print("test_pipeline_edit_lock: SKIPPED (ndmanager not found)")
        return 0
    with tempfile.TemporaryDirectory() as d:
        bindir = os.path.join(d, "bin")
        os.mkdir(bindir)
        for name in ("ndm_hipass", "ndm_lfp", "ndm_clean"):
            path = os.path.join(bindir, name)
            Path(path).write_text(STEP)
            os.chmod(path, 0o755)
        base_env = dict(os.environ, QT_QPA_PLATFORM="offscreen", HOME=d,
                        PATH=os.pathsep.join([bindir, SCRIPTS, os.environ.get("PATH", "")]))

        def session(name, pipeline):
            s = os.path.join(d, name, "rat01")
            os.makedirs(s)
            Path(os.path.join(s, "rat01.yaml")).write_text(YAML)
            Path(os.path.join(s, "rat01.ndm.default.pipeline")).write_text(pipeline)
            return s

        def tab(s, *ops, env=None):
            out = os.path.join(s, "saved.pipeline")
            r = subprocess.run([nd, "--pipeline-links", "rat01.ndm.default.pipeline", *ops, "save:" + out],
                               capture_output=True, text=True, env=dict(base_env, **(env or {})), cwd=s, timeout=240)
            lines = r.stdout.splitlines()
            saved = yaml.safe_load(Path(out).read_text()) if os.path.isfile(out) else {"nodes": [], "edges": []}
            return {"rc": r.returncode, "err": r.stderr,
                    "lock": [x[6:] for x in lines if x.startswith("lock: ")],
                    "refused": [x[9:] for x in lines if x.startswith("refused: ")],
                    "running": [x[9:].split() for x in lines if x.startswith("running:")],
                    "hz": next((n.get("params", {}).get("highPassHz") for n in saved["nodes"] if n["id"] == "n2"), None),
                    "pos": {n["id"]: n["pos"] for n in saved["nodes"]},
                    "edges": [(e["from"], e["to"]) for e in saved.get("edges") or []]}

        # ── not run: free ──
        s = session("a", PLAIN)
        t = tab(s, "lock", "set:n2.highPassHz=700", "lock")
        check("a pipeline that has not run is free: the edit is made, nothing is asked",
              t["rc"] == 0 and t["lock"] == ["free asked=0", "free asked=0"] and t["hz"] == "700" and not t["refused"], t)

        # ── running: locked ──
        s = session("b", PLAIN)
        t = tab(s, "run:nowait", "lock", "set:n2.highPassHz=700", "type:n2.highPassHz=600", "connect:n2>n4",
                "move:n3=900,300", "marks", "stop", env={"HIPASS_SLEEP": "60"})
        check("while a step runs the pipeline is locked",
              t["rc"] == 0 and t["lock"] and t["lock"][0].startswith("locked"), t)
        check("a parameter set, a value typed in the inspector and a new connection are refused; the file holds none",
              len(t["refused"]) == 2 and all("is running" in x for x in t["refused"]) and t["hz"] == "800"
              and ("n2", "n4") not in t["edges"], t)
        check("NEGATIVE CONTROL: a node can still be moved, and the running node stays marked after the move",
              t["pos"].get("n3") == [900.0, 300.0] and t["running"] == [["n2"]], t)

        t = subprocess.run([nd, "--pipeline-links", "rat01.ndm.default.pipeline", "run:nowait",
                            "plugin:ndm_hipass.highPassHz=600", "stop"], capture_output=True, text=True,
                           env=dict(base_env, HIPASS_SLEEP="60"), cwd=session("b2", PLAIN), timeout=240).stdout
        free = subprocess.run([nd, "--pipeline-links", "rat01.ndm.default.pipeline", "plugin:ndm_hipass.highPassHz=600"],
                              capture_output=True, text=True, env=base_env, cwd=session("b3", PLAIN), timeout=240).stdout
        check("a value set on the plugin's page is not carried onto the nodes of a running pipeline; "
              "NEGATIVE CONTROL: it is when none runs",
              "plugin: not taken" in t and "plugin: taken" in free, t + free)

        # ── edited, not saved, and then a run begins in a terminal ──
        s = session("b4", PLAIN)
        pfile = os.path.join(s, "rat01.ndm.default.pipeline")
        gui = subprocess.Popen([nd, "--pipeline-links", "rat01.ndm.default.pipeline", "set:n2.highPassHz=700",
                                "pause:6000", "lock", "save:" + pfile, "connect:n2>n4"],
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, env=base_env, cwd=s)
        time.sleep(2.5)
        run = subprocess.Popen(["ndm_start", "rat01"], cwd=s, env=dict(base_env, HIPASS_SLEEP="30"),
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        out, err = gui.communicate(timeout=120)
        run.terminate()
        run.wait(timeout=60)
        check("an edit made before a run began in a terminal cannot be saved under it, and no further edit is taken",
              "lock: locked" in out and "refused: save:" in out and out.count("refused:") == 2
              and "'800'" in Path(pfile).read_text() and "700" not in Path(pfile).read_text(), out + err + Path(pfile).read_text())

        # ── has run: asked ──
        s = session("c", PLAIN)
        t = tab(s, "run", "lock", "set:n2.highPassHz=700", "lock")
        check("after the run an edit is asked about; answered no, it is not made",
              t["rc"] == 0 and t["lock"] == ["asks asked=0", "asks asked=1"] and t["hz"] == "800"
              and len(t["refused"]) == 1 and "answered no" in t["refused"][0], t)
        t = tab(s, "answer:yes", "set:n2.highPassHz=700", "connect:n2>n4", "lock")
        check("answered yes, it is made, and the next edit is not asked about again",
              t["rc"] == 0 and t["hz"] == "700" and ("n2", "n4") in t["edges"] and not t["refused"]
              and t["lock"] and t["lock"][-1].endswith("asked=1"), t)
        t = tab(s, "lock", "move:n3=900,300", "lock")
        check("NEGATIVE CONTROL: moving a node asks nothing",
              t["pos"].get("n3") == [900.0, 300.0] and t["lock"] == ["asks asked=0", "asks asked=0"], t)

        # ── paused at a manual gate: not locked ──
        s = session("e", GATED)
        t = tab(s, "run", "lock", "answer:yes", "set:n2.highPassHz=700", "lock")
        state = Path(os.path.join(s, "rat01.ndm.default.state")).read_text() if os.path.isfile(os.path.join(s, "rat01.ndm.default.state")) else ""
        check("a run paused at a manual gate does not lock: an edit is asked about and can be made",
              t["rc"] == 0 and "\tpaused\t" in state and t["lock"] and t["lock"][0].startswith("asks")
              and t["hz"] == "700" and t["lock"][-1].endswith("asked=1"), (t, state))

    print("OK (0 failures)" if not fails else f"FAILED ({fails} failures)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
