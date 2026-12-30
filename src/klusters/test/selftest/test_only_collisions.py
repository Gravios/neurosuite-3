#!/usr/bin/env python3
"""View > Show Only Collisions: the waveform and cluster views show a cluster's collision rows alone.

A collision row is a spike that holds a second one: two classes in the stage's .eap.  With the
command checked, of every cluster only those rows are sampled for the waveform view and walked by
the cluster view, and a region drawn takes only them.  The session of test_mark_collisions, with
cluster 2's collisions marked and saved:

  - off: both views hold every spike of clusters 2 and 3;
  - on: cluster 2 is down to its marked rows in both views, cluster 3 (no collision row) to none,
    and the cluster view draws fewer pixels; the cluster's own count is unchanged;
  - marking cluster 3's collisions while on adds its rows to what is shown;
  - a region over everything, drawn on cluster 2, makes a cluster of the collision rows only;
  - off again: every spike is back;
  - NEGATIVE CONTROL: the same region with the command off takes the whole cluster;
  - a session with no .eap: the command stays unchecked and says why; the views are unchanged.
"""
import os
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import run as R                           # noqa: E402
import test_mark_collisions as M          # noqa: E402

check = M.check


def per(st, cluster):
    return st["clusters"][str(cluster)]


def main():
    klusters = R.skip_without_binary()
    with tempfile.TemporaryDirectory() as d:
        base, _clu, _plan, _before, _raw = M.build(d, "only")
        ok, st = M.run(klusters, base, [{"markCollisions": {"clusters": [2], "apply": True}}, {"save": True}], d)
        marked = sorted(h["row"] for h in st[0].get("hits", [])) if ok else []
        check(ok and len(marked) >= 20 and os.path.exists(f"{base}.eap.1"), "the session is marked and saved: it has an .eap")
        if not ok:
            return 1

        ask = {"clusters": [2, 3]}
        ok, st = M.run(klusters, base, [{"select": [2, 3]},
                                        {"onlyCollisions": dict(ask)},
                                        {"onlyCollisions": dict(ask, on=True)},
                                        {"markCollisions": {"clusters": [3], "apply": True}},
                                        {"onlyCollisions": dict(ask)},
                                        {"onlyCollisions": dict(ask, cut=[2])},
                                        {"onlyCollisions": dict(ask, on=False)}], d)
        check(ok, "opened again; every step ran")
        if not ok:
            return 1
        off, on, more, cut, back = st[1], st[2], st[4], st[5], st[6]
        n2, n3 = per(off, 2)["total"], per(off, 3)["total"]
        check(off["on"] is False and off["enabled"] is True
              and per(off, 2)["drawn"] == n2 and per(off, 3)["drawn"] == n3
              and per(off, 2)["waveforms"] == n2 and per(off, 3)["waveforms"] == n3,
              "off: both views hold every spike of both clusters", str(off["clusters"]))
        check(on["on"] is True and on["checked"] is True and on["rows"] == len(marked),
              "on: the collision rows are the marked rows", f"{on['rows']} against {len(marked)} marked")
        c2 = per(on, 2)
        check(0 < c2["drawn"] < n2 and c2["drawn"] == c2["waveforms"] and c2["total"] == n2,
              "on: cluster 2 is down to its collision rows in both views; its own count is unchanged", str(c2))
        check(per(on, 3)["drawn"] == 0 and per(on, 3)["waveforms"] == 0 and per(on, 3)["total"] == n3,
              "on: cluster 3, with no collision row, shows nothing", str(per(on, 3)))
        check(per(on, 2)["drawn"] + per(on, 3)["drawn"] <= on["rows"], "no more is shown than there are collision rows")
        px0, px1 = off.get("clusterViewPixels", []), on.get("clusterViewPixels", [])
        check(len(px0) > 0 and len(px0) == len(px1) and all(b < a for a, b in zip(px0, px1)),
              "on: every cluster view draws fewer pixels", f"{px0} -> {px1}")
        added = len(st[3].get("hits", []))
        check(added > 0 and more["rows"] == on["rows"] + added and per(more, 3)["drawn"] > 0
              and per(more, 3)["drawn"] == per(more, 3)["waveforms"],
              "marking cluster 3's collisions while on adds its rows to what is shown",
              f"{added} marked, rows {on['rows']} -> {more['rows']}, cluster 3 shows {per(more, 3)['drawn']}")
        shown2 = per(more, 2)["drawn"]
        check(cut.get("newCluster", 0) > 0 and cut["newClusterSize"] == shown2 and 0 < shown2 < n2,
              "a region over everything on cluster 2 makes a cluster of its collision rows only",
              f"new cluster of {cut.get('newClusterSize')} of {n2}; {shown2} were shown")
        check(back["on"] is False and back["checked"] is False
              and per(back, 2)["drawn"] == per(back, 2)["total"] == n2 - shown2
              and per(back, 2)["waveforms"] == n2 - shown2 and per(back, 3)["drawn"] == n3,
              "off again: every spike left in the clusters is shown", str(back["clusters"]))

        ok, st = M.run(klusters, base, [{"select": [2, 3]}, {"onlyCollisions": dict(ask, cut=[2])}], d)
        good = ok and st[1]["on"] is False and st[1]["newClusterSize"] == per(st[1], 2)["total"] > shown2
        check(good, "NEGATIVE CONTROL: with the command off the same region takes the whole cluster",
              f"{st[1].get('newClusterSize')} of {per(st[1], 2)['total']}" if ok else "")

    with tempfile.TemporaryDirectory() as d:
        base, _clu, _plan, _before, _raw = M.build(d, "none")
        ok, st = M.run(klusters, base, [{"select": [2, 3]}, {"onlyCollisions": {"clusters": [2, 3]}},
                                        {"onlyCollisions": {"clusters": [2, 3], "on": True}}], d)
        check(ok and not os.path.exists(f"{base}.eap.1"), "a session with no .eap opens")
        if ok:
            a, b = st[1], st[2]
            check(b["on"] is False and b["checked"] is False and "no collision row" in b.get("status", ""),
                  "no collision row: the command stays unchecked and says why", b.get("status", ""))
            check(b["clusters"] == a["clusters"] and b.get("clusterViewPixels") == a.get("clusterViewPixels"),
                  "and the views are as they were")

    print("FAILED" if M.fails else "PASSED", f"({M.fails} failure(s))" if M.fails else "")
    return 1 if M.fails else 0


if __name__ == "__main__":
    sys.exit(main())
