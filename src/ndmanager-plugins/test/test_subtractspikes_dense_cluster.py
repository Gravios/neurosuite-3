#!/usr/bin/env python3
"""process_subtractspikes, model mode: a cluster with few uncontaminated spikes.

When fewer than --min-clean-frac of a cluster's spikes are free of overlapping neighbors,
its template is built from all of them (trimmed mean).  The burst (ISI) model then took the
clean spikes' times beside all spikes' waveforms; the arrays differed in length and the run
aborted ("could not broadcast").  A cluster that collides often is exactly such a cluster.

Synthetic: unit 2 (600 spikes) and unit 3 (240 spikes, 180 of them within 30 samples of a
unit-2 spike, so about 25 % clean).  The run must succeed and subtract both units.
"""
import os
import subprocess
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPT = os.path.join(HERE, "..", "scripts", "process_subtractspikes")
SR, NCH, NS, PEAK = 32552, 4, 42, 20

fails = 0


def check(ok, what):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    fails += not ok


def wave(t, gains):
    w = -np.exp(-(t / 1.6) ** 2) + 0.35 * np.exp(-((t - 5.0) / 3.0) ** 2)
    return np.outer(w, gains)


def main():
    import importlib.util
    if importlib.util.find_spec("scipy") is None:
        print("SKIPPED: scipy not installed")
        return 0
    rng = np.random.default_rng(9)
    n = SR * 12
    x = rng.normal(0, 12, (n, NCH))
    tA = np.sort(rng.choice(np.arange(500, n - 500, 600), 600, replace=False))
    near = tA[::3][:180] + rng.integers(12, 31, 180) * rng.choice([-1, 1], 180)
    far = rng.choice(np.arange(800, n - 800, 600), 60, replace=False)      # between unit 2's grid points
    tB = np.concatenate([near, far])
    for t0 in tA:
        idx = np.arange(t0 - 40, t0 + 50); x[idx] += wave(idx - t0, np.array([1400, 700, 200, 60.]))
    for t0 in tB:
        idx = np.arange(t0 - 40, t0 + 50); x[idx] += wave(idx - t0, np.array([60, 300, 900, 500.]))
    res = np.concatenate([tA, tB]); clu = np.concatenate([np.full(tA.size, 2), np.full(tB.size, 3)]).astype(np.int32)
    o = np.argsort(res, kind="stable"); res, clu = res[o], clu[o]
    xi = np.round(x).astype(np.int16)
    with tempfile.TemporaryDirectory() as d:
        xi.tofile(f"{d}/s.dat"); res.astype(np.int64).tofile(f"{d}/s.res.1")
        np.stack([xi[r - PEAK:r - PEAK + NS] for r in res]).tofile(f"{d}/s.spk.1")
        np.concatenate([[4], clu]).astype(np.int32).tofile(f"{d}/s.clu.1")
        spec = f"{d}/s.res.1:{d}/s.spk.1:{d}/s.clu.1:0,1,2,3:{NS}:{PEAK + 1}"
        p = subprocess.run([sys.executable, SCRIPT, "-n", str(NCH), "-s", str(SR), "--subtraction-mode", "model",
                            f"{d}/s.dat", f"{d}/o.dat", spec], capture_output=True, text=True)
        check(p.returncode == 0, "model mode runs on a cluster with about 25 % uncontaminated spikes"
              + ("" if p.returncode == 0 else " -- " + p.stderr.strip().splitlines()[-1]))
        check("trimmed-mean fallback" in p.stderr, "that cluster took the trimmed-mean fallback")
        if p.returncode == 0:
            y = np.fromfile(f"{d}/o.dat", np.int16).reshape(-1, NCH).astype(float)
            before = np.sqrt(np.mean([(xi[t - PEAK:t - PEAK + NS].astype(float) ** 2).mean() for t in far]))
            after = np.sqrt(np.mean([(y[t - PEAK:t - PEAK + NS] ** 2).mean() for t in far]))
            check(after < 0.3 * before, f"its spikes were subtracted (window RMS {before:.0f} -> {after:.0f})")
    print(f"test_subtractspikes_dense_cluster: {'PASS' if not fails else 'FAIL'}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
