#!/usr/bin/env python3
"""The model of the Pipeline tab (PipelineGraph): every edit made in the tab is
recorded in it, as an edit of the plan or of the layout, and none goes around
the guard (ndmanager --pipeline-links FILE ... model).

  - a freshly loaded pipeline has no edits;
  - each way to edit the plan is recorded as one edit of the plan: a
    parameter set, a value typed in the inspector, a profile, a connection, a
    value carried from a plugin's page, a node added from the palette;
  - a moved node and the top-down switch are edits of the layout, not of the
    plan (NEGATIVE CONTROL for the above);
  - NEGATIVE CONTROL: setting a parameter to the value it has records nothing;
  - saved or not is the graph against what its file holds, not a flag: a
    moved node is a change of the layout, a value changed a change of the
    plan, and going back (the old value, the old place, Undo) is saved again;
    after a save the saved state is the new one;
  - none of these edits was made without asking the guard (unannounced=0);
    NEGATIVE CONTROL: one that is (the test's own `unguarded:`) is counted.

Needs the ndmanager binary (NDMANAGER_BIN, set by ctest, else on PATH) and
Qt's offscreen platform; SKIPPED without them.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

fails = 0
YAML = "generalInfo:\n  date: ~\nacquisitionSystem: {nBits: 16, nChannels: 4, samplingRate: 20000}\nprograms: []\n"
PIPELINE = """nodes:
  - {id: n1, type: ndm_start, pos: [40, 40]}
  - {id: n2, type: ndm_detectspikes, pos: [300, 40], params: {method: cmstd, thresholdFactor: '1.3'}}
  - {id: n3, type: ndm_extractspikes, pos: [560, 40], params: {method: stderiv_C5}}
  - {id: n4, type: ndm_pca, pos: [820, 40], params: {method: stderiv_C5, extra: ''}}
  - {id: n5, type: ndm_klustakwik, pos: [1080, 40]}
edges:
  - {from: n1, to: n2}
  - {from: n2, to: n3}
  - {from: n3, to: n4}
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
        print("test_pipeline_graph_model: SKIPPED (ndmanager not found)")
        return 0
    with tempfile.TemporaryDirectory() as d:
        Path(os.path.join(d, "rat01.yaml")).write_text(YAML)
        Path(os.path.join(d, "rat01.ndm.default.pipeline")).write_text(PIPELINE)
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen", HOME=d)

        def model(*ops):
            r = subprocess.run([nd, "--pipeline-links", "rat01.ndm.default.pipeline", *ops], capture_output=True,
                               text=True, env=env, cwd=d, timeout=120)
            got = [tuple(int(x) for x in re.findall(r"=(\d+)", line)[:3]) for line in r.stdout.splitlines()
                   if line.startswith("model: ")]
            return got, r.stdout + r.stderr

        got, out = model("model")
        check("a freshly loaded pipeline has no edits", got == [(0, 0, 0)], out)

        steps = [("a parameter set", "set:n2.thresholdFactor=1.5"),
                 ("a value typed in the inspector", "type:n4.extra=x"),
                 ("a profile", "profile:n2=standard"),
                 ("a connection", "connect:n4>n5"),
                 ("a value carried from a plugin's page", "plugin:ndm_pca.extra=y")]
        ops = []
        for _, op in steps:
            ops += [op, "model"]
        got, out = model(*ops)
        check("each way to edit the plan is recorded as one edit of the plan: " + ", ".join(s for s, _ in steps),
              [g[:2] for g in got] == [(k, 0) for k in range(1, len(steps) + 1)], out)
        check("none of them was made without asking the guard", got and all(g[2] == 0 for g in got), out)

        got, out = model("set:n2.thresholdFactor=1.5", "model", "move:n5=900,300", "model", "vertical:on", "model")
        check("NEGATIVE CONTROL: a moved node and the top-down switch are edits of the layout, not of the plan",
              got == [(1, 0, 0), (1, 1, 0), (1, 2, 0)], out)

        got, out = model("set:n2.thresholdFactor=1.3", "model", "move:n5=1080,40", "model")
        check("NEGATIVE CONTROL: a parameter set to the value it has, and a node moved to where it is, record nothing",
              got == [(0, 0, 0), (0, 0, 0)], out)

        got, out = model("add:ndm_lfp", "model", "history", "undo", "model")
        check("an entry of the palette activated adds a node: one edit of the plan, asked about, named, and undone",
              got == [(1, 0, 0), (1, 0, 0)] and "undo='add ndm_lfp'" in out
              and re.findall(r"saved=(\w+)", out) == ["no", "yes"], out)
        _, out = model("add:ndm_nosuch", "model")
        check("NEGATIVE CONTROL: a type the palette does not have is refused", "no such plugin in the palette" in out, out)

        # ── saved or not, from the model ──
        own = "save:" + os.path.join(d, "rat01.ndm.default.pipeline")
        _, out = model("model", "move:n5=900,300", "model", "set:n2.thresholdFactor=1.5", "model",
                       "set:n2.thresholdFactor=1.3", "model", "move:n5=1080,40", "model")
        saved = re.findall(r"saved=(\w+)", out)
        check("saved or not is the graph against its file: as loaded yes, a moved node 'layout', a value changed no",
              saved[:3] == ["yes", "layout", "no"], out)
        check("the old value typed again is the layout change only; the node moved back is saved again",
              saved[3:] == ["layout", "yes"], out)
        _, out = model("set:n2.thresholdFactor=1.5", "connect:n4>n5", "model", "undo", "undo", "model")
        saved = re.findall(r"saved=(\w+)", out)
        check("Undo back to the pipeline as loaded is saved again", saved == ["no", "yes"], out)
        keep = Path(os.path.join(d, "rat01.ndm.default.pipeline")).read_text()
        _, out = model("set:n2.thresholdFactor=1.5", own, "model", "undo", "model", "redo", "model")
        saved = re.findall(r"saved=(\w+)", out)
        Path(os.path.join(d, "rat01.ndm.default.pipeline")).write_text(keep)
        check("after a save the saved state is the new one: Undo from it is unsaved (NEGATIVE CONTROL), Redo saved",
              saved == ["yes", "no", "yes"], out)

        got, out = model("unguarded:n2.thresholdFactor=9", "model")
        check("NEGATIVE CONTROL: an edit of the plan made without asking the guard is counted, and said",
              got == [(1, 0, 1)] and "without asking the guard (n2 thresholdFactor)" in out, out)

    print("OK (0 failures)" if not fails else f"FAILED ({fails} failures)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
