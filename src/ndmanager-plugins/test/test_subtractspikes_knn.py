#!/usr/bin/env python3
"""process_subtractspikes, knn mode: local median templates.

A synthetic 4-channel recording.  Cluster 2 holds three cells (three .clc atoms) whose
profiles also drift slowly across the channels over the recording -- a cluster one template
cannot describe.  Cluster 3 is one steady cell.  40 spikes of a small cell sit 12 samples
after cluster-2 spikes with no .res row (the detector's dead time): what a re-detection
should find after the strip.

  1. knn mode leaves at most 60 % of model mode's residual energy at cluster 2's windows
     (NEGATIVE CONTROL: model mode, one template per cluster, leaves it).
  2. --knn-by atom leaves less than --knn-by cluster (the atoms are three cells; NEGATIVE
     CONTROL: by cluster the neighbors mix them).
  3. On the steady cluster 3, knn is no worse than model mode (within 20 %).
  4. The hidden spikes survive knn mode (>= 80 % of their peak): the neighbors are chosen by
     time, not by likeness, so a small spike on one window is not in its template.
     NEGATIVE CONTROL: raw mode removes most of them.
  5. --knn-k below 10 is refused; knn takes --pair-fit and --cleaned-spk like model mode.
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


def wave(t, gains, a=1.0, width=1.6, rebound=0.35):
    w = -np.exp(-(t / width) ** 2) + rebound * np.exp(-((t - 5.0) / 3.0) ** 2)
    return a * np.outer(w, gains)


def make(d):
    rng = np.random.default_rng(11)
    n = SR * 16
    x = rng.normal(0, 12, (n, NCH))
    cells = [np.array([1100, 700, 250, 80.0]), np.array([300, 900, 700, 200.0]), np.array([150, 400, 950, 600.0])]
    steady = np.array([600, 600, 400, 200.0])
    slots = np.arange(600, n - 600, 110)
    pick = np.sort(rng.choice(slots, 1500, replace=False))
    kind = rng.integers(0, 4, pick.size)                  # 0..2: the cells of cluster 2; 3: cluster 3
    res, clu, clc = [], [], []
    for t, k in zip(pick, kind):
        f = t / n                                         # slow drift: the profile rolls across the channels
        if k < 3:
            g = np.roll(cells[k], 0) * (1 - 0.5 * f) + np.roll(cells[k], 1) * 0.5 * f
            clu.append(2); clc.append(1 + k)
        else:
            g = steady
            clu.append(3); clc.append(4)
        idx = np.arange(t - 40, t + 50)
        x[idx] += wave(idx - t, g, a=rng.uniform(0.92, 1.08))
        res.append(t)
    res = np.array(res, np.int64)
    host = res[np.array(clu) == 2][::15][:40]
    hidden = host + 12
    small = np.array([60, 160, 260, 120.0])
    for th in hidden:
        idx = np.arange(th - 40, th + 50)
        x[idx] += wave(idx - th, small)
    xi = np.round(x).astype(np.int16)
    xi.tofile(os.path.join(d, "s.dat"))
    res.tofile(os.path.join(d, "s.res.1"))
    np.stack([xi[r - PEAK:r - PEAK + NS] for r in res]).tofile(os.path.join(d, "s.spk.1"))
    np.concatenate([[2], clu]).astype(np.int32).tofile(os.path.join(d, "s.clu.1"))
    np.concatenate([[4], clc]).astype(np.int32).tofile(os.path.join(d, "s.clc.1"))
    return xi, res, np.array(clu), hidden


def run(d, out, *flags, mode="model"):
    spec = f"{d}/s.res.1:{d}/s.spk.1:{d}/s.clu.1:0,1,2,3:{NS}:{PEAK + 1}:-:2,3"
    p = subprocess.run([sys.executable, SCRIPT, "-n", str(NCH), "-s", str(SR), "--subtraction-mode", mode,
                        *flags, f"{d}/s.dat", f"{d}/{out}", spec], capture_output=True, text=True)
    if p.returncode:
        return None, p.stderr
    return np.fromfile(f"{d}/{out}", np.int16).reshape(-1, NCH).astype(np.float64), p.stderr


def energy(y, times):
    """Mean squared value over the spike windows, the noise (12^2) taken off."""
    w = np.stack([y[t - 10:t + 14] for t in times])
    return float(np.mean(w ** 2) - 144.0)


def main():
    import importlib.util
    if importlib.util.find_spec("scipy") is None:
        print("SKIPPED: scipy not installed")
        return 0
    with tempfile.TemporaryDirectory() as d:
        xi, res, clu, hidden = make(d)
        far = lambda t: t[np.min(np.abs(t[:, None] - hidden[None, :]), axis=1) > 60]  # noqa: E731
        c2, c3 = far(res[clu == 2]), far(res[clu == 3])
        ym, _ = run(d, "m.dat")
        yk, log = run(d, "k.dat", mode="knn")
        yc, _ = run(d, "kc.dat", "--knn-by", "cluster", mode="knn")
        yr, _ = run(d, "r.dat", mode="raw")
        if ym is None or yk is None or yc is None or yr is None:
            print("  FAIL: a run failed: " + log[-1500:])
            return 1
        em, ek, ec = energy(ym, c2), energy(yk, c2), energy(yc, c2)
        print(f"  cluster 2 residual energy above noise: model {em:.0f}, knn by atom {ek:.0f}, knn by cluster {ec:.0f}")
        check("knn templates: median of the 100 nearest in time, by atoms (.clc) within clusters" in log,
              "knn mode reads the .clc beside the .clu and says so")
        check(ek <= 0.6 * em, "knn leaves at most 60 % of model mode's residual on the cluster of three drifting cells")
        check(ek < ec, "by atom leaves less than by cluster (negative control: neighbors of three cells mixed)")
        e3m, e3k = energy(ym, c3), energy(yk, c3)
        print(f"  cluster 3 (steady): model {e3m:.0f}, knn {e3k:.0f}")
        check(e3k <= 1.2 * max(e3m, 1.0) + 20, "on a steady cell knn is no worse than model mode")
        peak = lambda y: np.array([-(y[h - 2:h + 3, 2]).min() for h in hidden])  # noqa: E731
        p0 = peak(xi.astype(np.float64))
        true = 260.0
        pk, pr = np.median(peak(yk)), np.median(peak(yr))
        print(f"  hidden spikes, median trough on their best channel: knn {pk:.0f}, raw {pr:.0f} (true {true:.0f}; before {np.median(p0):.0f})")
        check(pk >= 0.8 * true, "the hidden spikes survive knn mode")
        check(pr < 0.5 * true, "raw mode removes most of them (negative control)")
        _, err = run(d, "bad.dat", "--knn-k", "5", mode="knn")
        check("--knn-k must be at least 10" in err, "--knn-k below 10 is refused")
        yp, err = run(d, "p.dat", "--pair-fit", "--cleaned-spk", mode="knn")
        check(yp is not None, "knn takes --pair-fit and --cleaned-spk" + ("" if yp is not None else ": " + err[-400:]))
        _, err = run(d, "b.dat", "--pair-fit", mode="botm")
        check("need --subtraction-mode model or knn" in err, "botm with --pair-fit is still refused")
    print("\n%s" % ("ALL OK" if not fails else f"{fails} FAILED"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
