#!/usr/bin/env python3
"""Stored windows that overlap are subtracted once.

Raw mode, a group without a .clu and a cluster too small to model take a spike out with its stored window
(.spk).  The windows were added up: a sample that two of them share was subtracted twice, which left the
signal there with its sign turned, and a sample shared with a fitted unit's window lost that unit's spike
twice.  Now each such window is set to the input minus its stored waveform.

The recording: a slow wave (the LFP) plus a high-pass band (noise 12 and the spikes), from which the stored
windows are cut.  Units 2 and 3, alone, in pairs 10 samples apart and in threes 8 samples apart (every spike
a row), and cluster 9 with three spikes, each 12 samples after a spike of unit 2.

  1. Raw mode: the band is gone from every window, sample for sample, also in the samples that two and that
     three windows share; the slow wave is left.
     NEGATIVE CONTROL: the stored windows added up (what the program did) leave the band in the shared
     samples as large as it was, and equal the output everywhere else.
  2. A group without a .clu, and windows cut by a chunk border: the same output.
  3. Model mode: the windows of cluster 9 (too small to model) are emptied; outside them the units are
     subtracted as when cluster 9 is not stripped.
     NEGATIVE CONTROL: its stored windows added to the units' fits leave the band in the shared samples.
"""
import os
import subprocess
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
PSS = os.path.abspath(os.path.join(HERE, "..", "scripts", "process_subtractspikes"))
SR, NCH, NS, PEAK = 32552, 4, 42, 20
FOOT = {2: np.array([900, 500, 200, 60.]), 3: np.array([60, 300, 900, 500.]), 9: np.array([150, 150, 700, 300.])}
fails = 0


