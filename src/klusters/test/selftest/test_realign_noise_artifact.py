#!/usr/bin/env python3
"""Preferences > Realignment > "Also align the noise and artifact clusters, spike by spike":
the noise (0) and artifact (1) clusters are aligned each spike on its own peak, on its own
largest channels (--align-peak), not against a template -- such a cluster holds many units.

On the synthetic session (two units of different shapes on different channels, .res jittered
by -2..+2 samples around the true peak), unit 2's spikes are put in cluster 0 and unit 3's in
cluster 1, then one half of each into the other, so each cluster mixes the two shapes.

  1. Realign Spikes on cluster 0 with the preference on (top 2 channels): most of its spikes
     land within a sample of their true time; cluster 1 and the other clusters do not move.
  2. Clusters > Realign with it on: clusters 0 and 1 are both aligned.
  3. NEGATIVE CONTROL: with it off, Realign Spikes on cluster 0 starts nothing, and
     Clusters > Realign leaves clusters 0 and 1 where they were (and still aligns cluster 2).
"""
import os
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import session as S            # noqa: E402
import run as R                # noqa: E402

fails = 0


def check(ok, what, extra=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what + (("\n" + extra) if (not ok and extra) else ""))
    fails += not ok


def mixed_session(d, name):
    """The synthetic session with clusters 0 and 1 each holding both units' spikes, plus a
    unit cluster 2 (a third of unit 2) left as it is."""
    base, made = S.make_session(d, name)
    clu = made["clu"].copy()
    rng = np.random.default_rng(3)
    u2, u3 = np.flatnonzero(clu == 2), np.flatnonzero(clu == 3)
    rng.shuffle(u2); rng.shuffle(u3)
    keep2 = u2[: u2.size // 3]                       # stays a unit: cluster 2
    rest2 = u2[u2.size // 3:]
    clu[rest2[: rest2.size // 2]] = 0
    clu[rest2[rest2.size // 2:]] = 1
    clu[u3[: u3.size // 2]] = 0
    clu[u3[u3.size // 2:]] = 1
    clu[keep2] = 2
    with open(f"{base}.clu.standard.1", "wb") as fh:
        np.array([int(clu.max()) + 1], np.int32).tofile(fh)
        clu.astype(np.int32).tofile(fh)
    return base, made["truth"], made["res"], clu


def near(res, truth, m):
    return float(np.mean(np.abs(res[m] - truth[m]) <= 1))


def main():
    klusters = R.skip_without_binary()
    prefs = dict(realignFromAnySpace=True, realignNoiseTopChannels=2)

    # 1. Realign Spikes on cluster 0
    with tempfile.TemporaryDirectory() as d:
        base, truth, res0, clu = mixed_session(d, "rat")
        rep = R.run(klusters, f"{base}.clu.standard.1", [{"realign": 0}, {"save": True}], d,
                    realignNoiseArtifact=True, **prefs)
        check(rep.get("code") == 0 and rep["rc"] == 0, f"cluster 0: the realign ran and saved (code {rep.get('code')})",
              rep.get("stderr", "")[-1500:])
        log = next((r["log"] for r in rep.get("results", []) if "realignDone" in r), "")
        check("each spike on its own peak" in log and "2 largest channel(s)" in log,
              "cluster 0: the log names the per-spike alignment on 2 channels", log[-800:])
        res = S.read_res(f"{base}.res.standard.1")
        before, after = near(res0, truth, clu == 0), near(res, truth, clu == 0)
        print(f"    cluster 0 within 1 sample of the true time: before {100 * before:.0f} %, after {100 * after:.0f} %")
        check(after >= 0.95 and after > before + 0.2, f"cluster 0: its spikes are aligned ({after:.2f}, before {before:.2f})")
        check(np.array_equal(res[clu != 0], res0[clu != 0]), "cluster 0: no other cluster's spike moved")

    # 2. Clusters > Realign with the preference on: 0 and 1 both
    with tempfile.TemporaryDirectory() as d:
        base, truth, res0, clu = mixed_session(d, "rat")
        rep = R.run(klusters, f"{base}.clu.standard.1", [{"alignAll": True}, {"save": True}], d,
                    realignNoiseArtifact=True, **prefs)
        check(rep.get("code") == 0 and rep["rc"] == 0, f"Clusters > Realign, on: ran and saved (code {rep.get('code')})",
              rep.get("stderr", "")[-1500:])
        res = S.read_res(f"{base}.res.standard.1")
        for c in (0, 1):
            before, after = near(res0, truth, clu == c), near(res, truth, clu == c)
            check(after >= 0.95 and after > before + 0.2,
                  f"Clusters > Realign, on: cluster {c} aligned ({after:.2f}, before {before:.2f})")

    # 3. NEGATIVE CONTROL: off
    with tempfile.TemporaryDirectory() as d:
        base, truth, res0, clu = mixed_session(d, "rat")
        rep = R.run(klusters, f"{base}.clu.standard.1", [{"realign": 0}, {"save": True}], d,
                    realignNoiseArtifact=False, **prefs)
        started = next((r.get("started") for r in rep.get("results", []) if "started" in r), None)
        check(rep.get("code") == 0 and started is False, f"NEGATIVE CONTROL: off, Realign Spikes on cluster 0 started nothing (started={started})",
              rep.get("stderr", "")[-1500:])
        check(np.array_equal(S.read_res(f"{base}.res.standard.1"), res0), "NEGATIVE CONTROL: off, no spike moved")
    with tempfile.TemporaryDirectory() as d:
        base, truth, res0, clu = mixed_session(d, "rat")
        rep = R.run(klusters, f"{base}.clu.standard.1", [{"alignAll": True}, {"save": True}], d,
                    realignNoiseArtifact=False, **prefs)
        check(rep.get("code") == 0 and rep["rc"] == 0, f"Clusters > Realign, off: ran and saved (code {rep.get('code')})",
              rep.get("stderr", "")[-1500:])
        res = S.read_res(f"{base}.res.standard.1")
        noise = (clu == 0) | (clu == 1)
        check(np.array_equal(res[noise], res0[noise]), "NEGATIVE CONTROL: off, clusters 0 and 1 did not move")
        check(near(res, truth, clu == 2) > near(res0, truth, clu == 2),
              "off: the unit cluster 2 was still aligned (the batch ran)")

    print(f"test_realign_noise_artifact: {'PASS' if not fails else 'FAIL'} ({fails} failed)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
