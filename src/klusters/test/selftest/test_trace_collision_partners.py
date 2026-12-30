#!/usr/bin/env python3
"""The trace view draws a collision row's partner, the second spike the row holds.

A partner is no row of its own (the .eap names it by an offset from its row), so the trace view
drew it like a spike the detector missed.  Now it is drawn dashed over its own span: in its
cluster's colour when that cluster is shown, else in the detected spikes' grey.  View > Traces >
Show Collision Fits adds, over the row, the trace with what the fit takes out subtracted; Next and
Previous Collision centre the trace on the collision rows of the shown clusters.

The session of test_mark_collisions (cluster 2's rows with unit 3's spike planted 5-8 samples
away).  One planted row is taken whose partner's span reaches past the row's own; the probe looks
at a sample that only the partner's span holds:

  - with the collisions marked and no cluster shown, that sample is drawn in the grey, as a partner
    of cluster 3;
  - with cluster 3 shown, in cluster 3's colour and not the grey;
  - NEGATIVE CONTROL: without the marks (no collision record) the view has no partner, and that
    sample has the trace's own colour;
  - NEGATIVE CONTROL: the same place after a row that is no collision holds no partner;
  - Show Collision Fits, zoomed in to single samples: the partners carry a fit and the foreground
    colour appears at the row; off again, it is gone;
  - Next Collision centres the window on a marked row, again on a later one, Previous on the first;
    NEGATIVE CONTROL: without the marks it does not move the window.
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
AFTER = S.NSAMP - S.PEAK                  # samples after the peak a spike's span holds


def results(rep, key):
    return [x for x in rep.get("results", []) if key in x.get("step", {})]


def main():
    klusters = R.skip_without_binary()
    with tempfile.TemporaryDirectory() as d:
        base, clu, plan, _before, _raw = M.build(d, "tracepartners")
        res = np.fromfile(f"{base}.res.standard.1", np.int64)
        rows, tau = plan[2]
        natural = M.build.natural[2] | M.build.natural[3]
        # a planted row with the partner late, and no other spike within 3 ms of it
        pick = None
        for r, k in zip(rows, tau):
            t = int(res[r])
            if k >= 6 and np.sum(np.abs(res - t) < 60) == 1 and int(r) not in natural:
                pick = (int(r), t, int(k))
                break
        check(pick is not None, "a planted row with a late partner and no other spike near")
        if not pick:
            return 1
        row, t, k = pick
        only_partner = t + AFTER + k - 2          # past the row's span, inside the partner's
        clean = None                              # a row of cluster 2 that is no collision
        for r in np.flatnonzero(clu == 2):
            if int(r) not in set(rows.tolist()) | natural and np.sum(np.abs(res - res[r]) < 60) == 1:
                clean = int(res[r])
                break
        t0 = max(0, int(t * 1000 // S.SR) - 10)
        probe = {"traceProbe": {"window": [t0, 40], "samples": [only_partner, t + k], "channel": 0}}
        # zoomed in (every sample a point): the fits are drawn there, and the dashes sample by sample
        close = {"traceProbe": {"window": [max(0, int(t * 1000 // S.SR) - 4), 10], "samples": [only_partner, t + k], "channel": 0}}
        c0 = max(0, int(clean * 1000 // S.SR) - 10)
        probe_clean = {"traceProbe": {"window": [c0, 40], "samples": [clean + AFTER + k - 2], "channel": 0}}
        mark = {"markCollisions": {"clusters": [2], "apply": True}}

        steps = [{"guiState": {"newDisplay": "traces"}}, mark, {"select": []}, probe, probe_clean,
                 {"select": [3]}, probe,
                 {"traceCollision": "fits"}, close, {"traceCollision": "nofits"}, close,
                 {"select": [2]},
                 {"traceProbe": {"window": [0, 40], "samples": [], "channel": 0}},
                 {"traceCollision": "next"}, {"traceCollision": "next"}, {"traceCollision": "previous"}]
        rep = R.run(klusters, f"{base}.clu.standard.1", steps, d)
        pr = [x.get("probes", []) for x in results(rep, "traceProbe")]
        if len(pr) < 6 or not pr[0]:
            check(False, "the probes ran", str(rep.get("results"))[:800] + rep.get("stderr", "")[-800:])
            return 1
        hidden, at_clean, shown, fits, nofits = pr[0], pr[1], pr[2], pr[3], pr[4]
        p = hidden[0].get("partner", {})
        check(p.get("partners", 0) >= 1 and p.get("cluster") == 3 and p.get("offset") in (k - 1, k, k + 1),
              "marked: the view holds the row's partner, of cluster 3, at the planted offset", str(p))
        check(p.get("isGrey") is True and p.get("pixels", 0) >= 2 and hidden[0].get("grey", 0) >= 2,
              "no cluster shown: past the row's own span the partner is drawn in the grey", str(hidden[0]))
        q = at_clean[0].get("partner", {})
        check("pixels" not in q and at_clean[0].get("grey", 1) == 0,
              "NEGATIVE CONTROL: the same place after a row that is no collision holds no partner and no grey", str(at_clean[0]))
        s = shown[0].get("partner", {})
        check(s.get("isGrey") is False and s.get("pixels", 0) >= 2 and s.get("color") != p.get("color"),
              "cluster 3 shown: the partner is drawn in cluster 3's colour, not the grey", str(shown[0]))
        f, n = fits[1].get("partner", {}), nofits[1].get("partner", {})
        check(f.get("fits", 0) >= 1 and f.get("fitsShown") is True and f.get("foreground", 0) > n.get("foreground", 0),
              "Show Collision Fits: the partners carry a fit and the foreground colour appears at the row",
              str({key: f.get(key) for key in ("fits", "foreground")}) + " against " + str({key: n.get(key) for key in ("fits", "foreground")}))
        check(n.get("fits", 1) == 0 and n.get("fitsShown") is False, "off again: no fit is held or drawn", str(n))
        z = nofits[0].get("partner", {})
        check(z.get("isGrey") is False and z.get("pixels", 0) >= 2, "zoomed in to single samples, the partner is drawn too", str(z))

        nav = results(rep, "traceCollision")[2:]
        marked = np.sort(res[sorted(set(rows.tolist()) | M.build.natural[2])])   # the planted rows and those nobody planted
        def centre(x):
            return (x.get("startMs", -1) + x.get("windowMs", 0) / 2.0) * S.SR / 1000.0
        def near(x):
            return float(np.min(np.abs(marked - centre(x)))) if x.get("startMs", -1) >= 0 else 1e9
        ok = len(nav) == 3 and all(x.get("enabled") for x in nav)
        check(ok and near(nav[0]) <= 2 * S.SR / 1000.0 and near(nav[1]) <= 2 * S.SR / 1000.0 and centre(nav[1]) > centre(nav[0]) + 20,
              "Next Collision centres the window on a marked row, then on a later one",
              str([(x.get("startMs"), round(near(x), 1)) for x in nav]))
        check(ok and abs(centre(nav[2]) - centre(nav[0])) <= 2 * S.SR / 1000.0, "Previous Collision goes back to the first",
              str([x.get("startMs") for x in nav]))

    with tempfile.TemporaryDirectory() as d:
        base, clu, plan, _before, _raw = M.build(d, "tracenomarks")
        steps = [{"guiState": {"newDisplay": "traces"}}, {"select": []}, probe,
                 {"traceProbe": {"window": [0, 40], "samples": [], "channel": 0}}, {"traceCollision": "next"}]
        rep = R.run(klusters, f"{base}.clu.standard.1", steps, d)
        pr = [x.get("probes", []) for x in results(rep, "traceProbe")]
        nav = results(rep, "traceCollision")
        good = bool(pr and pr[0]) and pr[0][0].get("partner", {}).get("partners", 1) == 0 and pr[0][0].get("grey", 1) == 0 \
            and pr[0][0].get("trace", 0) >= 2
        check(good, "NEGATIVE CONTROL: without the marks the view has no partner; that sample has the trace's own colour",
              str(pr[0][0]) if pr and pr[0] else rep.get("stderr", "")[-500:])
        check(len(nav) == 1 and nav[0].get("startMs") == 0, "NEGATIVE CONTROL: without the marks Next Collision does not move the window",
              str(nav))

    print("FAILED" if M.fails else "PASSED", f"({M.fails} failure(s))" if M.fails else "")
    return 1 if M.fails else 0


if __name__ == "__main__":
    sys.exit(main())
