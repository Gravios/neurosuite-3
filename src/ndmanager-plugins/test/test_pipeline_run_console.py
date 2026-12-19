#!/usr/bin/env python3
"""Run Pipeline in ndmanager's Pipeline tab: the run, its console and its log
(ndmanager --pipeline-links FILE run | run:nowait | marks | stop | console).

A session kept in one directory, a pipeline of two steps; ndm_start and
ndm_pipeline.py are the real ones, the steps are stand-ins.

  - run: ndm_start runs the steps; the console shows a line for the start,
    what the steps print, and a line with the exit status; the same is in
    <session>.ndm.default.log beside the pipeline file, without colour codes
    (NEGATIVE CONTROL: ndm_start does print them);
  - a second run is added to the log, not written over it;
  - while a step runs, its node is the running one (marks); stop ends the
    step, the run ends with exit 130, the run's lock is released, and the
    step after it was not started;
  - a step that fails: the exit status in the last line is 1;
  - NEGATIVE CONTROL: a pipeline file not named as a run's file, and ndm_start
    missing from PATH, are refused with the reason, nothing run.

Needs the ndmanager binary (NDMANAGER_BIN, set by ctest, else on PATH) and
Qt's offscreen platform; SKIPPED without them.
"""
import os
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.abspath(os.path.join(HERE, "..", "scripts"))
fails = 0

YAML = "generalInfo:\n  date: ~\nacquisitionSystem: {nBits: 16, nChannels: 4, samplingRate: 20000}\nprograms: []\n"
PIPELINE = ("nodes:\n  - {id: n1, type: ndm_start, pos: [40, 40]}\n  - {id: n2, type: ndm_hipass, pos: [300, 40]}\n"
            "  - {id: n3, type: ndm_lfp, pos: [560, 40]}\n"
            "edges:\n  - {from: n1, to: n2}\n  - {from: n2, to: n3}\n")
