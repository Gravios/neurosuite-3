#!/usr/bin/env python3
"""Run Pipeline writes the pipeline file only when the user says so (ndmanager --pipeline-links FILE
press-run:save|saved|cancel: the button, with that answer to its question).

A session in one directory, a pipeline of one filter step (420 Hz).  ndm_start and ndm_pipeline.py are the
real ones; the step is a stand-in that writes down the highPassHz its node gives it.

  - nothing edited: it runs, nothing is asked, the file is not touched;
  - the corner edited to 600, "Run as last saved": the run has 420, the file keeps every byte, and the edit
    is still there, not saved;
  - "Save and run": the file has 600 and so has the run, and nothing is left to save;
  - "Cancel": no run, the file keeps every byte;
  - a node only moved: it runs without a question, and the position is not written;
  - NEGATIVE CONTROL: the plain start (no answer given) refuses a pipeline with edits.

On an ndmanager from before the change there is no such command and the button saved without asking.

Needs the ndmanager binary (NDMANAGER_BIN, set by ctest, else on PATH) and Qt's offscreen platform; SKIPPED
without them.
"""
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.abspath(os.path.join(HERE, "..", "scripts"))
fails = 0

YAML = "generalInfo:\n  date: ~\nacquisitionSystem: {nBits: 16, nChannels: 4, samplingRate: 20000}\nprograms: []\n"
PIPELINE = ("# my notes\nnodes:\n  - {id: n1, type: ndm_start, pos: [40, 40]}\n"
            "  - {id: n2, type: ndm_hipass, pos: [300, 40], params: {highPassHz: '420'}}\n"
            "edges:\n  - {from: n1, to: n2}\n")
STEP = """#!/usr/bin/env bash
awk -F'\\t' '$1 == "highPassHz" { print $2 }' "$NDM_NODE_PARAMS" >> "$STEPLOG"
"""


def check(what, ok, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    if not ok and detail:
        print("        " + str(detail)[-1500:].replace("\n", "\n        "))
    fails += not ok


def main():
    nd = os.environ.get("NDMANAGER_BIN") or shutil.which("ndmanager")
    if not nd or not os.path.isfile(nd):
        print("test_pipeline_run_unsaved: SKIPPED (ndmanager not found)")
        return 0

    def session(*commands):
        """A fresh session, the commands in one ndmanager: (its output, exit code, the corners the runs had, the file after)."""
        with tempfile.TemporaryDirectory() as d:
            s = Path(d, "s")
            Path(d, "bin").mkdir()
            s.mkdir()
            step = Path(d, "bin", "ndm_hipass")
            step.write_text(STEP)
            step.chmod(0o755)
            (s / "s.yaml").write_text(YAML)
            (s / "s.dat").write_bytes(bytes(8000))
            f = s / "s.ndm.default.pipeline"
            f.write_text(PIPELINE)
            env = {k: v for k, v in os.environ.items() if not k.startswith("NDM_")}
            env.update(PATH=os.pathsep.join([str(Path(d, "bin")), SCRIPTS, env.get("PATH", "")]), QT_QPA_PLATFORM="offscreen",
                       STEPLOG=str(Path(d, "steps")), HOME=d, XDG_CONFIG_HOME=str(Path(d, "cfg")))
            r = subprocess.run([nd, "--pipeline-links", str(f), *commands], capture_output=True, text=True, env=env, timeout=300)
            log = Path(d, "steps")
            return r.stdout + r.stderr, r.returncode, log.read_text().split() if log.exists() else [], f.read_text()

    edit = "set:n2.highPassHz=600"
    out, _, ran, after = session("press-run:cancel", "model")
    check("nothing edited: it runs, nothing asked, the file untouched", "press-run: started asked=0" in out and ran == ["420"] and after == PIPELINE, (out, ran))
    out, _, ran, after = session(edit, "press-run:saved", "model")
    check("edited, run as last saved: the run has the saved 420 Hz", "press-run: started asked=1" in out and ran == ["420"], (out, ran))
    check("... the file keeps every byte, and the edit is still there, not saved", after == PIPELINE and "saved=no" in out, (out, after))
    out, _, ran, after = session(edit, "press-run:save", "model")
    check("save and run: the file and the run have 600 Hz, and nothing is left to save",
          "press-run: started asked=1" in out and ran == ["600"] and "highPassHz: '600'" in after and "saved=yes" in out, (out, ran, after))
    out, _, ran, after = session(edit, "press-run:cancel", "model")
    check("cancel: no run, the file keeps every byte", "press-run: not started asked=1" in out and not ran and after == PIPELINE and "saved=no" in out, (out, ran))
    out, _, ran, after = session("move:n2=500,200", "press-run:cancel", "model")
    check("a node only moved: it runs without a question, and the position is not written",
          "press-run: started asked=0" in out and ran == ["420"] and after == PIPELINE and "saved=layout" in out, (out, ran))
    out, rc, ran, after = session(edit, "run")
    check("NEGATIVE CONTROL: a start that was given no answer refuses the edits", rc != 0 and not ran and after == PIPELINE and "not saved" in out, (rc, out, ran))

    print("test_pipeline_run_unsaved: " + ("PASS" if not fails else f"{fails} FAILED"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
