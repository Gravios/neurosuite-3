#!/usr/bin/env python3
"""A sort in the child view exchanges the children's ids, and the curation log keeps the exchange.

It used to rearrange the display alone: the child palette and the matrices, until the child view
was left.

Session: 800 spikes in parents 2, 3, 5, 7 (200 each); the children, by spike count:

    parent 2:  10002: 20   20000: 90   20001: 30   20002: 60
    parent 3:  10003: 200
    parent 5:  20003: 50   20004: 150
    parent 7:  10007: 40   20005: 160

Which spikes a child id holds is read from the saved .clc.

  1. ONE PARENT.  Parent 2, its child 20002 shown, the matrices at the child level (V), Sort by
     Spike Count: the four children take the same four ids in the order of their size (the 90
     spikes are 10002 now), no spike changes child or parent, no other parent's child is touched,
     and the .clp says the same.  The palette lists the ids ascending, the spikes that were shown
     are still shown, each child keeps its color, and the open error matrix is up to date.
  2. THE LOG has one SORT_ALL entry: layer child, parent 2, the sort, the new id of every sorted
     child by its old one.
  3. AFTER V the palette lists the same ids, and a reopened session has them.
  4. UNDO puts the ids, the colors and the shown child back as one step, and marks the log's
     entry; REDO sorts again.
  5. ALREADY IN ORDER: a second sort renames nothing, takes no undo step and writes no entry.
  6. TWO PARENTS (2 and 7): a self child's id stays with its parent, for its first child in the
     order; the rest take the other ids across both parents.  Undo puts it back.
  7. THE OTHER SORTS: Reorder by Similarity (from the error matrix) and by nearest-neighbour
     waveform exchange ids too, and the map in the log is the one the .clc shows.
  8. CONTROL: with the matrices at the parent level the same command sorts the parents, and its
     entry in the log says nothing of children.

On a Klusters from before the change no id moves and the log has no entry.
"""
import json
import os
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import session as S            # noqa: E402
import run as R                # noqa: E402

fails = 0
M = "raw"                # any method but "standard" keeps a curation log; the waveforms are the plain windows
CHILDREN = {2: {10002: 20, 20000: 90, 20001: 30, 20002: 60}, 3: {10003: 200},
            5: {20003: 50, 20004: 150}, 7: {10007: 40, 20005: 160}}
SORT = {"menuCommand": "sort.bySpikeCount"}
V = {"keyCommand": "matrices.childScope"}
LOOK, P = {"hierarchy": {}}, {"childPalette": {}}
ONE = {20000: 10002, 20002: 20000, 20001: 20001, 10002: 20002}          # part 1's exchange
TWO = {20000: 10002, 20005: 10007, 20002: 20000, 10007: 20001, 20001: 20002, 10002: 20005}


def check(ok, what, extra=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what + (("\n        " + str(extra)[-900:]) if (not ok and extra != "") else ""))
    fails += not ok


