#!/usr/bin/env python3
"""T (Move selection to end) on children is one undo step and one entry of the curation log.

It renamed the children and left neither: Undo took back the edit BEFORE it, whose labels it wrote
over the new ids, and the log did not know the new ids.

The session is the one of test_child_sort_exchanges_ids.py: parents 2, 3, 5, 7, the highest child id
20005.  Which spikes a child id holds is read from the saved .clc.

  1. ONE CHILD.  Parent 2, its child 20000 shown, the matrices at the child level (V), T: the 90 spikes
     are 20006 now, no spike changes parent, the palette lists 20006 last and has it selected, it is
     what the view shows, and every child keeps its color.
  2. THE LOG has one RENUMBER_PARTIAL entry: layer child, parent 2, 20000 -> 20006.
  3. UNDO puts the id, the color and the shown child back as one step, and marks the entry; REDO
     moves the child again.
  4. TWO CHILDREN go to the end together, in the order of their ids, as one step and one entry.
  5. ALREADY LAST: T on 20005 renames nothing, takes no undo step and writes no entry.
  6. AFTER A SORT over two parents, whose display order is held: T keeps the child at its place in it,
     and the undo of each step gives the order from before that step.
  7. CONTROL: with the matrices at the parent level T moves the parent, and its entry in the log says
     nothing of children.

On a Klusters from before the change parts 2, 3, 4 and 6 fail.
"""
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import run as R                               # noqa: E402
import test_child_sort_exchanges_ids as C     # noqa: E402

check, view, V, SORT, P, LOOK = C.check, C.view, C.V, C.SORT, C.P, C.LOOK
T = {"keyCommand": "clusters.moveSelectionToEnd"}
U = {"undoState": True}


def moves(r):
    return [e for e in r["log"] if e.get("event") == "ACTION_DETAIL" and e.get("action") == "RENUMBER_PARTIAL"]


def id_map(e):
    return {int(k): v for k, v in e.get("old_to_new", {}).items()}


