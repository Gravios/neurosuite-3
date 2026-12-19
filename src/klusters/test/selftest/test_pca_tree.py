#!/usr/bin/env python3
"""Klusters records the tree of local PCA spaces of a curation (formats/pct.md).

Every logged step that changes a cluster's members makes a node for each cluster it leaves: the
per-channel PCA fitted on that cluster's spikes, aligned inside it, its parents the clusters it
took spikes from.  A cluster is known by its members, so a rename (or an undo) finds its node
again.  Save writes the tree as <base>.pct.<method>.<group>, in its commit.

A session under a method of its own (a "standard" session has no curation log, and no tree), units
2 and 3 and cluster 4 = a third of unit 3's spikes; its .res jittered by up to 2 samples:

  - merge 3 + 4, split half of cluster 2 off and undo it, rename cluster 2 (T), Save:
      * a ROOT node: the whole group, fitted as stored (no shift);
      * an OPEN node for 3, for 4 and for 2 -- each from ROOT, its members those clusters' rows;
      * the GROUP node: its parents the nodes of 3 and 4, its members the merged cluster's rows in
        the saved .clu;
      * the split's nodes, undone (status 1), from the node of 2;
      * aligned inside the cluster: the merged cluster's largest eigenvalue on its biggest channel
        below the one as stored, and a mean shift of about the jitter's (NEGATIVE CONTROL: ROOT,
        not aligned, shift 0 and the same spectra);
      * NEGATIVE CONTROL: the rename made no node;
  - a second session on the saved clustering merges the renamed 2 and the merged cluster: the
    tree read back keeps the first session's nodes, and the new GROUP node's parents are the OPEN
    node of 2 (found by its members, under another id, as they were after the undo) and the first
    GROUP node;
  - NEGATIVE CONTROL: the same steps in a "standard" session write no tree;
  - NEGATIVE CONTROL: a .pct Klusters cannot read is left as it is.
"""
import os
import sys
import tempfile

import numpy as np
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import run as R       # noqa: E402
import session as S   # noqa: E402

fails = 0
METHOD = "raw"


def check(ok, what, extra=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what + (("\n        " + str(extra)) if (not ok and extra) else ""))
    fails += not ok


def session(d, name, method=METHOD):
    base, m = S.make_session(d, name, n_per_unit=400, method=method)
    clu = m["clu"].copy()
    three = np.flatnonzero(clu == 3)
    clu[three[::3]] = 4
    with open(f"{base}.clu.{method}.1", "wb") as fh:
        np.array([np.unique(clu).size], np.int32).tofile(fh)
        clu.astype(np.int32).tofile(fh)
    return base, clu


def by(nodes, **kw):
    return [n for n in nodes if all(n.get(k) == v for k, v in kw.items())]