def check(ok, what, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    if not ok and detail:
        print("        " + str(detail).replace("\n", "\n        ")[-1500:])
    fails += not ok


def wave(t, gains):
    return np.outer(-np.exp(-(t / 1.6) ** 2) + 0.35 * np.exp(-((t - 5.0) / 3.0) ** 2), gains)


def recording(seed=4, seconds=40):
    """(x: the recording, f: its high-pass band, slow: the slow wave, times, labels)."""
    rng = np.random.default_rng(seed)
    n = SR * seconds
    slow = np.round(300 * np.sin(2 * np.pi * 8 * np.arange(n) / SR)).astype(np.int64)[:, None] * np.ones((1, NCH), np.int64)
    hf = rng.normal(0, 12, (n, NCH))
    rows = []

    def place(t0, c):
        idx = np.arange(t0 - 40, t0 + 50)
        hf[idx] += rng.uniform(0.95, 1.05) * wave(idx - t0, FOOT[c])
        rows.append((t0, c))

    grid = list(range(2000, n - 2000, 320))
    small = set(grid[100::1200][:3])                          # three places for cluster 9
    for t0 in grid:
        if t0 in small:
            place(t0, 2); place(t0 + 12, 9)
            continue
        kind = rng.choice(["u2", "u3", "pair", "three"], p=[0.45, 0.30, 0.17, 0.08])
        if kind == "u2":
            place(t0, 2)
        elif kind == "u3":
            place(t0, 3)
        elif kind == "pair":
            place(t0, 2); place(t0 + 10, 3)
        else:
            place(t0, 2); place(t0 + 8, 3); place(t0 + 16, 2)
    f = np.round(hf).astype(np.int64)
    times = np.array([r[0] for r in rows], np.int64)
    lab = np.array([r[1] for r in rows], np.int64)
    return (slow + f).astype(np.int16), f.astype(np.int16), slow, times, lab


def count(n, times):
    cnt = np.zeros(n, np.int32)
    for t in times:
        cnt[t - PEAK:t - PEAK + NS] += 1
    return cnt


def run(d, x, f, times, lab, out, *flags, strip="-", clu=True):
    x.tofile(f"{d}/s.dat")
    times.astype(np.int64).tofile(f"{d}/s.res.1")
    np.stack([f[t - PEAK:t - PEAK + NS] for t in times]).astype(np.int16).tofile(f"{d}/s.spk.1")
    np.concatenate([[len(np.unique(lab))], lab]).astype(np.int32).tofile(f"{d}/s.clu.1")
    spec = f"{d}/s.res.1:{d}/s.spk.1:{(d + '/s.clu.1') if clu else '-'}:0,1,2,3:{NS}:{PEAK + 1}:-:{strip}"
    p = subprocess.run([sys.executable, PSS, "-n", str(NCH), "-s", str(SR), *flags, f"{d}/s.dat", f"{d}/{out}", spec],
                       capture_output=True, text=True)
    y = np.fromfile(f"{d}/{out}", np.int16).reshape(-1, NCH).astype(np.int64) if p.returncode == 0 else None
    return y, p.stdout + p.stderr


def rms(a):
    return float(np.sqrt((a.astype(np.float64) ** 2).mean())) if a.size else float("nan")


def added_up(y, f, times):
    """y with the stored windows of `times` subtracted one after the other."""
    z = y.copy()
    for t in times:
        z[t - PEAK:t - PEAK + NS] -= f[t - PEAK:t - PEAK + NS]
    return z


def main():
    import importlib.util
    if importlib.util.find_spec("scipy") is None:
        print("test_subtractspikes_overlap: SKIP (scipy not installed)")
        return 0
    x, f, slow, times, lab = recording()
    xi, fi, n = x.astype(np.int64), f.astype(np.int64), x.shape[0]
    cnt = count(n, times)
    U, two, three = cnt > 0, cnt == 2, cnt >= 3
    print(f"    {len(times)} rows (unit 2: {int((lab == 2).sum())}, unit 3: {int((lab == 3).sum())}, cluster 9: "
          f"{int((lab == 9).sum())}); samples in one window {int((cnt == 1).sum())}, in two {int(two.sum())}, in three {int(three.sum())}")
    with tempfile.TemporaryDirectory() as d:
        y, out = run(d, x, f, times, lab, "raw.dat", "--subtraction-mode", "raw")
        ok = y is not None
        check(ok and np.array_equal(y[U], slow[U]) and np.array_equal(y[~U], xi[~U]) and two.sum() > 1000 and three.sum() > 500,
              "raw mode: the band is gone from every window, sample for sample, also where two and where three windows "
              "overlap; the slow wave is left and nothing else is touched",
              f"band left: one window {rms((y - slow)[cnt == 1]) if ok else 0:.1f}, two {rms((y - slow)[two]) if ok else 0:.1f}, "
              f"three {rms((y - slow)[three]) if ok else 0:.1f}\n" + out[-600:])
        acc = added_up(xi, fi, times)
        left2, left3 = rms((acc - slow)[two]), rms((acc - slow)[three])
        check(left2 > 0.9 * rms(fi[two]) and left3 > 0.9 * rms(fi[three]) and np.array_equal(acc[cnt <= 1], y[cnt <= 1] if ok else acc[cnt <= 1]),
              f"NEGATIVE CONTROL: the stored windows added up leave the band in the shared samples (two windows: "
              f"{rms(fi[two]):.0f} -> {left2:.0f}; three: {rms(fi[three]):.0f} -> {left3:.0f}) and equal the output elsewhere")

        yn, outn = run(d, x, f, times, lab, "noclu.dat", "--subtraction-mode", "model", clu=False)
        check(yn is not None and ok and np.array_equal(yn, y) and np.array_equal(yn[U], slow[U]),
              "a group without a .clu: every spike's window, the same output", outn[-600:])
        yc, outc = run(d, x, f, times, lab, "chunks.dat", "--subtraction-mode", "raw", "--chunk-frames", "1777")
        cut = int(sum(two[b - 1] and two[b] for b in range(1777, n, 1777)))
        check(yc is not None and ok and np.array_equal(yc, y) and np.array_equal(yc[U], slow[U]) and cut > 5,
              f"chunks of 1777 samples ({cut} borders cut a sample two windows share): the same output", outc[-600:])

        # model mode: cluster 9 has three spikes, too few for a template
        ym, outm = run(d, x, f, times, lab, "model.dat", "--subtraction-mode", "model")
        y23, out23 = run(d, x, f, times, lab, "m23.dat", "--subtraction-mode", "model", strip="2,3")
        t9 = times[lab == 9]
        W9 = count(n, t9) > 0
        both = W9 & (count(n, times[lab == 2]) > 0)            # cluster 9's window and the unit-2 spike's before it
        okm = ym is not None and y23 is not None
        check(okm and "not modeled" in outm and np.array_equal(ym[W9], slow[W9]) and both.sum() > 50,
              f"model mode: the windows of a cluster too small to model are emptied, also the {int(both.sum())} samples a "
              "unit's window shares", outm[-900:])
        check(okm and np.array_equal(ym[~W9], y23[~W9]),
              "... and outside them the output is the one with that cluster not stripped: the units as before")
        accm = added_up(y23, fi, t9) if okm else None
        leftm = rms((accm - slow)[both]) if okm else 0.0
        check(okm and leftm > 3 * 12 and rms((ym - slow)[both]) == 0.0,
              f"NEGATIVE CONTROL: its stored windows added to the units' fits leave the band in the shared samples "
              f"({rms(fi[both]):.0f} -> {leftm:.0f}; the noise is 12), now 0")
    print("test_subtractspikes_overlap:", "PASS" if not fails else f"{fails} FAILED")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
