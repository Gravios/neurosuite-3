#!/usr/bin/env python3
"""The round badges of a loop in the Pipeline tab (ndmanager --pipeline-links
FILE round:<loop>=<round|all> field:<node>.<param> type:... undo ...).

  - "all" (the default) shows a node's own values; a round's badge shows that
    round's values: the loop table's where it has an entry, else the node's;
  - a value typed in a round's view is that round's own: the loop's table gets
    an entry (the node's value in the other rounds); the node keeps its value;
  - it is one edit of the plan, undone by Undo;
  - typing the node's value back makes the entry say nothing: it goes;
  - a node value changed under "all": the rounds of an entry that held the old
    node value follow it; an entry left saying nothing goes;
  - a loop cut below the round shown: back to "all", a typed value is the node's;
  - NEGATIVE CONTROL: a round the loop does not have, or a loop that does not
    exist, is refused;
  - NEGATIVE CONTROL: under "all" a typed value is the node's, the table untouched.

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

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
YAML = "generalInfo:\n  date: ~\nacquisitionSystem: {nBits: 16, nChannels: 4, samplingRate: 20000}\nprograms: []\n"
PIPELINE = ("nodes:\n  - {id: n1, type: ndm_start, pos: [40, 40]}\n"
            "  - {id: n2, type: ndm_hipass, pos: [300, 40]}\n"
            "  - {id: n3, type: ndm_detectspikes, pos: [560, 40], params: {thresholdFactor: '4', method: standard}}\n"
            "edges:\n  - {from: n1, to: n2}\n  - {from: n2, to: n3}\n"
            "loops:\n  - id: L1\n    rounds: 3\n    nodes: [n2, n3]\n    table:\n"
            "      n3.thresholdFactor: ['4.5', '3.5', '3']\n")
fails = 0


def check(what, ok, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    if not ok and detail:
        print("        " + str(detail)[-1500:].replace("\n", "\n        "))
    fails += not ok


def main():
    nd = os.environ.get("NDMANAGER_BIN") or shutil.which("ndmanager")
    if not nd or not os.path.isfile(nd):
        print("test_pipeline_loop_rounds: SKIPPED (ndmanager not found)")
        return 0
    with tempfile.TemporaryDirectory() as d:
        count = [0]

        def tab(*ops):
            count[0] += 1
            s = os.path.join(d, "s%d" % count[0], "rat01")
            os.makedirs(s)
            Path(os.path.join(s, "rat01.yaml")).write_text(YAML)
            Path(os.path.join(s, "rat01.ndm.default.pipeline")).write_text(PIPELINE)
            out = os.path.join(s, "saved.pipeline")
            r = subprocess.run([nd, "--pipeline-links", "rat01.ndm.default.pipeline", *ops, "save:" + out],
                               capture_output=True, text=True, cwd=s, timeout=240,
                               env=dict(os.environ, QT_QPA_PLATFORM="offscreen", HOME=d))
            text = Path(out).read_text() if os.path.exists(out) else ""
            node = re.search(r"id: n3\b.*?params:(.*?)(?:\n  - |\nedges:)", text, re.S)
            return {"rc": r.returncode, "out": r.stdout + r.stderr, "text": text,
                    "node": node.group(1) if node else "",
                    "fields": [x[7:] for x in r.stdout.splitlines() if x.startswith("field: ")],
                    "plan": re.findall(r"model: plan=(\d+)", r.stdout)}

        t = tab("field:n3.thresholdFactor", "round:L1=2", "field:n3.thresholdFactor", "field:n3.method",
                "round:L1=all", "field:n3.thresholdFactor")
        check("'all' shows the node's value, a round its table value or else the node's",
              t["fields"] == ["n3.thresholdFactor = 4 (all)", "n3.thresholdFactor = 3.5 (round 2)",
                              "n3.method = standard (round 2)", "n3.thresholdFactor = 4 (all)"], t["out"])

        t = tab("round:L1=3", "type:n3.method=adaptive", "field:n3.method", "round:L1=1", "field:n3.method", "model")
        check("a value typed in round 3's view is round 3's own: a table entry, the other rounds the node's",
              "n3.method: [standard, standard, adaptive]" in t["text"].replace("'", ""), t["text"])
        check("the node keeps its own value", re.search(r"method: '?standard", t["node"]), t["node"])
        check("round 3 shows it, round 1 the node's",
              t["fields"] == ["n3.method = adaptive (round 3)", "n3.method = standard (round 1)"], t["out"])
        check("it is one edit of the plan", t["plan"] == ["1"], t["out"])

        t = tab("round:L1=3", "type:n3.method=adaptive", "undo")
        check("Undo takes it back", "n3.method" not in t["text"], t["text"])

        t = tab("round:L1=2", "type:n3.thresholdFactor=4", "round:L1=1", "type:n3.thresholdFactor=4",
                "round:L1=3", "type:n3.thresholdFactor=4")
        check("the node's value typed back in every round: the entry goes",
              "n3.thresholdFactor" not in t["text"].split("loops:")[-1], t["text"])

        t = tab("round:L1=2", "type:n3.method=adaptive", "round:L1=all", "type:n3.method=template")
        check("the rounds without a value of their own follow a new node value (round 2 keeps its own)",
              "n3.method: [template, adaptive, template]" in t["text"].replace("'", ""), t["text"])
        t = tab("round:L1=2", "type:n3.method=adaptive", "round:L1=all", "type:n3.method=adaptive")
        check("... and an entry that then says nothing goes", "n3.method" not in t["text"].split("loops:")[-1], t["text"])
        t = tab("round:L1=3", "inspect:n3", "flow:n3.looprounds=2", "inspect:n2", "inspect:n3",
                "field:n3.method", "type:n3.thresholdFactor=9")
        check("a loop cut below the round shown: the inspector shows the node's values, and a value typed is the node's",
              t["fields"] == ["n3.method = standard (all)"] and re.search(r"thresholdFactor: '?9", t["node"])
              and "rounds: 2" in t["text"], t["out"] + t["text"])
        t = tab("round:L1=4")
        check("NEGATIVE CONTROL: a round the loop does not have is refused", t["rc"] != 0, t["out"])
        t = tab("round:L9=1")
        check("NEGATIVE CONTROL: a loop that does not exist is refused", t["rc"] != 0, t["out"])
        t = tab("type:n3.method=adaptive")
        check("NEGATIVE CONTROL: under 'all' a typed value is the node's, the table untouched",
              re.search(r"method: '?adaptive", t["node"]) and "n3.method" not in t["text"], t["text"])
    print("OK (0 failures)" if not fails else f"FAILED ({fails} failures)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
