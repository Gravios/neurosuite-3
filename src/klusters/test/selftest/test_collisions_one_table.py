#!/usr/bin/env python3
"""The collision displays read one table: the stage's .eap, whether or not its rows were fitted.

The trace view took a collision row's partner from the rows Klusters had FITTED, so with
Preferences > Cluster view > Subtract the partner from collision rows off (or nothing fitted) it
drew no partner and Next Collision went nowhere, while View > Show Only Collisions read the .eap.
Both read the .eap now, and Show Only Collisions reaches the trace view too.

The session of test_mark_collisions, cluster 2's collisions marked and saved, opened again:

  - with the correction OFF the trace view still holds the planted row's partner, of cluster 3, at
    the planted offset, and Next Collision moves the window;
  - NEGATIVE CONTROL: a session without marks, correction off: no partner, no move;
  - Show Only Collisions off: a clean spike of cluster 2 is one of the cluster's spikes in the
    trace view (no grey); on: it is drawn in the detected spikes' grey and the view holds fewer
    cluster spikes, while the window of a collision row still holds one; off again: no grey;
  - the status bar holds a note with the number of rows while it is on, none while it is off, and
    the count behind the waveform view's "shown / total" label is the number of collision rows.
"""
import os
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import run as R                           # noqa: E402
import session as S                       # noqa: E402
import test_mark_collisions as M          # noqa: E402

check = M.check
AFTER = S.NSAMP - S.PEAK


def results(rep, key):
    return [x for x in rep.get("results", []) if key in x.get("step", {})]


