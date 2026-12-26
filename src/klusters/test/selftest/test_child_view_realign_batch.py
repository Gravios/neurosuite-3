#!/usr/bin/env python3
"""Clusters > Realign in the child view takes the children of the selected parents.

It used to take every child of every parent, whatever was selected: with one parent's children on
the screen, the whole session was realigned.

Session of test_child_ids.py: parents 2, 3, 5, 7 (200 spikes each).  After the load parent 2 has
children 10002 and 20002, parent 3 has 10003, parent 5 has 20000 and 20001, parent 7 has 10007.
Every spike's time is off by -2 .. +2 samples, so a realign moves spikes of every cluster it takes.

  1. Parent 2 clicked in the parent palette and its child 20002 in the child palette (the child
     view), then Clusters > Realign: the question names parent 2 and its 2 children; spikes of
     both children move; no spike of parents 3, 5 or 7 moves; the child view still shows 20002.
  2. Parents 2 and 5 selected, a child shown: their four children are realigned, parents 3 and 7
     are left alone.
  3. No parent selected in the palette, child 10003 shown: the children of its parent, 3, and
     nothing else.
  4. CONTROL: the parent view (no child shown) takes every parent, as before, and its question
     does not speak of children.
  5. The noise cluster (60 spikes of parent 7 moved to cluster 0), with Preferences > Realignment >
     "Also align the noise and artifact clusters" on: left alone when it is not among the selected
     parents; aligned, spike by spike, when it is.  With the preference off and the noise cluster
     the only parent selected, nothing starts and a box says why.

On a Klusters from before the change 1, 2, 3 and 5 fail: every parent's spikes move.
"""
import os
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import session as S            # noqa: E402
import run as R                # noqa: E402
import test_child_ids as T     # noqa: E402

fails = 0
PARENTS = (0, 2, 3, 5, 7)                # 0 only in the session of part 5
KIDS = {2: (10002, 20002), 3: (10003,), 5: (20000, 20001), 7: (10007,)}
# a child's number in the .clc the test writes (the noise cluster's one child carries its id)
OLD_ID = {0: 0, 10002: 2, 20002: 9, 10003: 3, 20000: 4, 20001: 8, 10007: 7}


def check(ok, what, extra=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what + (("\n        " + str(extra)[-900:]) if (not ok and extra) else ""))
    fails += not ok


def build_with_noise(d):
    """The session of test_child_ids.py with the last 60 spikes of parent 7 in the noise cluster."""
    base, clu, clc = T.build(d)
    rows = np.flatnonzero(clu == 7)[-60:]
    clu[rows] = 0
    clc[rows] = 0
    for kind, ids in (("clu", clu), ("clc", clc)):
        with open(f"{base}.{kind}.standard.1", "wb") as fh:
            np.array([np.unique(ids).size], np.int32).tofile(fh)
            ids.astype(np.int32).tofile(fh)
    return base, clu, clc


def run(klusters, steps, build=T.build, **prefs):
    """Runs the steps, then Clusters > Realign, a look at the layers and a save.  Returns the
    parents and the children with a spike at another time than before, the question, how many
    clusters the batch took, and (child layer shown, clusters shown) after it; None when the
    run failed."""
    with tempfile.TemporaryDirectory() as d:
        base, clu0, clc0 = build(d)
        res0 = S.read_res(f"{base}.res.standard.1")
        rep = R.run(klusters, f"{base}.clu.standard.1",
                    steps + [{"alignAll": True}, {"hierarchy": {}}, {"save": True}], d, **prefs)
        results = rep.get("results", [])
        batch = next((r for r in results if "started" in r), {})
        hier = next((r for r in results if "childParents" in r), None)
        if rep.get("rc") != 0 or rep.get("code") != 0 or hier is None:
            check(False, "the session ran every step", f"rc {rep.get('rc')} code {rep.get('code')}\n{rep.get('stderr', '')}")
            return None
        res1 = S.read_res(f"{base}.res.standard.1")
        clu1 = S.read_clu(f"{base}.clu.standard.1")
        clc1 = S.read_clu(f"{base}.clc.standard.1")

        def moved(before, after):
            """The cluster's times, in order, are not what they were (whatever the order of the rows)."""
            return not np.array_equal(np.sort(res0[before]), np.sort(res1[after]))

        sizes = all((clu0 == p).sum() == (clu1 == p).sum() for p in PARENTS) \
            and all((clc0 == OLD_ID[k]).sum() == (clc1 == k).sum() for k in OLD_ID)
        if not sizes:
            check(False, "the save kept every parent's and every child's size")
            return None
        parents = {p for p in PARENTS if moved(clu0 == p, clu1 == p)}
        kids = {k for k in OLD_ID if moved(clc0 == OLD_ID[k], clc1 == k)}
        return dict(parents=parents, kids=kids, question=batch.get("question", ""),
                    clusters=batch.get("clusters"), started=batch.get("started"),
                    scope=hier.get("childScope"), shown=hier.get("shown"))


