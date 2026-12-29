#!/usr/bin/env python3
"""With the preference, collision rows are fitted when a stage opens and on demand, and by nothing else.

Preferences > Cluster view > "Fit collision rows only when a stage opens and on demand (Clusters >
Fit Collision Rows Now)".  For a long curation: an edit of the clustering does not fit the rows
again, a realign or nudge is followed (the moved rows are corrected again with their partner as it
was fitted), and Save writes the offsets as carried along with their rows, without a fit.  The
session of test_mark_collisions, marked and saved once, then opened again:

  - a nudge of cluster 2, then cluster 2 moved to the end of the palette (another clustering), then
    Save: no rebuild at any of them; the rows count as deferred and are still served corrected;
  - the saved .eap holds each partner of a moved row one sample earlier than before -- the offset
    carried, not fitted -- and the partners' own spikes (.spkr) are left as they were;
  - Clusters > Fit Collision Rows Now is one rebuild; nothing is deferred after it, and the next
    Save writes the .spkr;
  - NEGATIVE CONTROL: without the preference the same nudge, edit and Save each end in a rebuild,
    and that Save writes the .spkr.
"""
import glob
import os
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import run as R                           # noqa: E402
import test_mark_collisions as M          # noqa: E402

check = M.check


def session(klusters, d, name):
    """The session with cluster 2's collisions marked and saved; its .eap and the rows asked for."""
    base, _clu, plan, _before, _raw = M.build(d, name)
    ask = [int(i) for i in plan[2][0]]
    ok, st = M.run(klusters, base, [{"markCollisions": {"clusters": [2], "apply": True}}, {"save": True},
                                    {"collisionRows": {}}], d)
    marked = sorted(h["row"] for h in st[0].get("hits", [])) if ok else []
    return ok, base, ask, marked


def spkr_of(base):
    files = sorted(glob.glob(f"{base}.spkr*"))
    return files[0] if files else ""


def curate(klusters, base, ask, d, on_demand):
    steps = [{"collisionRows": {"prefs": {"onDemand": on_demand}, "rows": ask}},
             {"nudge": [2, 1]},
             {"collisionRows": {"rows": ask}},
             {"select": [2]},
             {"moveToEnd": True},
             {"collisionRows": {"rows": ask}},
             {"save": True},
             {"collisionRows": {"rows": ask}}]
    return M.run(klusters, base, steps, d)


def served(st, key="served"):
    return {x["row"]: np.asarray(x[key], float) for x in st.get("records", []) if key in x}


def main():
    klusters = R.skip_without_binary()
    with tempfile.TemporaryDirectory() as d:
        ok, base, ask, marked = session(klusters, d, "ondemand")
        check(ok and len(marked) >= 20 and os.path.exists(f"{base}.eap.1"), "the session is marked and saved: it has an .eap")
        if not ok:
            return 1
        _, eap0 = M.read_eap(f"{base}.eap.1")
        spkr = spkr_of(base)
        check(bool(spkr), "the first Save wrote the partners' spikes (.spkr)")
        stamp0 = os.stat(spkr).st_mtime_ns if spkr else 0

        ok, st = curate(klusters, base, ask, d, True)
        check(ok, "opened again with the preference; every step ran")
        if not ok:
            return 1
        b0 = st[0]["builds"]
        check(st[0].get("onDemand") is True and st[0].get("deferred") is False and st[0].get("corrected", 0) >= len(marked) - 2,
              "fitted when the stage opened: the rows are corrected, nothing is deferred",
              str({k: st[0].get(k) for k in ("onDemand", "deferred", "corrected", "builds")}))
        check(st[2]["builds"] == b0 and st[2].get("followed", 0) > 0 and st[2].get("deferred") is True,
              "the nudge ends in no rebuild: the moved rows are followed, and count as deferred",
              str({k: st[2].get(k) for k in ("builds", "followed", "deferred")}))
        check(st[5]["builds"] == b0 and st[5].get("deferred") is True and st[5].get("outdated") is False,
              "the edit of the clustering ends in no rebuild either, and the rows are not outdated",
              str({k: st[5].get(k) for k in ("builds", "deferred", "outdated")}))
        rows = [r for r in ask if r in marked]
        got, raw = served(st[5]), served(st[5], "raw")
        corrected = np.mean([not np.array_equal(got[r], raw[r]) for r in rows]) if rows else 0.0
        check(len(rows) >= 20 and corrected > 0.9, "after both, the rows are still served with their partner subtracted", f"{corrected:.2f}")
        check(st[7]["builds"] == b0 and st[7].get("deferred") is True, "Save fits nothing: no rebuild, still deferred",
              str({k: st[7].get(k) for k in ("builds", "deferred")}))
        _, eap1 = M.read_eap(f"{base}.eap.1")
        both = (eap0[marked] != M.ABSENT) & (eap1[marked] != M.ABSENT)
        step = (eap1[marked].astype(int) - eap0[marked].astype(int))[both]
        changed = step[step != 0]
        held = st[1].get("heldBack", 0)
        check(eap0.shape == eap1.shape and changed.size >= len(marked) - held - 2 and bool(np.all(changed == -1)),
              "the saved .eap holds each moved row's partner one sample earlier: carried, not fitted",
              f"{changed.size} cells changed, by {sorted(set(changed.tolist()))}; {len(marked)} marked, {held} held back")
        check(os.stat(spkr).st_mtime_ns == stamp0, "that Save left the partners' spikes (.spkr) as they were")

        ok, st = M.run(klusters, base, [{"collisionRows": {"prefs": {"onDemand": True}}},
                                        {"nudge": [3, 1]},
                                        {"collisionRows": {}},
                                        {"collisionRows": {"fitNow": True}},
                                        {"save": True},
                                        {"collisionRows": {}}], d)
        check(ok and st[2]["builds"] == st[0]["builds"] and st[2].get("deferred") is True,
              "opened again and nudged: deferred, no rebuild")
        if ok:
            check(st[3]["builds"] == st[2]["builds"] + 1 and st[3].get("deferred") is False and st[3].get("followedSinceBuild") is False,
                  "Clusters > Fit Collision Rows Now is one rebuild; nothing is deferred after it",
                  str({k: st[3].get(k) for k in ("builds", "deferred", "followedSinceBuild")}))
            check(st[5]["builds"] == st[3]["builds"] and os.stat(spkr).st_mtime_ns > stamp0,
                  "the Save after it fits nothing more and writes the partners' spikes (.spkr)",
                  str((st[3]["builds"], st[5]["builds"])))

    with tempfile.TemporaryDirectory() as d:
        ok, base, ask, marked = session(klusters, d, "atonce")
        spkr = spkr_of(base) if ok else ""
        stamp0 = os.stat(spkr).st_mtime_ns if spkr else 0
        if ok:
            ok, st = curate(klusters, base, ask, d, False)
        good = (ok and st[2]["builds"] > st[0]["builds"] and st[5]["builds"] > st[2]["builds"] and st[7]["builds"] > st[5]["builds"]
                and st[7].get("deferred") is False and bool(spkr) and os.stat(spkr).st_mtime_ns > stamp0)
        check(good, "NEGATIVE CONTROL: without the preference the nudge, the edit and the Save each end in a rebuild, and the Save writes the .spkr",
              str([s.get("builds") for s in (st[0], st[2], st[5], st[7])]) if ok else "")

    print("FAILED" if M.fails else "PASSED", f"({M.fails} failure(s))" if M.fails else "")
    return 1 if M.fails else 0


if __name__ == "__main__":
    sys.exit(main())
