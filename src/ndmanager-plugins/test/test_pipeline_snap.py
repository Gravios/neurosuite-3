#!/usr/bin/env python3
"""The Pipeline tab's Snap to grid (ndmanager --pipeline-links snap:on|off,
move:<node>=<x>,<y>: where a drag would leave the node).

  - with Snap a node that is moved lands on the grid, a multiple of 20 each
    way, and never left of or above the origin;
  - the nodes that are not moved stay where they were;
  - NEGATIVE CONTROL: without Snap the node is where it was put.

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
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
PIPELINE = os.path.join(ROOT, "templates", "pipelines", "two-round-cleaning.pipeline")
fails = 0


def check(what, ok, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    if not ok and detail:
        print("        " + str(detail)[-1200:].replace("\n", "\n        "))
    fails += not ok


def main():
    nd = os.environ.get("NDMANAGER_BIN") or shutil.which("ndmanager")
    if not nd or not os.path.isfile(nd):
        print("test_pipeline_snap: SKIPPED (ndmanager not found)")
        return 0
    with tempfile.TemporaryDirectory() as d:
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen", HOME=d)
        def run(cwd, *a):
            return subprocess.run([nd, *a], capture_output=True, text=True, env=env, cwd=cwd, timeout=180)

        out = os.path.join(d, "out.pipeline")
        def pos():
            return {n["id"]: n["pos"] for n in yaml.safe_load(Path(out).read_text())["nodes"]}
        before = {n["id"]: [float(x) for x in n["pos"]] for n in yaml.safe_load(Path(PIPELINE).read_text())["nodes"]}
        r = run(d, "--pipeline-links", PIPELINE, "snap:on", "move:n4=533,207", "move:n6=9,-4",
                "move:n7=310,330", "save:" + out)
        got = pos() if r.returncode == 0 else {}
        check("with Snap a moved node lands on the grid (multiples of 20), not left of or above the origin",
              got.get("n4") == [540.0, 200.0] and got.get("n6") == [0.0, 0.0] and got.get("n7") == [320.0, 340.0],
              str({k: got.get(k) for k in ("n4", "n6", "n7")}) + r.stderr[-400:])
        still = [k for k in before if k not in ("n4", "n6", "n7") and got.get(k) != before[k]]
        check("the nodes that were not moved stay where they were", bool(got) and not still, still)
        r = run(d, "--pipeline-links", PIPELINE, "snap:on", "snap:off", "move:n4=533,207", "save:" + out)
        check("NEGATIVE CONTROL: without Snap the node is where it was put",
              r.returncode == 0 and pos().get("n4") == [533.0, 207.0], r.stderr[-400:])

    print("OK (0 failures)" if not fails else f"FAILED ({fails} failures)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
