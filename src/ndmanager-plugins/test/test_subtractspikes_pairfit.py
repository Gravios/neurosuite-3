#!/usr/bin/env python3
"""process_subtractspikes --pair-fit: near-synchronous partners fitted jointly.

A synthetic 4-channel recording, three units with different footprints (1,800 spikes).  On
90 of unit 2's spikes a spike of unit 3 or 4 is added 3 samples or less away, with no .res
row (it sits on the detected spike's own trough: the detector cannot see it).

  1. --pair-fit finds >= 70 % of them with the right unit and lag (+-1), and claims a
     partner on <= 1 % of the spikes without one; their windows' residual drops.
  2. The .pairs sidecar lists them (row, time, unit, partner, lag, gain, improvement).
  3. NEGATIVE CONTROL: the same recording without the added partners -> <= 0.5 % claims.
  4. NEGATIVE CONTROL: without --pair-fit there is no .pairs and the output is the plain
     model-mode output.
  5. A partner 5 samples away (beyond --pair-max-lag 3) is not claimed at the edge lag.
"""
import os
import subprocess
import sys
import tempfile

import numpy as np
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPT = os.path.join(HERE, "..", "scripts", "process_subtractspikes")
SR, NCH, NS, PEAK = 32552, 4, 42, 20
G = {2: np.array([1400, 700, 200, 60.]), 3: np.array([60, 300, 900, 500.]), 4: np.array([200, 900, 600, 100.])}

fails = 0


def check(ok, what):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    fails += not ok


def wave(t, gains):
    w = -np.exp(-(t / 1.6) ** 2) + 0.35 * np.exp(-((t - 5.0) / 3.0) ** 2)
    return np.outer(w, gains)


def recording(seed, partners=True, partner_lags=(-3, 4)):
    rng = np.random.default_rng(seed)
    n = SR * 30
    x = rng.normal(0, 12, (n, NCH))
    times = np.sort(rng.choice(np.arange(500, n - 500, 120), 1800, replace=False))
    lab = rng.choice([2, 3, 4], times.size).astype(np.int32)
    for t0, c in zip(times, lab):
        idx = np.arange(t0 - 40, t0 + 50)
        x[idx] += wave(idx - t0, G[c]) * rng.uniform(0.95, 1.05)
    host = np.flatnonzero(lab == 2)[::4][:90]
    plag = rng.integers(partner_lags[0], partner_lags[1], host.size)
    pcl = rng.choice([3, 4], host.size)
    if partners:
        for h, L, c in zip(host, plag, pcl):
            t0 = times[h] + L
            idx = np.arange(t0 - 40, t0 + 50)
            x[idx] += wave(idx - t0, G[c])
    return np.round(x).astype(np.int16), times, lab, host, plag, pcl


def run(d, xi, times, lab, out, *flags):
    xi.tofile(f"{d}/s.dat"); times.astype(np.int64).tofile(f"{d}/s.res.1")
    np.stack([xi[r - PEAK:r - PEAK + NS] for r in times]).tofile(f"{d}/s.spk.1")
    np.concatenate([[lab.max() + 1], lab]).astype(np.int32).tofile(f"{d}/s.clu.1")
    spec = f"{d}/s.res.1:{d}/s.spk.1:{d}/s.clu.1:0,1,2,3:{NS}:{PEAK + 1}"
    p = subprocess.run([sys.executable, SCRIPT, "-n", str(NCH), "-s", str(SR), "--subtraction-mode", "model",
                        *flags, f"{d}/s.dat", f"{d}/{out}", spec], capture_output=True, text=True)
    if p.returncode:
        print(p.stderr[-2000:])
    y = np.fromfile(f"{d}/{out}", np.int16).reshape(-1, NCH).astype(np.float64)
    pairs = None
    if os.path.exists(f"{d}/{out}.pairs"):
        pairs = [ln.rstrip("\n").split("\t") for ln in Path(f"{d}/{out}.pairs").read_text().splitlines(keepends=True) if not ln.startswith(("#", "group"))]
    return y, pairs


def main():
    import importlib.util
    if importlib.util.find_spec("scipy") is None:
        print("SKIPPED: scipy not installed")
        return 0
    with tempfile.TemporaryDirectory() as d:
        xi, times, lab, host, plag, pcl = recording(11)
        y, pairs = run(d, xi, times, lab, "pf.dat", "--pair-fit")
        y0, pairs0 = run(d, xi, times, lab, "plain.dat")
        check(pairs is not None, "--pair-fit writes OUTPUT.pairs")
        got = {int(p[1]): (int(p[4]), int(p[5])) for p in (pairs or [])}
        truth = {int(h): (int(c), int(L)) for h, c, L in zip(host, pcl, plag)}
        hit = sum(1 for i, (c, L) in truth.items() if i in got and got[i][0] == c and abs(got[i][1] - L) <= 1)
        fp = sum(1 for i in got if i not in truth)
        n_none = times.size - len(truth)
        print(f"    added {len(truth)}, claimed {len(got)}, right unit and lag {hit}, claims without a partner {fp} of {n_none}")
        check(hit >= 0.7 * len(truth), "found >= 70 % of the near-synchronous partners (unit and lag +-1)")
        check(fp <= 0.01 * n_none, "claims a partner on <= 1 % of the spikes without one")
        if pairs:
            p = pairs[0]
            check(len(p) == 10 and int(p[2]) == int(times[int(p[1])]) and int(p[6]) == int(p[2]) + int(p[5]),
                  "the .pairs line holds row, time, unit, partner, lag, partner time, gain, improvement, threshold")

        def host_rms(z):
            return np.sqrt(np.mean([(z[times[h] - PEAK:times[h] - PEAK + NS] ** 2).mean() for h in host]))
        r1, r0 = host_rms(y), host_rms(y0)
        print(f"    residual RMS in the windows with a partner: pair fit {r1:.1f}, plain {r0:.1f} (noise 12)")
        # 56.8 vs 96.0 when written; 56.2 vs 93.6 once fully clean clusters lost their trimming
        check(r1 < 0.65 * r0, "the partners are subtracted too (residual of those windows < 65 % of plain)")
        check(pairs0 is None, "NEGATIVE CONTROL: no --pair-fit, no .pairs")

        xn, tn, ln_, _, _, _ = recording(11, partners=False)
        _, pn = run(d, xn, tn, ln_, "none.dat", "--pair-fit")
        print(f"    no partners added: {len(pn)} claims of {tn.size}")
        check(len(pn) <= 0.005 * tn.size, "NEGATIVE CONTROL: without added partners <= 0.5 % of spikes get one")

        xf, tf, lf, hf, _, _ = recording(12, partner_lags=(5, 6))
        _, pfar = run(d, xf, tf, lf, "far.dat", "--pair-fit")
        edge = sum(1 for p in pfar if int(p[1]) in set(hf.tolist()))
        print(f"    partners 5 samples away: {edge} claimed (of {hf.size})")
        check(edge <= 0.05 * hf.size, "a partner beyond --pair-max-lag is not claimed at the edge lag")
    print(f"test_subtractspikes_pairfit: {'PASS' if not fails else 'FAIL'}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
