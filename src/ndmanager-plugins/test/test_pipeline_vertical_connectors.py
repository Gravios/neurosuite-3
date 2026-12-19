#!/usr/bin/env python3
"""The Pipeline tab's Top-down switch: connectors on the top and bottom of the
nodes, the layout turned with them (ndmanager --pipeline-links vertical:on|off).

  - switched on, the saved file says `connectors: vertical`, every node is at
    its turned place (x = 2.5 y, y = x / 2.5), and no two nodes of the shipped
    two-round template lie on one another;
  - ndm_start runs the same steps: ndm_pipeline.py accepts the file and plans
    it as the original (NEGATIVE CONTROL: with one parameter changed the plan
    differs);
  - loading and saving the top-down file changes nothing, and its drawing
    differs from the sideways one;
  - switched back, the file is the one saved without switching (NEGATIVE
    CONTROL: the top-down file is not), and has no `connectors` key.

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
PLAN = os.path.join(HERE, "..", "scripts", "ndm_pipeline.py")
TEMPLATE = os.path.join(ROOT, "templates", "pipelines", "two-round-cleaning.pipeline")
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
        print("test_pipeline_vertical_connectors: SKIPPED (ndmanager not found)")
        return 0
    with tempfile.TemporaryDirectory() as d:
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen", HOME=d)
        def f(name):
            return os.path.join(d, name)

        def nd_run(*args):
            return subprocess.run([nd, *args], capture_output=True, text=True, env=env, timeout=180)

        def plan(path):
            r = subprocess.run([sys.executable, PLAN, "plan", path], capture_output=True, text=True)
            return r.returncode, r.stdout

        r = nd_run("--pipeline-links", TEMPLATE, "save:" + f("h0.pipeline"),
                   "vertical:on", "save:" + f("v.pipeline"), "vertical:off", "save:" + f("h.pipeline"))
        check("the switch is made and the files are written",
              r.returncode == 0 and all(os.path.isfile(f(x)) for x in ("h0.pipeline", "v.pipeline", "h.pipeline")),
              r.stderr)
        if fails:
            print(f"FAILED ({fails} failures)")
            return 1
        h0, v, h = (Path(f(x)).read_text() for x in ("h0.pipeline", "v.pipeline", "h.pipeline"))
        dh, dv = yaml.safe_load(h0), yaml.safe_load(v)
        check("switched on, the file says connectors: vertical", dv.get("connectors") == "vertical", v[:400])
        ph = {n["id"]: n["pos"] for n in dh["nodes"]}
        pv = {n["id"]: n["pos"] for n in dv["nodes"]}
        off = [i for i in ph if abs(pv[i][0] - ph[i][1] * 2.5) > 0.06 or abs(pv[i][1] - ph[i][0] / 2.5) > 0.06]
        check(f"every node is at its turned place ({len(ph)} nodes)", len(ph) >= 10 and not off, off)
        rows = {n["id"]: len(n.get("rows") or []) for n in dv["nodes"]}
        over = [(a, b) for a in pv for b in pv if a < b
                and abs(pv[a][0] - pv[b][0]) < 200 and pv[a][1] < pv[b][1] + 56 + 16 * rows[b]
                and pv[b][1] < pv[a][1] + 56 + 16 * rows[a]]
        check("no two nodes of the turned template lie on one another", not over, over)

        rc, pl_v = plan(f("v.pipeline"))
        rc0, pl_h = plan(f("h0.pipeline"))
        chk = subprocess.run([sys.executable, PLAN, "check", f("v.pipeline")], capture_output=True, text=True)
        def strip(text):
            return [ln.split("\t")[:4] + ln.split("\t")[5:] for ln in text.splitlines()]
        check("ndm_pipeline.py accepts the top-down file and plans the same steps",
              chk.returncode == 0 and rc == 0 and rc0 == 0 and pl_h and strip(pl_v) == strip(pl_h),
              chk.stdout + chk.stderr)
        Path(f("x.pipeline")).write_text(v.replace("thresholdFactor", "refractoryPeriod", 1))
        check("NEGATIVE CONTROL: with one parameter changed the plan differs",
              "thresholdFactor" in v and strip(plan(f("x.pipeline"))[1]) != strip(pl_h))

        r = nd_run("--pipeline-check", f("v.pipeline"), f("v2.pipeline"), f("v.png"))
        r2 = nd_run("--pipeline-check", f("h0.pipeline"), f("h2.pipeline"), f("h.png"))
        check("loading and saving the top-down file changes nothing",
              r.returncode == 0 and Path(f("v2.pipeline")).read_text() == v, r.stderr)
        check("its drawing is made, and is not the sideways one",
              r2.returncode == 0 and os.path.getsize(f("v.png")) > 5000
              and Path(f("v.png")).read_bytes() != Path(f("h.png")).read_bytes())

        check("switched back, the file is the one saved without switching", h == h0)
        check("NEGATIVE CONTROL: the top-down file is not that file", v != h0)
        check("a sideways file has no connectors key", "connectors" not in dh and "connectors:" not in h)

    print("OK (0 failures)" if not fails else f"FAILED ({fails} failures)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
