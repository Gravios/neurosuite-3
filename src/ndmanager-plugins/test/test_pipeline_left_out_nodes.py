#!/usr/bin/env python3
"""
A node that does not run passes its parents on one by one: the steps behind it run once.

ndm_pipeline.py lets a disabled node, and a node left out of a round (rounds:), pass its parents on
to its children.  It passed them on as one list, and a child takes a parent that brings several
steps for a multi-node's rows, to run once per row.  So behind a left-out node with two parents the
child ran twice -- under one key where the parents have no rows (d@r2 and d@r2), with the second
copy on a base one strip further (s1s2 in round 2).  `check` said nothing.

  1. Four nodes (a and b into c, c into d; c in round 1 only): round 2 has one d, on round 2's base,
     and it waits for both a and b.
  2. A parent that is one row of a multi-node and a parent without rows, through a left-out node:
     the child runs once (it ran as d and as d#1).
  3. The shipped cluster-morpho pipeline with a third round that leaves the sort, its PCA and the
     gate out: one strip per round, on bases e, es1 and es1s2; the strip of the file's last pass
     after the loop on es1s2s3, and the LFP on es1s2s3s4.
  4. Every shipped pipeline: each step has its own key.
  5. A plan with two steps under one key is refused (unique_keys).
  NEGATIVE CONTROL: the rows of one multi-node through a left-out node still run the child once per
  row -- the count that 1 to 3 hold at one is not always one.

Needs PyYAML.
"""
import copy
import importlib.util
import json
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
PLANNER = HERE.parent / "scripts" / "ndm_pipeline.py"
FILES = HERE.parents[2] / "templates" / "pipelines"
fails = 0

TWO_PARENTS = """nodes:
  - {id: n1, type: ndm_start, params: {}}
  - {id: a, type: ndm_extractspikes, params: {method: standard}}
  - {id: b, type: ndm_extractspikes, params: {method: stderiv}}
  - {id: c, type: ndm_klustakwik, params: {}, rounds: '1'}
  - {id: d, type: ndm_stripdat, params: {naming: lineage}}
edges:
  - {from: n1, to: a}
  - {from: n1, to: b}
  - {from: a, to: c}
  - {from: b, to: c}
  - {from: c, to: d}
loops:
  - {id: L1, rounds: 2, nodes: [a, b, c, d]}
"""
# m is a multi-node (two rows); c hangs on its row 1 and on b, and is left out of round 2
ROW_AND_NODE = """nodes:
  - {id: n1, type: ndm_start, params: {}}
  - id: m
    type: ndm_extractspikes
    params: {method: ''}
    rows: [{method: standard}, {method: stderiv}]
  - {id: b, type: ndm_pca, params: {method: standard}}
  - {id: c, type: ndm_klustakwik, params: {}, rounds: '1'}
  - {id: d, type: ndm_stripdat, params: {naming: lineage}}
edges:
  - {from: n1, to: m}
  - {from: m, to: b, row: 1}
  - {from: m, to: c, row: 1}
  - {from: b, to: c}
  - {from: c, to: d}
loops:
  - {id: L1, rounds: 2, nodes: [m, b, c, d]}
"""
# c hangs on the multi-node m alone (both rows) and is left out of round 2: d runs once per row
ROWS_ONLY = """nodes:
  - {id: n1, type: ndm_start, params: {}}
  - id: m
    type: ndm_extractspikes
    params: {method: ''}
    rows: [{method: standard}, {method: stderiv}]
  - {id: c, type: ndm_pca, params: {method: '${method}'}, rounds: '1'}
  - {id: d, type: ndm_klustakwik, params: {method: '${method}'}}
edges:
  - {from: n1, to: m}
  - {from: m, to: c}
  - {from: c, to: d}
loops:
  - {id: L1, rounds: 2, nodes: [m, c, d]}
"""


