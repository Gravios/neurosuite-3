#!/usr/bin/env python3
"""The Pipeline tab's commands without a window (ndmanager --pipeline-links
FILE [command ...]) are one table, and what is printed about them comes
from it.

  - ndmanager --pipeline-commands lists every command: how it is written and
    what it does;
  - each command listed is known to --pipeline-links (none is refused as "no
    such command" when given without what it needs - it is refused for that);
  - NEGATIVE CONTROL: a command that is not in the table is refused by name,
    exit 1, and the commands after it are not run;
  - ndmanager --help names both options.

Needs the ndmanager binary (NDMANAGER_BIN, set by ctest, else on PATH) and
Qt's offscreen platform; SKIPPED without them.
"""
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

fails = 0
YAML = "generalInfo:\n  date: ~\nacquisitionSystem: {nBits: 16, nChannels: 4, samplingRate: 20000}\nprograms: []\n"
PIPELINE = ("nodes:\n  - {id: n1, type: ndm_start, pos: [40, 40]}\n"
            "  - {id: n2, type: ndm_hipass, pos: [300, 40], params: {highPassHz: '800'}}\n"
            "edges:\n  - {from: n1, to: n2}\n")
WANTED = ["set:", "connect:", "follow:", "type:", "take:", "profile:", "flow:", "add:", "clear", "plugin:",
          "move:", "vertical:", "snap:", "undo", "redo", "history", "run", "run:nowait", "stop", "wait", "pause:",
          "console", "marks", "lock", "answer:", "inspect:", "help:", "model", "grab:", "save:"]


def check(what, ok, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    if not ok and detail:
        print("        " + str(detail)[-1500:].replace("\n", "\n        "))
    fails += not ok


def main():
    nd = os.environ.get("NDMANAGER_BIN") or shutil.which("ndmanager")
    if not nd or not os.path.isfile(nd):
        print("test_pipeline_commands: SKIPPED (ndmanager not found)")
        return 0
    with tempfile.TemporaryDirectory() as d:
        Path(os.path.join(d, "rat01.yaml")).write_text(YAML)
        Path(os.path.join(d, "rat01.ndm.default.pipeline")).write_text(PIPELINE)
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen", HOME=d)

        def nd_run(*args):
            return subprocess.run([nd, *args], capture_output=True, text=True, env=env, cwd=d, timeout=120)

        r = nd_run("--pipeline-commands")
        lines = [x for x in r.stdout.splitlines() if x.strip()]
        names = []
        for line in lines:
            form = line.split()[0]
            names.append(form.split(":")[0] + ":" if ":" in form and form != "run:nowait" else form)
        missing = [w for w in WANTED if w not in names]
        check("--pipeline-commands lists every command, each with what it does",
              r.returncode == 0 and not missing and all(len(x.split(None, 1)) == 2 for x in lines),
              f"missing {missing}\n{r.stdout}")

        unknown = []
        for line in lines:
            word = line.split()[0]
            bare = word.split(":")[0] + ":" if ":" in word and word != "run:nowait" else word
            if bare in ("run", "run:nowait", "stop", "wait", "grab:", "save:", "pause:"):
                continue                       # these act (a run, a file): known from the tests that use them
            out = nd_run("--pipeline-links", "rat01.ndm.default.pipeline", bare)
            if "no such command" in out.stderr:
                unknown.append(bare)
        check("each command listed is known to --pipeline-links", not unknown, unknown)

        out = os.path.join(d, "out.pipeline")
        r = nd_run("--pipeline-links", "rat01.ndm.default.pipeline", "set:n2.highPassHz=700", "frobnicate:n2",
                   "save:" + out)
        check("NEGATIVE CONTROL: a command not in the table is refused by name, exit 1, the ones after it not run",
              r.returncode == 1 and "frobnicate:n2: no such command" in r.stderr and not os.path.exists(out),
              r.stdout + r.stderr)
        r = nd_run("--pipeline-links", "rat01.ndm.default.pipeline", "set:n2.highPassHz=700", "save:" + out)
        check("and without it they are", r.returncode == 0 and "'700'" in Path(out).read_text(), r.stdout + r.stderr)

        r = nd_run("--help")
        text = r.stdout + r.stderr
        check("--help names --pipeline-links and --pipeline-commands",
              "--pipeline-links file [command ...]" in text and "--pipeline-commands" in text, text[-600:])

    print("OK (0 failures)" if not fails else f"FAILED ({fails} failures)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