def main():
    global fails
    klusters = R.skip_without_binary()

    print("1. the child view of parent 2")
    r = run(klusters, [{"childPalette": {"show": True}}, {"clickParent": 2}, {"childPalette": {"click": 20002}}])
    if r:
        check(r["started"] and r["clusters"] == 2, f"the batch takes 2 clusters ({r['clusters']})")
        check("2 child cluster(s)" in r["question"] and "selected parent(s) (2)" in r["question"],
              "the question names parent 2 and its 2 children", r["question"])
        check(r["kids"] == set(KIDS[2]), f"spikes of both children of parent 2 moved, of no other child ({sorted(r['kids'])})")
        check(r["parents"] == {2}, f"no spike of parents 3, 5 or 7 moved (moved: {sorted(r['parents'])})")
        check(r["scope"] is True and r["shown"] == [20002], "the child view still shows 20002", f"{r['scope']} {r['shown']}")

    print("2. parents 2 and 5 selected")
    r = run(klusters, [{"select": [2, 5]}, {"hierarchy": {"showChildren": [20002]}}])
    if r:
        check(r["clusters"] == 4 and "4 child cluster(s)" in r["question"] and "selected parent(s) (2, 5)" in r["question"],
              "the question names parents 2 and 5 and their 4 children", f"{r['clusters']} {r['question']}")
        check(r["kids"] == set(KIDS[2] + KIDS[5]) and r["parents"] == {2, 5},
              f"the children of 2 and 5 moved, parents 3 and 7 did not (moved: {sorted(r['kids'])})")

    print("3. no parent selected, child 10003 shown")
    r = run(klusters, [{"select": []}, {"hierarchy": {"showChildren": [10003]}}])
    if r:
        check(r["clusters"] == 1 and "1 child cluster(s)" in r["question"] and "children shown (3)" in r["question"],
              "the question names the parent of the child shown, 3, and its 1 child", f"{r['clusters']} {r['question']}")
        check(r["kids"] == set(KIDS[3]) and r["parents"] == {3}, f"only parent 3's child moved (moved: {sorted(r['kids'])})")

    print("4. CONTROL: the parent view")
    r = run(klusters, [{"select": [2]}])
    if r:
        check(r["clusters"] == 4 and "Realign 4 cluster(s)" in r["question"] and "child" not in r["question"],
              "the question is the parent view's: 4 clusters, no word of children", f"{r['clusters']} {r['question']}")
        check(r["parents"] == {2, 3, 5, 7}, f"every parent's spikes moved (moved: {sorted(r['parents'])})")
        check(r["scope"] is False, "the parent layer is still the one shown")

    print("5. the noise cluster")
    on = dict(build=build_with_noise, realignNoiseArtifact=True, realignNoiseTopChannels=2)
    r = run(klusters, [{"select": [2]}, {"hierarchy": {"showChildren": [20002]}}], **on)
    if r:
        check(r["clusters"] == 2 and "noise and artifact" not in r["question"] and r["parents"] == {2},
              "the preference on, parent 2 selected: its 2 children, and no spike of the noise cluster moves",
              f"{r['clusters']} moved {sorted(r['parents'])}\n{r['question']}")
    r = run(klusters, [{"select": [0, 2]}, {"hierarchy": {"showChildren": [20002]}}], **on)
    if r:
        check(r["clusters"] == 3 and "noise and artifact clusters (1 of them)" in r["question"] and r["parents"] == {0, 2},
              "the preference on, the noise cluster and parent 2 selected: both are realigned, the noise cluster spike by spike",
              f"{r['clusters']} moved {sorted(r['parents'])}\n{r['question']}")
    r = run(klusters, [{"select": [0]}, {"hierarchy": {"showChildren": [0]}}], build=build_with_noise,
            realignNoiseArtifact=False)
    if r:
        check(r["started"] is False and not r["parents"] and "Parent(s) 0: no children that Realign takes" in r["question"]
              and "Also align the noise and artifact clusters" in r["question"],
              "the preference off, the noise cluster alone selected: nothing starts, and a box names the preference",
              f"started {r['started']} moved {sorted(r['parents'])}\n{r['question']}")

    print("FAILED" if fails else "PASSED")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
