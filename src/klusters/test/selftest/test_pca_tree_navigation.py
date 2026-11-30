#!/usr/bin/env python3
"""Moving through the tree of local PCA spaces (View > Local PCA: Up / Down the Tree, Next Sibling).

The tree of test_pca_tree's first session (merge 3 + 4, split 2 and undo it, rename 2, Save):
ROOT; OPEN 3, OPEN 4, OPEN 2 from it; GROUP from OPEN 3 and 4; two SPLIT nodes (undone) from
OPEN 2.  A second session on the saved clustering:

  - the merged cluster selected, Shift+Y shows the GROUP node's stored space: the features of the
    rows probed are their projection, in numpy, on the basis read from the .pct (within rounding)
    -- NEGATIVE CONTROL: not the features of the space shown before;
  - Up: OPEN 3 (the first parent); Up: ROOT; Up at ROOT: stays (the top of the tree);
  - Down from ROOT: OPEN 2 (the newest node made from it); Next Sibling: OPEN 3 (round to the
    first); Down: GROUP;
  - from OPEN 2, Down: a SPLIT node -- both were undone, so the newest of them;
  - Shift+Y leaves it: the space shown before is back, value for value;
  - NEGATIVE CONTROL: two clusters selected, Shift+Y fits on the selection (no node shown).
"""
import os
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import run as R                    # noqa: E402
import session as S                # noqa: E402
import test_pca_tree as P          # noqa: E402

fails = 0
KEY = lambda c: {"keyCommand": c}   # noqa: E731
Y, UP, DOWN, SIB = KEY("action.localPcaSpace"), KEY("action.localPcaUp"), KEY("action.localPcaDown"), KEY("action.localPcaSibling")
ROWS = list(range(0, 800, 37))


def check(ok, what, extra=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what + (("\n        " + str(extra)) if (not ok and extra) else ""))
    fails += not ok


def project(node, spk, rows):
    """projectSpikeOntoPca of the node's stored basis, on the .spk records (rows, samples, channels)."""
    d, rs, nc = node["data2use"], node["recShift"], node["nComp"]
    out = np.zeros((len(rows), node["nCh"] * nc))
    for ch in range(node["nCh"]):
        x = spk[rows, rs:rs + d, ch].astype(float) - node["means"][ch].astype(float)
        E = node["evec"][ch].astype(float).reshape(nc, d)
        out[:, ch * nc:(ch + 1) * nc] = np.rint(x @ E.T)
    return out


def main():
    klusters = R.skip_without_binary()
    with tempfile.TemporaryDirectory() as d:
        base, clu0 = P.session(d, "pn")
        cluf = f"{base}.clu.{P.METHOD}.1"
        half = np.flatnonzero(clu0 == 2)[::2].tolist()
        R.run(klusters, cluf, [{"group": [3, 4]}, {"wait": 500}, {"select": [2]}, {"multiLasso": [half]}, {"wait": 300},
                               {"undo": True}, {"undo": True}, {"select": [2]}, {"moveToEnd": True}, {"save": True}, {"wait": 500}],
              d, timeout=900, autoRenumber=False, autoRealign=False)
        t = S.read_pct(f"{base}.pct.{P.METHOD}.1")
        N = {n["id"]: n for n in t["nodes"]}
        ids = {(n["action"], n["cluster"]): n["id"] for n in t["nodes"]}
        clu1 = S.read_clu(cluf)
        merged = int(np.unique(clu1[(clu0 == 3) | (clu0 == 4)])[0])
        root, o2, o3 = ids.get(("ROOT", -1)), ids.get(("OPEN", 2)), ids.get(("OPEN", 3))
        group = next(n["id"] for n in t["nodes"] if n["action"] == "GROUP")
        splits = [n["id"] for n in t["nodes"] if n["action"].startswith("SPLIT")]
        spk = S.read_spk(f"{base}.spk.{P.METHOD}.1", S.NSAMP, len(S.CHANS)).reshape(-1, S.NSAMP, len(S.CHANS))

        probe = {"collisionRows": {"rows": ROWS}}
        steps = [{"dump": True}, probe,
                 {"select": [merged]}, Y, {"dump": True}, probe,
                 UP, {"dump": True}, UP, {"dump": True}, UP, {"dump": True},
                 DOWN, {"dump": True}, SIB, {"dump": True}, DOWN, {"dump": True},
                 Y, {"dump": True}, probe,
                 {"select": [int(np.unique(clu1[clu0 == 2])[0])]}, Y, DOWN, {"dump": True}, Y,
                 {"select": [merged, int(np.unique(clu1[clu0 == 2])[0])]}, Y, {"dump": True}, Y]
        rep = R.run(klusters, cluf, steps, d, timeout=900)
        res = rep.get("results", [])
        dumps = [r["dump"] for r in res if "dump" in r]
        probes = [np.array([x["features"] for x in r["records"]], float) for r in res if "collisionRows" in r.get("step", {})]
        nodes = [int(x.get("localPcaNode", -2)) for x in dumps]
        print(f"      nodes shown: {nodes}   (ROOT {root}, OPEN 2/3 {o2}/{o3}, GROUP {group}, SPLIT {splits})")
        check(rep.get("rc") == 0 and len(dumps) == 11 and len(probes) == 3, "the script ran", (rep.get("stderr") or "")[-800:])
        if len(dumps) < 11 or len(probes) < 3:
            return 1
        want = project(N[group], spk, ROWS)
        shown = probes[1][:, :want.shape[1]]
        check(nodes[1] == group and float(np.max(np.abs(shown - want))) <= 1.01,
              "Shift+Y on the merged cluster shows the GROUP node's stored space (its projection, in numpy, within rounding)",
              f"node {nodes[1]}; max |diff| {float(np.max(np.abs(shown - want))):.2f}")
        check(float(np.max(np.abs(probes[0][:, :want.shape[1]] - want))) > 5,
              "NEGATIVE CONTROL: not the features shown before")
        check(nodes[2:5] == [o3, root, root], "Up: OPEN 3 (the first parent), ROOT, and ROOT stays the top", str(nodes[2:5]))
        check(nodes[5:8] == [o2, o3, group], "Down from ROOT: OPEN 2 (the newest); Next Sibling: OPEN 3 (round); Down: GROUP", str(nodes[5:8]))
        check(nodes[8] == -1 and dumps[8]["active"] == P.METHOD and np.array_equal(probes[2], probes[0]),
              "Shift+Y leaves it: the space shown before, value for value", str((nodes[8], dumps[8]["active"])))
        check(nodes[9] in splits and nodes[9] == max(splits),
              "from OPEN 2, Down: a SPLIT node -- both undone, so the newest", str((nodes[9], splits)))
        check(nodes[10] == -1 and dumps[10]["active"] == "local PCA",
              "NEGATIVE CONTROL: two clusters selected, Shift+Y fits on the selection (no node)", str((nodes[10], dumps[10]["active"])))
    print("PASSED" if not fails else f"FAILED ({fails})")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