def main():
    klusters = R.skip_without_binary()
    kids2 = sorted(C.CHILDREN[2])
    one = {20000: 20006}

    print("1. one child")
    r = C.run(klusters, view([2], 20000) + [V, P, U, T, U, P, LOOK], reopen=view([2], 20006))
    if r:
        before, after = r["pal"][-2:]
        check(C.exchanged(r, one), "the 90 spikes of 20000 are 20006 now; every other spike is as it was",
              {int(c): int((r["clc"] == c).sum()) for c in np.unique(r["clc"])})
        check(r["clp"][20006 - 1] == 2, "the .clp has 20006 under parent 2")
        check(before["listed"] == kids2 and after["listed"] == [10002, 20001, 20002, 20006], "the palette lists it last", after["listed"])
        check(after["childSelection"] == [20006] and r["hier"][-1]["shown"] == [20006], "it is selected, and what the view shows",
              (after["childSelection"], r["hier"][-1]["shown"]))
        cb, ca = before["colors"], after["colors"]
        check(all(ca.get(str(one.get(c, c))) == cb[str(c)] for c in kids2) and len(set(cb.values())) > 1, "each child keeps its color", (cb, ca))
        check(bool(r["reopened"]) and r["reopened"][-1]["listed"] == [10002, 20001, 20002, 20006], "the session opened again lists it")

        print("2. the log")
        e = moves(r)
        check(len(e) == 1, "one RENUMBER_PARTIAL entry", e)
        check(len(e) == 1 and e[0].get("layer") == "child" and e[0].get("parents") == [2] and e[0].get("n_renamed") == 1
              and e[0].get("status") == "good" and id_map(e[0]) == one, "it says: children, of parent 2, 20000 -> 20006, good", e)
        check(np.diff(r["undo"][:2]).tolist() == [1], "one undo step", r["undo"])

    print("3. undo and redo")
    r = C.run(klusters, view([2], 20000) + [V, P, T, {"undo": True}, P, LOOK])
    if r:
        first, undone = r["pal"][-2:]
        check(C.exchanged(r, {}), "Undo puts the id back")
        check(undone["childSelection"] == [20000] and r["hier"][-1]["shown"] == [20000], "... the child shown is 20000 again",
              (undone["childSelection"], r["hier"][-1]["shown"]))
        check(undone["colors"] == first["colors"], "... with the colors from before", (first["colors"], undone["colors"]))
        e = moves(r)
        u = [x for x in r["log"] if x.get("action") == "UNDO" and "reverts_action_idx" in x]
        check(len(e) == 1 and e[0].get("status") == "bad" and len(u) == 1 and u[0]["reverts_action_idx"] == e[0]["action_idx"],
              "the log marks the entry as undone, and the undo names it", (e, u))
    r = C.run(klusters, view([2], 20000) + [V, T, {"undo": True}, {"redo": True}, P])
    if r:
        check(C.exchanged(r, one) and r["pal"][-1]["childSelection"] == [20006] and [e.get("status") for e in moves(r)] == ["good"],
              "Redo moves it again, and the entry is good again", (r["pal"][-1]["childSelection"], moves(r)))

    print("4. two children")
    r = C.run(klusters, view([2], 20000) + [V, {"matrixSelect": [20001, 10002]}, U, T, U, P])
    if r:
        two = {10002: 20006, 20001: 20007}
        e = moves(r)
        check(C.exchanged(r, two) and r["pal"][-1]["listed"] == [20000, 20002, 20006, 20007], "both are at the end, in the order of their ids",
              r["pal"][-1]["listed"])
        check(len(e) == 1 and id_map(e[0]) == two and np.diff(r["undo"][:2]).tolist() == [1], "one entry with both, and one undo step", (e, r["undo"]))

    print("5. already last")
    r = C.run(klusters, view([7], 20005) + [V, U, T, U])
    if r:
        check(C.exchanged(r, {}) and not moves(r) and np.diff(r["undo"][:2]).tolist() == [0],
              "nothing is renamed, no undo step, no entry", (np.unique(r["clc"]), moves(r), r["undo"]))

    print("6. after a sort whose order is held")
    every = {"matrixSelect": [10002, 10007, 20000, 20001, 20002, 20005]}      # the child palette lists what is selected
    r = C.run(klusters, view([2, 7], None) + [V, every, P, SORT, P, {"childPalette": {"click": 20000}}, T, P,
                                              {"undo": True}, P, {"undo": True}, P, {"redo": True}, P, {"redo": True}, P])
    if r:
        pal = r["pal"][1:]
        start, sort, moved, back, first, again, last = [x["listed"] for x in (pal[0], pal[1], *pal[3:])]
        check(len(sort) == 6 and sort != sorted(sort), "the sort over two parents holds an order that is not the ids'", sort)
        check(moved == [20006 if c == 20000 else c for c in sort], "T keeps the child at its place in it", (sort, moved))
        check(back == sort, "Undo of T gives the sort's order back", (sort, back))
        check(first == start == sorted(start), "Undo of the sort gives the order of the ids back", (start, first))
        check(again == sort and last == moved, "Redo gives each step's order again", (again, last))
        check(C.exchanged(r, {a: 20006 if b == 20000 else b for a, b in C.TWO.items()}), "... and the ids of both steps",
              {int(c): int((r["clc"] == c).sum()) for c in np.unique(r["clc"])})

    print("7. CONTROL: the parent level")
    r = C.run(klusters, [{"select": [3]}, T])
    if r:
        moved = r["clu0"] == 3
        # (The post-edit renumber may close the gap: the order of the ids is what T leaves.)
        order = [int(r["clu"][r["clu0"] == p][0]) for p in (2, 5, 7, 3)]
        check(order == sorted(set(order)) and np.unique(r["clu"][moved]).size == 1, "parent 3 is after 2, 5 and 7", order)
        check(not [e for e in r["log"] if e.get("action") == "RENUMBER_PARTIAL" and "old_to_new" in e], "its entry names no child")

    print("FAILED" if C.fails else "PASSED")
    return 1 if C.fails else 0


if __name__ == "__main__":
    sys.exit(main())