def main():
    klusters = R.skip_without_binary()
    off = {"collisionRows": {"prefs": {"enabled": False}, "refresh": True}}
    with tempfile.TemporaryDirectory() as d:
        base, clu, plan, _before, _raw = M.build(d, "onetable")
        res = np.fromfile(f"{base}.res.standard.1", np.int64)
        rows, tau = plan[2]
        natural = M.build.natural[2] | M.build.natural[3]
        pick = clean = None
        for r, k in zip(rows, tau):
            t = int(res[r])
            if k >= 6 and np.sum(np.abs(res - t) < 60) == 1 and int(r) not in natural:
                pick = (int(r), t, int(k))
                break
        for r in np.flatnonzero(clu == 2):
            if int(r) not in set(rows.tolist()) | natural and np.sum(np.abs(res - res[r]) < 60) == 1:
                clean = int(res[r])
                break
        check(pick is not None and clean is not None, "a planted row with a late partner, and a clean spike of cluster 2")
        if not pick or clean is None:
            return 1
        _row, t, k = pick
        ok, st = M.run(klusters, base, [{"markCollisions": {"clusters": [2], "apply": True}}, {"save": True}], d)
        marked = len(st[0].get("hits", [])) if ok else 0
        check(ok and marked >= 20, "the collisions of cluster 2 are marked and saved")

        def win(x):
            return [max(0, int(x * 1000 // S.SR) - 10), 40]
        partner = {"traceProbe": {"window": win(t), "samples": [t + AFTER + k - 2], "channel": 0}}
        at_clean = {"traceProbe": {"window": win(clean), "samples": [clean], "channel": 0}}
        # the start of the row's own span, which the partner's (k samples later) does not reach
        at_row = {"traceProbe": {"window": win(t), "samples": [t - S.PEAK + 1], "channel": 0}}
        only = {"clusters": [2, 3]}
        steps = [{"guiState": {"newDisplay": "traces"}}, off, {"select": []}, partner,
                 {"traceProbe": {"window": [0, 40], "samples": [], "channel": 0}}, {"traceCollision": "next"},
                 {"select": [2, 3]}, {"onlyCollisions": dict(only)}, at_clean, at_row,     # 3 shown: its partner is not grey either
                 {"onlyCollisions": dict(only, on=True)}, at_clean, at_row,
                 {"onlyCollisions": dict(only, on=False)}, at_clean]
        rep = R.run(klusters, f"{base}.clu.standard.1", steps, d)
        pr = [x.get("probes", []) for x in results(rep, "traceProbe")]
        oc = results(rep, "onlyCollisions"); nav = results(rep, "traceCollision"); cr = results(rep, "collisionRows")
        if len(pr) < 7 or not pr[0] or len(oc) < 3:
            check(False, "the steps ran", str(rep.get("results"))[:600] + rep.get("stderr", "")[-600:])
            return 1
        check(bool(cr) and cr[0].get("corrected", 1) == 0, "the correction is off: no row is corrected", str(cr[0].get("corrected")))
        p = pr[0][0].get("partner", {})
        check(p.get("partners", 0) >= 1 and p.get("cluster") == 3 and p.get("offset") in (k - 1, k, k + 1) and p.get("pixels", 0) >= 2,
              "correction off: the trace view still holds the row's partner, of cluster 3, at the planted offset", str(p))
        check(len(nav) == 1 and nav[0].get("startMs", 0) > 0, "correction off: Next Collision moves the window", str(nav[0].get("startMs")))
        c_off, c_on, c_back = pr[2][0], pr[4][0], pr[6][0]
        held = [x.get("clusterSpikes", -1) for x in results(rep, "traceProbe")]     # spikes drawn in a cluster's colour
        check(c_off.get("grey", 1) == 0 and held[2] >= 1, "Show Only Collisions off: the clean spike of cluster 2 is drawn as its cluster's, not in the grey",
              f"grey {c_off.get('grey')}, {held[2]} cluster spikes in the window")
        check(oc[1].get("on") is True and c_on.get("grey", 0) >= 2 and held[4] < held[2],
              "on: the clean spike is drawn in the detected spikes' grey and is no longer one of the cluster's",
              f"grey {c_on.get('grey')}, cluster spikes {held[2]} -> {held[4]}")
        check(1 <= held[5] <= held[3], "on: the collision row of cluster 2 is still one of the cluster's", f"{held[3]} -> {held[5]}")
        check(oc[2].get("on") is False and c_back.get("grey", 1) == 0, "off again: the clean spike has its colour back", str(c_back.get("grey")))
        check(oc[0].get("note", "x") == "" and str(marked) in oc[1].get("note", "") and oc[2].get("note", "x") == "",
              "the status bar holds a note with the number of rows only while it is on", str([x.get("note") for x in oc]))
        c2 = oc[1]["clusters"]["2"]
        check(c2.get("counted") == c2.get("drawn") and 0 < c2["counted"] < c2["total"] and oc[0]["clusters"]["2"].get("counted") == c2["total"],
              "the count behind the waveform view's shown / total is the collision rows of the cluster", str(c2))

    with tempfile.TemporaryDirectory() as d:
        base, _clu, _plan, _before, _raw = M.build(d, "onetablenone")
        steps = [{"guiState": {"newDisplay": "traces"}}, off, {"select": []}, partner,
                 {"traceProbe": {"window": [0, 40], "samples": [], "channel": 0}}, {"traceCollision": "next"}]
        rep = R.run(klusters, f"{base}.clu.standard.1", steps, d)
        pr = [x.get("probes", []) for x in results(rep, "traceProbe")]; nav = results(rep, "traceCollision")
        good = bool(pr and pr[0]) and pr[0][0].get("partner", {}).get("partners", 1) == 0 and len(nav) == 1 and nav[0].get("startMs") == 0
        check(good, "NEGATIVE CONTROL: without marks, correction off: no partner, and Next Collision does not move",
              str(pr[0][0].get("partner") if pr and pr[0] else rep.get("stderr", "")[-400:]))

    print("FAILED" if M.fails else "PASSED", f"({M.fails} failure(s))" if M.fails else "")
    return 1 if M.fails else 0


if __name__ == "__main__":
    sys.exit(main())