def main():
    klusters = R.skip_without_binary()
    with tempfile.TemporaryDirectory() as d:
        base, clu0 = session(d, "pt")
        cluf = f"{base}.clu.{METHOD}.1"
        pct = f"{base}.pct.{METHOD}.1"
        half = np.flatnonzero(clu0 == 2)[::2].tolist()
        # (a lasso split puts two steps on the undo stack: both are taken back)
        steps = [{"group": [3, 4]}, {"wait": 500},
                 {"select": [2]}, {"multiLasso": [half]}, {"wait": 300}, {"undo": True}, {"undo": True},
                 {"select": [2]}, {"moveToEnd": True},
                 {"save": True}, {"wait": 500}]
        rep = R.run(klusters, cluf, steps, d, timeout=900, autoRenumber=False, autoRealign=False)
        check(rep.get("rc") == 0, "the script ran", (rep.get("stderr") or "")[-1200:])
        if not os.path.exists(pct):
            check(False, "Save wrote the tree", sorted(os.listdir(d)))
            return 1
        t = S.read_pct(pct)
        N = t["nodes"]
        clu1 = S.read_clu(cluf)
        print("      nodes: " + ", ".join(f"{n['id']}:{n['action']}/{n['cluster']}<-{n['parents']}{' undone' if n['status'] else ''}" for n in N))
        check(t["method"] == METHOD and t["nChannels"] == len(S.CHANS) and t["nSamples"] == S.NSAMP,
              "the tree is of the .clu's space and its geometry", str({k: t[k] for k in ("method", "nChannels", "nSamples")}))
        root = by(N, action="ROOT")
        check(len(root) == 1 and root[0]["cluster"] == -1 and root[0]["nSpikes"] == clu0.size and root[0]["maxShift"] == 0
              and root[0]["meanAbsShift"] == 0 and not root[0]["parents"],
              "a ROOT node: the whole group, fitted as stored", str(root))
        rid = root[0]["id"] if root else -1
        opens = {n["cluster"]: n for n in by(N, action="OPEN")}
        ok_open = all(c in opens and opens[c]["parents"] == [rid]
                      and opens[c]["members"] == S.members_hash(np.flatnonzero(clu0 == c)) for c in (2, 3, 4))
        check(ok_open, "an OPEN node for 2, 3 and 4, from ROOT, their members those clusters' rows",
              str({c: (n["parents"], n["nSpikes"]) for c, n in opens.items()}))
        groups = by(N, action="GROUP")
        merged = np.flatnonzero((clu0 == 3) | (clu0 == 4))
        g = groups[0] if len(groups) == 1 else {}
        merged_id = int(np.unique(clu1[merged])[0]) if np.unique(clu1[merged]).size == 1 else None
        two = np.flatnonzero(clu0 == 2)
        renamed_to = int(np.unique(clu1[two])[0]) if np.unique(clu1[two]).size == 1 else None
        check(g and sorted(g["parents"]) == sorted([opens[3]["id"], opens[4]["id"]]) and g["nSpikes"] == merged.size
              and g["members"] == S.members_hash(merged) and merged_id == g["cluster"],
              "the GROUP node: from the nodes of 3 and 4, its members the merged cluster's", str(g.get("parents") if g else groups))
        check(renamed_to is not None and renamed_to != 2, f"cluster 2, whole again after the undo, renamed to {renamed_to} (T)")
        splits = [n for n in N if n["action"].startswith("SPLIT")]
        check(bool(splits) and all(n["status"] == 1 and n["parents"] == [opens[2]["id"]] for n in splits),
              "the split's nodes: undone, from the node of 2", str([(n["action"], n["parents"], n["status"]) for n in splits]))
        check(not by(N, action="RENUMBER_PARTIAL") and len(N) == 1 + 3 + 1 + len(splits),
              "NEGATIVE CONTROL: the rename made no node (cluster 2 is found by its members)",
              str([n["action"] for n in N]))
        if g and g.get("nFit", 0) > 0:
            top = int(np.argmax([float(np.ptp(m)) for m in g["means"]]))
            ratio = float(g["evalAligned"][top][0] / g["evalStored"][top][0])
            check(g["maxShift"] == 4 and 0.5 < g["meanAbsShift"] < 2.0 and ratio < 0.8,
                  f"aligned inside the cluster: mean shift {g['meanAbsShift']:.2f} samples, the biggest channel's largest "
                  f"eigenvalue {ratio:.2f} of the one as stored", str((g["maxShift"], g["meanAbsShift"], ratio)))
            r = root[0]
            same = all(np.allclose(r["evalAligned"][ch], r["evalStored"][ch], rtol=1e-4) for ch in range(r["nCh"]))
            check(same, "NEGATIVE CONTROL: ROOT, not aligned, has the same spectra aligned and as stored")
        else:
            check(False, "the GROUP node has a basis", str(g))

        # ── a second session: the tree read back, the identities kept ──
        steps2 = [{"group": [renamed_to, merged_id]}, {"wait": 500}, {"save": True}, {"wait": 500}]
        rep = R.run(klusters, cluf, steps2, d, timeout=900, autoRenumber=False, autoRealign=False)
        t2 = S.read_pct(pct)
        N2 = t2["nodes"]
        old = {n["id"] for n in N}
        new = [n for n in N2 if n["id"] not in old]
        g2 = [n for n in new if n["action"] == "GROUP"]
        check(rep.get("rc") == 0 and {n["id"] for n in N2} >= old and all(n["session"] != N[0]["session"] for n in new)
              and len(g2) == 1 and sorted(g2[0]["parents"]) == sorted([opens[2]["id"], g["id"]]) and len(new) == 1,
              "a second session keeps the first one's nodes; its merge of the renamed 2 and the merged cluster comes from "
              "the OPEN node of 2 (its members as after the undo, another id) and the first GROUP node",
              str([(n["action"], n["cluster"], n["parents"]) for n in new]))

    # ── NEGATIVE CONTROLS ──
    with tempfile.TemporaryDirectory() as d:
        base, _ = session(d, "ps", method="standard")
        R.run(klusters, f"{base}.clu.standard.1", [{"group": [3, 4]}, {"wait": 500}, {"save": True}, {"wait": 300}], d,
              timeout=900, autoRenumber=False, autoRealign=False)
        check(not [f for f in os.listdir(d) if ".pct." in f], "NEGATIVE CONTROL: a standard session (no curation log) writes no tree")
    with tempfile.TemporaryDirectory() as d:
        base, _ = session(d, "pu")
        pct = f"{base}.pct.{METHOD}.1"
        Path(pct).write_bytes(b"not a tree")
        rep = R.run(klusters, f"{base}.clu.{METHOD}.1", [{"group": [3, 4]}, {"wait": 500}, {"save": True}, {"wait": 300}], d,
                    timeout=900, autoRenumber=False, autoRealign=False)
        check(Path(pct).read_bytes() == b"not a tree" and "cannot be read" in rep.get("stderr", ""),
              "NEGATIVE CONTROL: a .pct Klusters cannot read is left as it is, and the log says why", (rep.get("stderr") or "")[-400:])
    print("PASSED" if not fails else f"FAILED ({fails})")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
