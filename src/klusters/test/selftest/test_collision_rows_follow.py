#!/usr/bin/env python3
"""With the preference, a collision row that moved keeps its fitted partner and is not fitted again.

Preferences > Cluster view > "After a realign or nudge keep each partner's fit; fit again at Save".
A nudge (or a realign) moves the rows of a cluster and cuts them again from the recording.  Without
the preference every collision row of the group is then fitted again.  With it, each row that moved
is corrected again from its new record and the partner as the last rebuild fitted it -- its size,
its template, its place in time, now that much earlier in the row's window -- and nothing is fitted
until Save.  The session of test_mark_collisions, cluster 2 nudged by one sample:

  - with the preference: no rebuild; the corrected rows are followed; each is served corrected, and
    close to what a full fit of the moved rows serves (what differs is under a tenth of the partner
    that was subtracted, in the median); the record is the moved one, not the one from before;
  - a fit on demand then changes little, and Save fits again: afterwards nothing counts as followed;
  - NEGATIVE CONTROL: without the preference the same nudge ends in a rebuild and follows no row;
  - Clusters > Realign, the batch over every cluster, ends in no rebuild either (it fitted again at
    its end whatever the preference said); NEGATIVE CONTROL: without the preference it does.
"""
import os
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import run as R                           # noqa: E402
import test_mark_collisions as M          # noqa: E402

check = M.check


def served(st, key="served"):
    return {x["row"]: np.asarray(x[key], float) for x in st.get("records", []) if key in x}


def main():
    klusters = R.skip_without_binary()
    with tempfile.TemporaryDirectory() as d:
        base, _clu, plan, _before, _raw = M.build(d, "follow")
        ask = [int(i) for i in plan[2][0]]
        steps = [{"collisionRows": {"prefs": {"follow": True}}},
                 {"markCollisions": {"clusters": [2], "apply": True}},
                 {"collisionRows": {"rows": ask}},
                 {"nudge": [2, 1]},
                 {"collisionRows": {"rows": ask}},
                 {"collisionRows": {"refresh": True, "rows": ask}},
                 {"nudge": [2, -1]},
                 {"save": True},
                 {"collisionRows": {"rows": ask}}]
        ok, st = M.run(klusters, base, steps, d)
        check(ok, "the session opened and every step ran")
        if not ok:
            return 1
        marked = sorted(h["row"] for h in st[1].get("hits", []))
        rows = [r for r in ask if r in marked]
        before, after, refit = served(st[2]), served(st[4]), served(st[5])
        raw_after = served(st[4], "raw")
        check(len(rows) >= 20 and st[4]["builds"] == st[2]["builds"], "the nudge ends in no rebuild",
              f"{st[2]['builds']} -> {st[4]['builds']}, {len(rows)} rows")
        held = st[3].get("heldBack", 0)                      # rows the nudge left where they were
        n_corr = st[2].get("corrected", 0)
        check(0 < n_corr - held <= st[4].get("followed", 0) <= n_corr and st[4].get("followedSinceBuild") is True,
              "every corrected row the nudge moved is followed, and no other",
              f"{st[4].get('followed')} followed, {n_corr} corrected, {held} held back by the nudge")
        moved = np.mean([not np.array_equal(before[r], after[r]) for r in rows])
        check(moved > 0.9, "the rows are served from their moved records, not as before the nudge", f"{moved:.2f}")
        rel = [((after[r] - refit[r]) ** 2).sum() / max(((raw_after[r] - refit[r]) ** 2).sum(), 1.0) for r in rows]
        corrected = np.mean([not np.array_equal(after[r], raw_after[r]) for r in rows])
        print(f"      followed against fitted again: median difference {np.median(rel):.3f} of the partner subtracted (worst {np.max(rel):.2f})")
        check(corrected > 0.9 and np.median(rel) < 0.1, "each is corrected, close to what a full fit of the moved rows serves",
              f"corrected {corrected:.2f}, median {np.median(rel):.3f}")
        check(st[5]["builds"] == st[4]["builds"] + 1 and st[5].get("followedSinceBuild") is False,
              "a fit on demand is a rebuild; nothing counts as followed after it")
        check(st[8]["builds"] >= st[5]["builds"] + 1 and st[8].get("followedSinceBuild") is False and st[8].get("corrected", 0) >= len(marked) - 2,
              "after another nudge, Save fits again: nothing is followed, the rows are corrected",
              str({k: st[8].get(k) for k in ("builds", "followedSinceBuild", "corrected")}))

    with tempfile.TemporaryDirectory() as d:
        base, _clu, plan, _before, _raw = M.build(d, "nofollow")
        ask = [int(i) for i in plan[2][0]]
        ok, st = M.run(klusters, base, [{"collisionRows": {"prefs": {"follow": False}}},
                                        {"markCollisions": {"clusters": [2], "apply": True}}, {"collisionRows": {}},
                                        {"nudge": [2, 1]}, {"collisionRows": {}}], d)
        check(ok and st[4]["builds"] > st[2]["builds"] and st[4].get("followed") == 0,
              "NEGATIVE CONTROL: without the preference the nudge ends in a rebuild and no row is followed",
              str((st[2].get("builds"), st[4].get("builds"), st[4].get("followed"))) if ok else "")

    # Clusters > Realign (every cluster, one batch) fitted again at its end whatever the preference said.
    builds = {}
    for follow in (True, False):
        with tempfile.TemporaryDirectory() as d:
            base, _clu, _plan, _before, _raw = M.build(d, "batch" + str(int(follow)))
            ok, st = M.run(klusters, base, [{"collisionRows": {"prefs": {"follow": follow}}},
                                            {"markCollisions": {"clusters": [2], "apply": True}}, {"collisionRows": {}},
                                            {"alignAll": True}, {"collisionRows": {}}], d)
            builds[follow] = (st[4]["builds"] - st[2]["builds"], st[3].get("clusters"), st[4].get("corrected")) if ok else None
    check(builds[True] is not None and builds[True][0] == 0 and (builds[True][2] or 0) > 0,
          "a batch realign of every cluster ends in no rebuild with the preference; the rows stay corrected", str(builds[True]))
    check(builds[False] is not None and builds[False][0] >= 1,
          "NEGATIVE CONTROL: without the preference the same batch ends in a rebuild", str(builds[False]))

    print("FAILED" if M.fails else "PASSED", f"({M.fails} failure(s))" if M.fails else "")
    return 1 if M.fails else 0


if __name__ == "__main__":
    sys.exit(main())
