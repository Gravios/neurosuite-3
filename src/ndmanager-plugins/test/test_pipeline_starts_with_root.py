#!/usr/bin/env python3
"""The graph the Pipeline tab starts with for a session (ndmanager --pipeline-of).

  - a session file made from the template (it lists every plugin, ndm_start
    first) starts with a graph of one node, ndm_start: the list holds the
    plugins' parameters, not the steps of a pipeline;
  - NEGATIVE CONTROL: with a default pipeline file beside it the tab shows
    that pipeline's nodes.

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
TEMPLATE = os.path.join(ROOT, "templates", "template.yaml")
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
        print("test_pipeline_starts_with_root: SKIPPED (ndmanager not found)")
        return 0
    with tempfile.TemporaryDirectory() as d:
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen", HOME=d)
        def run(cwd, *a):
            return subprocess.run([nd, *a], capture_output=True, text=True, env=env, cwd=cwd, timeout=180)

        sess = os.path.join(d, "rat01")
        os.mkdir(sess)
        shutil.copy(TEMPLATE, os.path.join(sess, "rat01.yaml"))
        listed = [p["name"] for p in yaml.safe_load(Path(TEMPLATE).read_text())["programs"]]
        r = run(sess, "--pipeline-of", "rat01.yaml")
        nodes = [ln.split(":")[0].split() for ln in r.stdout.splitlines() if ln.strip()]
        check(f"a session from the template ({len(listed)} plugins listed, ndm_start first) starts with ndm_start alone",
              r.returncode == 0 and listed[0] == "ndm_start" and len(listed) > 20
              and [n[1] for n in nodes] == ["ndm_start"], r.stdout[:600] + r.stderr[-600:])
        shutil.copy(PIPELINE, os.path.join(sess, "rat01.ndm.default.pipeline"))
        r = run(sess, "--pipeline-of", "rat01.yaml")
        nodes = [ln.split(":")[0].split() for ln in r.stdout.splitlines() if ln.strip()]
        want = [n["type"] for n in yaml.safe_load(Path(PIPELINE).read_text())["nodes"]]
        check(f"NEGATIVE CONTROL: with a default pipeline file the tab shows its {len(want)} nodes",
              r.returncode == 0 and len(want) > 5 and sorted(n[1] for n in nodes) == sorted(want),
              r.stdout[:600] + r.stderr[-600:])

    print("OK (0 failures)" if not fails else f"FAILED ({fails} failures)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