STEP = """#!/usr/bin/env bash
echo "$(basename "$0") on $1"
echo "$(basename "$0") $1" >> "$STEPLOG"
if [ "$(basename "$0")" = ndm_hipass ] && [ -n "${PROGRESS:-}" ]; then
    # as the real steps count: many lines, of which the last matters
    for p in 0 20 40; do echo "$1 [FILTER] $p%"; done
    sleep "${HIPASS_SLEEP:-0}"
    for p in 60 80 100; do echo "$1 [FILTER] $p%"; done
    echo "kept 50% of the windows [as said] in the middle of a line"
    for p in 0 50 100; do echo "$1 [WRITE] $p%"; done
    for p in 0 100; do echo "$1-tmp [WRITE] $p%"; done
    exit 0
fi
[ "$(basename "$0")" = ndm_hipass ] && sleep "${HIPASS_SLEEP:-0}"
[ "$(basename "$0")" = "${FAIL_STEP:-none}" ] && exit 1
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
        print("test_pipeline_run_console: SKIPPED (ndmanager not found)")
        return 0
    with tempfile.TemporaryDirectory() as d:
        bindir = os.path.join(d, "bin")
        os.mkdir(bindir)
        for name in ("ndm_hipass", "ndm_lfp"):
            path = os.path.join(bindir, name)
            Path(path).write_text(STEP)
            os.chmod(path, 0o755)
        steplog = os.path.join(d, "steps.log")
        base_env = dict(os.environ, QT_QPA_PLATFORM="offscreen", HOME=d, STEPLOG=steplog,
                        PATH=os.pathsep.join([bindir, SCRIPTS, os.environ.get("PATH", "")]))

        def session(name):
            s = os.path.join(d, name, "rat01")
            os.makedirs(s)
            Path(os.path.join(s, "rat01.yaml")).write_text(YAML)
            Path(os.path.join(s, "rat01.ndm.default.pipeline")).write_text(PIPELINE)
            open(steplog, "w").close()
            return s

        def tab(s, *ops, env=None, file="rat01.ndm.default.pipeline"):
            r = subprocess.run([nd, "--pipeline-links", file, *ops], capture_output=True, text=True,
                               env=dict(base_env, **(env or {})), cwd=s, timeout=240)
            console = [x[9:] for x in r.stdout.splitlines() if x.startswith("console: ")]
            running = [x[9:].split() for x in r.stdout.splitlines() if x.startswith("running:")]
            return r.returncode, console, running, r.stderr

        # ── a run, its console and its log ──
        s = session("a")
        rc, console, _, err = tab(s, "run", "console")
        log = os.path.join(s, "rat01.ndm.default.log")
        text = Path(log).read_text() if os.path.isfile(log) else ""
        check("run: the steps run, in order", rc == 0 and Path(steplog).read_text().split("\n")[:2] == ["ndm_hipass rat01", "ndm_lfp rat01"],
              Path(steplog).read_text() + err)
        check("the console shows the start, what the steps print, and the exit status",
              any(x.startswith("====") and "ndm_start rat01  (pipeline default)" in x for x in console)
              and "ndm_hipass on rat01" in console and "ndm_lfp on rat01" in console
              and any("ended: exit 0 (done) ====" in x for x in console), "\n".join(console))
        check("the same is in <session>.ndm.default.log beside the pipeline file",
              text and [x for x in text.split("\n") if x.strip()] == [x for x in console if x.strip()], text)
        raw = subprocess.run(["bash", os.path.join(SCRIPTS, "ndm_start"), "rat01"], capture_output=True, text=True,
                             env=base_env, cwd=s)
        check("without colour codes (NEGATIVE CONTROL: ndm_start prints them)",
              "\x1b[" not in text and "\x1b[" in raw.stdout + raw.stderr, repr(text[:200]))
        rc, console, _, err = tab(s, "run", "console")
        text = Path(log).read_text()
        check("a second run is added to the log (two runs in it); its steps were done already",
              rc == 0 and text.count("ndm_start rat01  (pipeline default)") == 2 and text.count("ended: exit 0") == 2
              and "done in an earlier run" in text, text[-600:])

        # ── the running node, and a stop ──
        s = session("b")
        t0 = time.time()
        rc, console, running, err = tab(s, "run:nowait", "marks", "stop", "marks", "console", env={"HIPASS_SLEEP": "60"})
        took = time.time() - t0
        check("while a step runs its node is the running one",
              rc == 0 and len(running) == 2 and running[0] == ["n2"], f"{running} {err}")
        check("stop: the step is ended, the run ends with exit 130, well before the step would have",
              any("ended: exit 130 (stopped) ====" in x for x in console) and any("interrupted" in x for x in console)
              and took < 40 and running[1] == [], f"{took:.0f} s\n" + "\n".join(console))
        left = subprocess.run(["pgrep", "-f", "sleep 60"], capture_output=True, text=True).stdout.split()
        check("nothing of it is left: no step process, no run lock, the step after it not started",
              not left and not os.path.exists(os.path.join(s, "rat01.ndm.lock"))
              and "ndm_lfp" not in Path(steplog).read_text(), f"{left} {os.listdir(s)} {Path(steplog).read_text()}")

        # ── a stop from another window (ndmanager closed and opened again, or a second one) ──
        s = session("b2")
        tab(s, "run:nowait", env={"HIPASS_SLEEP": "70"})          # this ndmanager ends; the run goes on
        going = os.path.isdir(os.path.join(s, "rat01.ndm.lock"))
        t0 = time.time()
        rc, console, running, err = tab(s, "marks", "stop", "marks", "console")
        took = time.time() - t0
        left = subprocess.run(["pgrep", "-f", "sleep 70"], capture_output=True, text=True).stdout.split()
        check("a run started by another ndmanager is shown as running, and Stop ends it there too",
              rc == 0 and going and len(running) == 2 and running[0] == ["n2"] and running[1] == [] and took < 40
              and not left and not os.path.exists(os.path.join(s, "rat01.ndm.lock"))
              and any("ended: exit 130 (stopped) ====" in x for x in console), f"{took:.0f} s {running} {left}\n" + "\n".join(console) + err)
        rc, console, running, err = tab(s, "stop", "marks")
        check("NEGATIVE CONTROL: with no run going, stop does nothing and ends at once",
              rc == 0 and running == [[]], f"{running} {err}")

        # ── a failing step ──
        s = session("c")
        rc, console, _, err = tab(s, "run", "console", env={"FAIL_STEP": "ndm_hipass"})
        check("a step that fails: the last line gives exit 1, and the step after it is not run",
              any("ended: exit 1 (failed) ====" in x for x in console) and "ndm_lfp" not in Path(steplog).read_text(), "\n".join(console))

        # ── the run's state, as the controller reads it from the run's files ──
        def state(s, *ops, env=None):
            r = subprocess.run([nd, "--pipeline-links", "rat01.ndm.default.pipeline", *ops, "lock", "model"],
                               capture_output=True, text=True, env=dict(base_env, **(env or {})), cwd=s, timeout=240)
            return [x.split("run=")[1] for x in r.stdout.splitlines() if x.startswith("model: ")]
        got = {"new": state(session("s1")), "over": state(session("s2"), "run"),
               "failed": state(session("s3"), "run", env={"FAIL_STEP": "ndm_hipass"}),
               "going": state(session("s4"), "run:nowait", env={"HIPASS_SLEEP": "60"})}
        tab(os.path.join(d, "s4", "rat01"), "stop")               # nothing of it goes on into the checks below
        s5 = session("s5")
        tab(s5, "run:nowait", "stop", env={"HIPASS_SLEEP": "60"})
        got["stopped"] = state(s5)
        check("the run's state: idle before a run, finished after it, failed, running, stopped (read from the run's files)",
              got == {"new": ["idle"], "over": ["finished"], "failed": ["failed"], "going": ["running"],
                      "stopped": ["stopped"]}, got)

        # ── a run started in this window, and the window goes on to another session ──
        sa, sb = session("w1"), session("w2")
        fa, fb = (os.path.join(x, "rat01.ndm.default.pipeline") for x in (sa, sb))
        r = subprocess.run([nd, "--pipeline-links", fa, "run:nowait", "lock", "load:" + fb, "lock", "model",
                            "set:n2.highPassHz=700", "load:" + fa, "lock", "stop"],
                           capture_output=True, text=True, env=dict(base_env, HIPASS_SLEEP="60"), cwd=sa, timeout=240)
        locks = [x[6:].split()[0] for x in r.stdout.splitlines() if x.startswith("lock: ")]
        check("a run locks the session it runs on; another session opened in the same window is free "
              "(NEGATIVE CONTROL: back on the first, locked again)",
              r.returncode == 0 and locks == ["locked", "free", "locked"] and "run=idle" in r.stdout
              and "refused" not in r.stdout and not os.path.exists(os.path.join(sa, "rat01.ndm.lock")),
              r.stdout + r.stderr)

        # ── progress lines ──
        s = session("g1")
        rc, console, _, err = tab(s, "run", "console", "progress", env={"PROGRESS": "1"})
        text = Path(os.path.join(s, "rat01.ndm.default.log")).read_text()
        counted = [x for x in text.splitlines() if x.endswith("%")]
        check("the log keeps the last progress line of each stretch (of 14 lines, 3), in their order",
              rc == 0 and counted == ["rat01 [FILTER] 100%", "rat01 [WRITE] 100%", "rat01-tmp [WRITE] 100%"], text)
        check("NEGATIVE CONTROL: a line with a percentage in its middle, and the lines around, are kept as they are",
              "kept 50% of the windows [as said] in the middle of a line" in text and "ndm_lfp on rat01" in text
              and text.index("[FILTER] 100%") < text.index("kept 50%") < text.index("rat01 [WRITE] 100%"), text)
        check("after the run nothing is counted: no progress file, no progress line under the console",
              not os.path.exists(os.path.join(s, "rat01.ndm.default.log.progress")), os.listdir(s))
        s = session("g2")
        r = subprocess.run([nd, "--pipeline-links", "rat01.ndm.default.pipeline", "run:nowait", "progress", "console", "stop",
                            "progress"], capture_output=True, text=True,
                           env=dict(base_env, PROGRESS="1", HIPASS_SLEEP="60"), cwd=s, timeout=240).stdout
        shown = [x[10:] for x in r.splitlines() if x.startswith("progress: ")]
        during = [x for x in r.splitlines() if x.startswith("console: ") and "[FILTER]" in x]
        text = Path(os.path.join(s, "rat01.ndm.default.log")).read_text()
        check("while a step counts, the line it is at is shown under the console (and is not yet in the log); "
              "a stop leaves that line in the log, and nothing shown",
              shown == ["rat01 [FILTER] 40%", ""] and not during and "rat01 [FILTER] 40%" in text
              and "[FILTER] 20%" not in text, r + text)

        s = session("g3")
        with open(os.path.join(s, "rat01.ndm.default.log.progress"), "w") as f:
            f.write("rat01 [OLD] 99%\n")      # left by a run killed outright
        r = subprocess.run([nd, "--pipeline-links", "rat01.ndm.default.pipeline", "run:nowait", "pause:1500", "progress",
                            "stop"], capture_output=True, text=True,
                           env=dict(base_env, HIPASS_SLEEP="60"), cwd=s, timeout=240).stdout
        shown = [x[10:] for x in r.splitlines() if x.startswith("progress: ")]
        check("a progress file a killed run left is not shown by the next run (it shows nothing until a step counts)",
              shown == [""], r)

        # ── refusals ──
        s = session("d")
        shutil.copy(os.path.join(s, "rat01.ndm.default.pipeline"), os.path.join(s, "other.pipeline"))
        rc, console, _, err = tab(s, "run", file="other.pipeline")
        check("NEGATIVE CONTROL: a file not named <session>.ndm.<name>.pipeline is refused, nothing run",
              rc != 0 and "not named <session>.ndm.<name>.pipeline" in err and not Path(steplog).read_text(), err)
        bare = os.pathsep.join(p for p in base_env["PATH"].split(os.pathsep) if not os.path.isfile(os.path.join(p, "ndm_start")))
        rc, console, _, err = tab(s, "run", env={"PATH": bare})
        check("NEGATIVE CONTROL: without ndm_start on PATH the run is refused, saying so",
              rc != 0 and "ndm_start was not found" in err and not os.path.exists(os.path.join(s, "rat01.ndm.default.log")), err)

    print("OK (0 failures)" if not fails else f"FAILED ({fails} failures)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
