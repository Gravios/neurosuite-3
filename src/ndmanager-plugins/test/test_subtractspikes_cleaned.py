#!/usr/bin/env python3
"""process_subtractspikes --cleaned-spk: collision-cleaned windows.

A synthetic 4-channel recording, two units with different footprints (1,200 spikes); 150 of
unit 2's spikes have a detected unit-3 spike 12-30 samples away (both are .res rows), and
three spikes form a cluster too small to model.

  1. The cleaned file is named X.spk.dc.N for X.spk.N (and X.spk.<method>_dc.N for
     X.spk.<method>.N), in the .spk's layout and row order.
  2. In the overlapping windows the cleaned record is close to the spike alone: its error
     against the clean waveform is < 40 % of the raw window's.
  3. NEGATIVE CONTROL: a window with no other spike in it is written unchanged.
  4. The small cluster's spikes are subtracted with their stored windows: zero there.
  5. NEGATIVE CONTROL: without --cleaned-spk no such file is written.
"""
import importlib.machinery
import importlib.util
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
    if importlib.util.find_spec("scipy") is None:
        print("SKIPPED: scipy not installed")
        return 0
    loader = importlib.machinery.SourceFileLoader("pss", SCRIPT)
    pss = importlib.util.module_from_spec(importlib.util.spec_from_loader("pss", loader))
    loader.exec_module(pss)
    check(pss.cleaned_spk_path("/a/s.spk.1") == "/a/s.spk.dc.1"
          and pss.cleaned_spk_path("/a/s.spk.standard.7") == "/a/s.spk.standard_dc.7"
          and pss.cleaned_spk_path("/a/s.spk.stderiv_C5.7.fc_x") == "/a/s.spk.stderiv_C5_dc.7.fc_x",
          "cleaned file names: X.spk.N -> X.spk.dc.N, X.spk.m.N[.stage] -> X.spk.m_dc.N[.stage]")
    check(pss.cleaned_spk_path("/a/waves.7") == "/a/waves.7.dc",
          "a .spk name without a spk token gets .dc appended (it raised ValueError)")

    rng = np.random.default_rng(4)
    n = SR * 20
    x = rng.normal(0, 12, (n, NCH))
    gA, gB = np.array([1400, 700, 200, 60.]), np.array([60, 300, 900, 500.])
    tA = np.sort(rng.choice(np.arange(500, n - 500, 400), 1000, replace=False))
    pairs = tA[::7][:150]
    tB = np.concatenate([pairs + rng.integers(12, 31, pairs.size) * rng.choice([-1, 1], pairs.size),
                         rng.choice(np.arange(700, n - 700, 400), 50, replace=False) + 200])
    others = np.sort(np.concatenate([tA, tB]))
    cand = np.arange(700, n - 700, 400)                                 # between tA's grid points
    near = np.abs(others[np.clip(np.searchsorted(others, cand), 0, others.size - 1)] - cand)
    near = np.minimum(near, np.abs(others[np.clip(np.searchsorted(others, cand) - 1, 0, others.size - 1)] - cand))
    tS = cand[near >= 2 * NS][[10, 400, 800]]                           # a cluster of 3, alone in its windows
    gS = np.array([300, 300, 900, 900.])
    clean_A = {}
    for t0 in tA:
        idx = np.arange(t0 - 40, t0 + 50); w = wave(idx - t0, gA); x[idx] += w
        clean_A[int(t0)] = w[40 - PEAK:40 - PEAK + NS]
    for t0 in tB:
        idx = np.arange(t0 - 40, t0 + 50); x[idx] += wave(idx - t0, gB)
    for t0 in tS:
        idx = np.arange(t0 - 40, t0 + 50); x[idx] += wave(idx - t0, gS)
    res = np.concatenate([tA, tB, tS]); clu = np.concatenate([np.full(tA.size, 2), np.full(tB.size, 3), np.full(3, 4)]).astype(np.int32)
    o = np.argsort(res, kind="stable"); res, clu = res[o], clu[o]
    xi = np.round(x).astype(np.int16)
    with tempfile.TemporaryDirectory() as d:
        xi.tofile(f"{d}/s.dat"); res.astype(np.int64).tofile(f"{d}/s.res.1")
        spk = np.stack([xi[r - PEAK:r - PEAK + NS] for r in res]); spk.tofile(f"{d}/s.spk.1")
        np.concatenate([[5], clu]).astype(np.int32).tofile(f"{d}/s.clu.1")
        spec = f"{d}/s.res.1:{d}/s.spk.1:{d}/s.clu.1:0,1,2,3:{NS}:{PEAK + 1}"
        base = [sys.executable, SCRIPT, "-n", str(NCH), "-s", str(SR), "--subtraction-mode", "model"]
        p = subprocess.run(base + ["--cleaned-spk", f"{d}/s.dat", f"{d}/o.dat", spec], capture_output=True, text=True)
        if p.returncode:
            print(p.stderr[-2000:])
        path = f"{d}/s.spk.dc.1"
        check(os.path.exists(path) and os.path.getsize(path) == spk.nbytes, "s.spk.dc.1 written, the .spk's size")
        C = np.fromfile(path, np.int16).reshape(spk.shape).astype(np.float64)
        R = spk.astype(np.float64)
        rowA = {int(t): i for i, t in enumerate(res) if clu[i] == 2}
        e_raw = np.sqrt(np.mean([((R[rowA[int(t)]] - clean_A[int(t)]) ** 2).mean() for t in pairs]))
        e_cln = np.sqrt(np.mean([((C[rowA[int(t)]] - clean_A[int(t)]) ** 2).mean() for t in pairs]))
        print(f"    overlapping windows, error against the spike alone: raw {e_raw:.1f}, cleaned {e_cln:.1f} (noise 12)")
        check(e_cln < 0.4 * e_raw, "the cleaned record is close to the spike alone (< 40 % of the raw error)")
        gap_l = np.diff(np.concatenate([[-10**9], res])); gap_r = np.diff(np.concatenate([res, [10**12]]))
        alone = np.flatnonzero((gap_l >= NS) & (gap_r >= NS))
        check(alone.size > 100 and np.array_equal(C[alone], R[alone]),
              f"NEGATIVE CONTROL: the {alone.size} windows with no other spike are unchanged")
        y = np.fromfile(f"{d}/o.dat", np.int16).reshape(-1, NCH)
        check(all(not y[t - PEAK:t - PEAK + NS].any() for t in tS),
              "the 3-spike cluster is subtracted with its stored windows (zero there)")
        check("too small to model" in p.stderr, "the log says so")
        os.remove(path)
        subprocess.run(base + [f"{d}/s.dat", f"{d}/o2.dat", spec], capture_output=True, text=True)
        check(not os.path.exists(path), "NEGATIVE CONTROL: without --cleaned-spk no cleaned file")
    print(f"test_subtractspikes_cleaned: {'PASS' if not fails else 'FAIL'}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
