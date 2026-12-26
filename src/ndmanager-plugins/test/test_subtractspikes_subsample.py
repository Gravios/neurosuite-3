#!/usr/bin/env python3
"""process_subtractspikes, model mode: the sub-sample shift.

A synthetic 4-channel recording: one unit (300 spikes, each up to half a sample off the
grid of its .res time) and 30 spikes of a second, smaller unit hidden 12 samples after unit
spikes (no .res row: the detector's dead time).  Layer 1 (the mean template) is forced, so
the shift is measured on its own and not through the PC1 model's exponential fit.

  1. With the shift, the unit windows' residual is at least 30 % lower than without it
     (NEGATIVE CONTROL: --no-subsample-shift leaves the half-sample error well above the
     noise).
  2. The default (Layer 2) run with the shift leaves no more than without it.
  3. The hidden spikes survive model mode (>= 80 % of their peak); NEGATIVE CONTROL: raw
     mode, which subtracts the stored window itself, removes most of them.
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


def unit_wave(t, gains, a=1.0, width=1.6, rebound=0.35):
    """A biphasic spike at continuous time t (samples from its peak), per channel."""
    w = -np.exp(-(t / width) ** 2) + rebound * np.exp(-((t - 5.0) / 3.0) ** 2)
    return a * np.outer(w, gains)


def make(d):
    rng = np.random.default_rng(7)
    n = SR * 12
    x = rng.normal(0, 12, (n, NCH))
    g1 = np.array([1200, 800, 300, 100.0])
    g2 = np.array([50, 200, 500, 300.0])
    t_true = np.sort(rng.choice(np.arange(500, n - 500, 150), 300, replace=False)) + rng.uniform(-0.5, 0.5, 300)
    for tt in t_true:
        base = int(np.floor(tt)) - 40
        idx = np.arange(base, base + 90)
        x[idx] += unit_wave(idx - tt, g1, a=rng.uniform(0.9, 1.1))
    res = np.round(t_true).astype(np.int64)
    hidden = res[::10][:30] + 12                         # the second unit, 12 samples later, no row
    for th in hidden:
        idx = np.arange(th - 40, th + 50)
        x[idx] += unit_wave(idx - th, g2)
    res_all = res
    clu = np.full(res_all.size, 2, np.int32)
    xi = np.round(x).astype(np.int16)
    xi.tofile(os.path.join(d, "s.dat"))
    res_all.tofile(os.path.join(d, "s.res.1"))
    np.stack([xi[r - PEAK:r - PEAK + NS] for r in res_all]).tofile(os.path.join(d, "s.spk.1"))
    np.concatenate([[3], clu]).astype(np.int32).tofile(os.path.join(d, "s.clu.1"))
    return xi, res, hidden


def run(d, out, *flags, mode="model"):
    spec = f"{d}/s.res.1:{d}/s.spk.1:{d}/s.clu.1:0,1,2,3:{NS}:{PEAK + 1}"
    p = subprocess.run([sys.executable, SCRIPT, "-n", str(NCH), "-s", str(SR), "--subtraction-mode", mode,
                        *flags, f"{d}/s.dat", f"{d}/{out}", spec], capture_output=True, text=True)
    if p.returncode:
        print(p.stderr[-2000:])
    return np.fromfile(f"{d}/{out}", np.int16).reshape(-1, NCH).astype(np.float64), p.stderr


def main():
    import importlib.util
    if importlib.util.find_spec("scipy") is None:      # model mode fits its exponential templates with scipy
        print("SKIPPED: scipy not installed")
        return 0
    with tempfile.TemporaryDirectory() as d:
        x, res, hidden = make(d)
        near_hidden = np.zeros(res.size, bool)
        for th in hidden:
            near_hidden |= np.abs(res - th) < 60
        clean = res[~near_hidden]

        def unit_rms(y):
            return np.sqrt(np.mean([(y[r - PEAK:r - PEAK + NS] ** 2).mean() for r in clean]))

        L1 = ("--min-exp-spikes", "1000000000")
        new, log = run(d, "new.dat", *L1)
        noshift, _ = run(d, "noshift.dat", *L1, "--no-subsample-shift")
        r_new, r_old = unit_rms(new), unit_rms(noshift)
        print(f"    Layer 1, unit-window residual RMS: with shift {r_new:.1f}, without {r_old:.1f} (noise 12)")
        check("sub-sample shift on" in log, "the log says the shift is on (the default)")
        check(r_new < 0.7 * r_old, "the sub-sample shift lowers the unit windows' residual by >= 30 %")
        check(r_old > 1.3 * 12, "NEGATIVE CONTROL: without it the half-sample error stays well above the noise")

        l2, _ = run(d, "l2.dat")
        l2_old, _ = run(d, "l2_old.dat", "--no-subsample-shift")
        r2, r2_old = unit_rms(l2), unit_rms(l2_old)
        print(f"    Layer 2 (default), unit-window residual RMS: with shift {r2:.1f}, without {r2_old:.1f}")
        check(r2 <= r2_old * 1.01, "Layer 2: the shift leaves no more than without it")

        raw, _ = run(d, "raw.dat", mode="raw")

        def hidden_peak(y):
            return np.median([np.abs(y[th - 2:th + 3, 2]).max() for th in hidden])
        h0, hm, hr = hidden_peak(x), hidden_peak(new), hidden_peak(raw)
        print(f"    hidden spikes' peak on channel 2: original {h0:.0f}, model {hm:.0f}, raw {hr:.0f}")
        check(hm >= 0.8 * h0, "the hidden spikes survive model mode (>= 80 % of their peak)")
        check(hr < 0.3 * h0, "NEGATIVE CONTROL: raw mode removes most of them (it subtracts the stored window)")
    print(f"test_subtractspikes_subsample: {'PASS' if not fails else 'FAIL'}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