def check(ok, what, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    if not ok and detail:
        print("        " + str(detail).replace("\n", "\n        ")[-1500:])
    fails += not ok


def plan(text, d):
    f = Path(d) / "p.pipeline"
    f.write_text(text)
    c = subprocess.run([sys.executable, str(PLANNER), "check", str(f)], capture_output=True, text=True)
    r = subprocess.run([sys.executable, str(PLANNER), "plan", str(f)], capture_output=True, text=True)
    steps = [json.loads(ln) for ln in r.stdout.splitlines() if ln.startswith("{")]
    return steps, c.returncode, r.returncode, r.stderr


def of(steps, node, rnd):
    return [s for s in steps if s["node"] == node and s["round"] == rnd]


def main():
    try:
        import yaml
    except ImportError:
        print("test_pipeline_left_out_nodes: SKIP (PyYAML not installed)")
        return 0
    with tempfile.TemporaryDirectory() as d:
        steps, c, r, err = plan(TWO_PARENTS, d)
        d2 = of(steps, "d", 2)
        check(c == 0 and r == 0 and len(d2) == 1 and d2[0]["key"] == "d@r2" and d2[0]["base"] == "s1"
              and d2[0]["deps"] == ["a@r2", "b@r2"],
              "a left-out node with two parents: the node behind it runs once in round 2, on round 2's base, and waits for both",
              f"{[(s['key'], s['base'], s['deps']) for s in d2]}\n{err}")

        steps, c, r, err = plan(ROW_AND_NODE, d)
        d2 = of(steps, "d", 2)
        check(c == 0 and r == 0 and len(d2) == 1 and d2[0]["base"] == "s1" and set(d2[0]["deps"]) == {"m@r2#1", "b@r2"},
              "a row of a multi-node and a node without rows, through a left-out node: the node behind it runs once",
              f"{[(s['key'], s['base'], s['deps']) for s in d2]}\n{err}")

        doc = yaml.safe_load((FILES / "two-round-cluster-morpho.pipeline").read_text())
        three = copy.deepcopy(doc)
        for n in three["nodes"]:
            if n["id"] in ("n6", "n7", "n8", "n9", "n10"):      # stderiv extraction, both PCAs, the sort, the gate
                n["rounds"] = "1,2"
        lp = three["loops"][0]
        lp["rounds"] = 3
        lp["table"] = {k: v + v[-1:] for k, v in lp["table"].items()}
        steps, c, r, err = plan(yaml.safe_dump(three, sort_keys=False), d)
        strips = [(s["key"], s["base"]) for s in steps if s["type"] == "ndm_stripdat" and s["round"]]
        after = [s["base"] for s in steps if s["type"] == "ndm_stripdat" and not s["round"]]
        lfp = [s["base"] for s in steps if s["type"] == "ndm_lfp"]
        keys = [s["key"] for s in steps]
        check(c == 0 and r == 0 and strips == [("n11@r1", "e"), ("n11@r2", "es1"), ("n11@r3", "es1s2")]
              and after == ["es1s2s3"] and lfp == ["es1s2s3s4"] and len(keys) == len(set(keys)),
              "the cluster-morpho pipeline with a third round without sort and gate: one strip per round (e, es1, es1s2), "
              "the last pass's strip after the loop on es1s2s3, the LFP on es1s2s3s4", f"{strips} {after} {lfp}\n{err}")

        for f in sorted(FILES.glob("*.pipeline")):
            steps, c, r, err = plan(f.read_text(), d)
            keys = [s["key"] for s in steps]
            check(c == 0 and r == 0 and keys and len(keys) == len(set(keys)), f"{f.name}: each of its {len(keys)} steps has its own key", err)

        spec = importlib.util.spec_from_file_location("ndm_pipeline", PLANNER)
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        one = [{"key": "a", "node": "a"}, {"key": "d@r2", "node": "d"}]
        unique_keys = getattr(mod, "unique_keys", None)
        ok_unique, refused = False, "no unique_keys in ndm_pipeline.py"
        if unique_keys is not None:
            try:
                ok_unique = unique_keys(one) == one
            except mod.PipelineError:
                ok_unique = False
            try:
                unique_keys(one + [{"key": "d@r2", "node": "d"}])
                refused = ""
            except mod.PipelineError as exc:
                refused = str(exc)
        check(ok_unique and "both d@r2" in refused, "a plan with two steps under one key is refused; one with a key each is taken",
              refused)

        steps, c, r, err = plan(ROWS_ONLY, d)
        d2 = of(steps, "d", 2)
        check(c == 0 and r == 0 and sorted(s["key"] for s in d2) == ["d@r2#1", "d@r2#2"]
              and [s["deps"] for s in sorted(d2, key=lambda s: s["key"])] == [["m@r2#1"], ["m@r2#2"]]
              and sorted(dict(s["params"])["method"] for s in d2) == ["standard", "stderiv"],
              "NEGATIVE CONTROL: the rows of one multi-node through a left-out node still run the node behind it once per row",
              f"{[(s['key'], s['deps'], s['params']) for s in d2]}\n{err}")
    print("test_pipeline_left_out_nodes:", "PASS" if not fails else f"{fails} FAILED")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