def build(d):
    base, _ = S.make_session(d, "cs", n_per_unit=400, method=M)
    n = S.read_clu(f"{base}.clu.{M}.1").size
    clu = np.repeat([2, 3, 5, 7], n // 4)
    rng = np.random.default_rng(3)
    clc = np.zeros(n, np.int64)
    clp = np.zeros(20005, np.int32)
    for p, kids in CHILDREN.items():
        clc[clu == p] = rng.permutation(np.repeat(list(kids), list(kids.values())))
        for c in kids:
            clp[c - 1] = p
    for kind, ids in (("clu", clu), ("clc", clc), ("clp", clp)):
        with open(f"{base}.{kind}.{M}.1", "wb") as fh:
            np.array([ids.size if kind == "clp" else np.unique(ids).size], np.int32).tofile(fh)
            ids.astype(np.int32).tofile(fh)
    return base, clu, clc


def log(d):
    """The log's records, the last of each action: a save writes them and the close writes them again."""
    out = {}
    for f in sorted(os.listdir(d)):
        if f.startswith("cs.cur.") and not f.endswith(".mat"):
            with open(os.path.join(d, f), encoding="utf-8", errors="replace") as fh:
                for line in fh:
                    if line.startswith("{"):
                        o = json.loads(line)
                        out[(o.get("action_idx"), o.get("event"))] = o
    return list(out.values())


def run(klusters, steps, reopen=None):
    """Steps on a fresh session, then a save.  A dict of what they left, or None."""
    with tempfile.TemporaryDirectory() as d:
        base, clu, clc = build(d)
        rep = R.run(klusters, f"{base}.clu.{M}.1", steps + [{"save": True}], d, timeout=300)
        res = rep.get("results", [])
        if rep.get("rc") != 0 or rep.get("code") != 0:
            check(False, "the session ran every step", f"rc {rep.get('rc')} code {rep.get('code')}\n{rep.get('stderr', '')}")
            return None
        out = dict(clu0=clu, clc0=clc, clu=S.read_clu(f"{base}.clu.{M}.1"), clc=S.read_clu(f"{base}.clc.{M}.1"),
                   clp=S.read_clu(f"{base}.clp.{M}.1"), log=log(d),
                   hier=[r for r in res if "childParents" in r], pal=[r for r in res if "listed" in r],
                   matrix=[r for r in res if "found" in r], undo=[r["undoSteps"] for r in res if "undoSteps" in r])
        if reopen:
            rep = R.run(klusters, f"{base}.clu.{M}.1", reopen, d, timeout=300)
            out["reopened"] = [r for r in rep.get("results", []) if "listed" in r]
        return out


def exchanged(r, rename):
    """The saved .clc is the one the test wrote with exactly these ids exchanged, the .clu is as it was."""
    want = r["clc0"].copy()
    for a, b in rename.items():
        want[r["clc0"] == a] = b
    return np.array_equal(r["clc"], want) and np.array_equal(r["clu"], r["clu0"])


def sorts(r):
    return [e for e in r["log"] if e.get("event") == "ACTION_DETAIL" and e.get("action") == "SORT_ALL"]


def view(parents, child):
    s = [{"childPalette": {"show": True}}]
    s += [{"clickParent": parents[0]}, {"childPalette": {"click": child}}] if len(parents) == 1 else [{"select": parents}]
    return s


def main():
    klusters = R.skip_without_binary()
    ident = {c: c for kids in CHILDREN.values() for c in kids}
    kids2 = sorted(CHILDREN[2])

    print("1. one parent")
    matrix = {"matrixView": {"which": "error", "open": True, "update": True}}
    r = run(klusters, view([2], 20002) + [V, matrix, P, SORT, {"matrixView": {"which": "error"}}, P, LOOK, V, P],
            reopen=view([2], 20002))
    if r:
        before, after, left = r["pal"][-3:]
        check(exchanged(r, ONE), "the four children took each other's ids in the order of their size; every other spike is as it was",
              {int(c): int((r["clc"] == c).sum()) for c in np.unique(r["clc"])})
        check(all(r["clp"][c - 1] == p for p, kids in CHILDREN.items() for c in kids), "the .clp has every child under its parent")
        check(before["listed"] == kids2 and after["listed"] == kids2, "the palette lists the ids ascending", after["listed"])
        check(before["childSelection"] == [20002] and after["childSelection"] == [20000] and r["hier"][-1]["shown"] == [20000]
              and after["childScope"] is True, "the 60 spikes that were shown still are, as 20000 now",
              (before["childSelection"], after["childSelection"], r["hier"][-1]["shown"]))
        cb, ca = before.get("colors", {}), after.get("colors", {})
        check(cb and all(ca.get(str(b)) == cb.get(str(a)) for a, b in ONE.items()) and len({cb[str(a)] for a in ONE}) > 1,
              "each child keeps its color", (cb, ca))
        m = r["matrix"]
        check(sorted(m[0]["clusters"])[-4:] == kids2 and m[1]["computed"] and m[1]["outOfDate"] is False,
              "the error matrix of the four children is up to date after the sort", [(x["clusters"], x["outOfDate"]) for x in m])

        print("2. the log")
        e = sorts(r)
        check(len(e) == 1, "one SORT_ALL entry", e)
        if len(e) == 1:
            check(e[0].get("layer") == "child" and e[0].get("parents") == [2] and e[0].get("sort") == "spike count"
                  and e[0].get("n_clusters") == 4 and e[0].get("n_renamed") == 3 and e[0].get("status") == "good",
                  "it says: children, of parent 2, by spike count, 4 sorted, 3 renamed, good", e[0])
            check({int(k): v for k, v in e[0].get("old_to_new", {}).items()} == ONE,
                  "it holds the new id of every sorted child by its old id", e[0].get("old_to_new"))

        print("3. after V, and reopened")
        check(left["listed"] == kids2 and left.get("colors") == ca, "the child view left (V): the same ids and colors", left)
        check(bool(r.get("reopened")) and r["reopened"][-1]["listed"] == kids2, "the session opened again lists them")

    print("4. undo and redo")
    r = run(klusters, view([2], 20002) + [V, P, SORT, {"undo": True}, P, LOOK])
    if r:
        first, undone = r["pal"][-2:]
        check(exchanged(r, ident), "Undo puts every id back")
        check(undone["childSelection"] == [20002] and r["hier"][-1]["shown"] == [20002], "... the child shown is 20002 again",
              (undone["childSelection"], r["hier"][-1]["shown"]))
        check(undone.get("colors") == first.get("colors"), "... with the colors from before", (first.get("colors"), undone.get("colors")))
        e = sorts(r)
        check(len(e) == 1 and e[0].get("status") == "bad", "the log marks the sort as undone", e)
        u = [x for x in r["log"] if x.get("action") == "UNDO" and "reverts_action_idx" in x]
        check(len(u) == 1 and len(e) == 1 and u[0]["reverts_action_idx"] == e[0]["action_idx"], "... and the undo names it", u)
    r = run(klusters, view([2], 20002) + [V, SORT, {"undo": True}, {"redo": True}, P])
    if r:
        check(exchanged(r, ONE) and r["pal"][-1]["childSelection"] == [20000] and [e.get("status") for e in sorts(r)] == ["good"],
              "Redo sorts again, and the log's entry is good again", [e.get("status") for e in sorts(r)])

    print("5. already in order")
    r = run(klusters, view([2], 20002) + [V, {"undoState": True}, SORT, {"undoState": True}, SORT, {"undoState": True}])
    if r:
        check(exchanged(r, ONE) and len(sorts(r)) == 1, "a second sort renames nothing and writes no entry", len(sorts(r)))
        check(np.diff(r["undo"][-3:]).tolist() == [1, 0], "the first sort is one undo step, the second none", r["undo"])

    print("6. two parents")
    r = run(klusters, view([2, 7], None) + [V, SORT])
    if r:
        check(exchanged(r, TWO), "10002 and 10007 stay with parents 2 and 7, for the largest child of each; the others go by size over both",
              {int(c): int((r["clc"] == c).sum()) for c in np.unique(r["clc"])})
        e = sorts(r)
        check(len(e) == 1 and e[0].get("parents") == [2, 7] and {int(k): v for k, v in e[0].get("old_to_new", {}).items()} == TWO,
              "the log names both parents and holds the exchange", e)
    r = run(klusters, view([2, 7], None) + [V, SORT, {"undo": True}])
    if r:
        check(exchanged(r, ident), "Undo puts it back")

    print("7. the other sorts")
    for command, name in (("sort.bySimilarity", "similarity"), ("sort.byWaveformNN", "waveform nearest-neighbour")):
        r = run(klusters, view([2], 20002) + [V, matrix, {"menuCommand": command}])
        if r:
            e = sorts(r)
            got = {int(k): v for k, v in e[0]["old_to_new"].items()} if e else {}
            check(len(e) == 1 and e[0].get("sort") == name and sorted(got) == kids2 and sorted(got.values()) == kids2
                  and got != {c: c for c in kids2} and exchanged(r, got),
                  f"{command}: the log's exchange is the one the .clc shows", e)

    print("8. CONTROL: the parent level")
    r = run(klusters, view([2], 20002) + [{"menuCommand": "sort.byTime"}])
    if r:
        e = sorts(r)
        check(len(e) == 1 and "layer" not in e[0] and "parents" not in e[0] and set(e[0]["old_to_new"]) == {"2", "3", "5", "7"},
              "the parents are sorted, and the log's entry names them and no child", e)
        got = sorted(sorted(np.unique(r["clc"][r["clu"] == p], return_counts=True)[1].tolist()) for p in np.unique(r["clu"]))
        check(got == sorted(sorted(k.values()) for k in CHILDREN.values()), "every parent has its children, whole", got)

    print("FAILED" if fails else "PASSED")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
