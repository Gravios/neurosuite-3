#!/usr/bin/env python3
"""--strip-rest windows / stripRest: the spikes outside the strip set are taken out with their stored windows.

After the last cleaning round the recording is to hold no detected spike.  The units are subtracted with
their templates; a cluster that is no unit (0, 1, a reserved id) is a mixture and has none.  With
--strip-rest windows each such spike's window is set to the input minus its stored waveform.

The recording: a slow wave (the LFP) plus a high-pass band (noise 12 and the spikes), from which the stored
windows are cut, as ndm_extractspikes cuts them from the .fil.  Two units (clusters 2 and 3) and, outside
the strip set: cluster 1 (spikes of many shapes), cluster 0 (detections of noise), the reserved cluster
16777215 (a unit's spike with a second spike 5 to 15 samples later that has no row).  Some of those windows
overlap: two cluster-1 rows 10 samples apart, and a unit's row 12 samples after a reserved row.

  1. With the option, the band is gone from every such window, sample for sample -- also where two of them
     overlap and where a unit's window overlaps one -- and the slow wave is left.  The log counts them.
  2. Outside those windows the output is the one without the option: the units are subtracted as before.
  3. NEGATIVE CONTROL: without the option those spikes stay, sample for sample.
  4. NEGATIVE CONTROL: stripped as clusters (`all`, model mode) they are not removed: a mixture has no
     template.
  5. Windows that cross a chunk border, and the raw, knn and botm modes: the same result.
  6. A sort with no spike outside the strip set: the option changes nothing.
  7. ndm_stripdat: stripRest windows is passed on and recorded in the lineage; another value stops the step.
"""
import os
import shutil
import subprocess
import sys
import tempfile

import numpy as np
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.abspath(os.path.join(HERE, "..", "scripts"))
PSS = os.path.join(SCRIPTS, "process_subtractspikes")
SR, NCH, NS, PEAK = 32552, 4, 42, 20
RSV = 16777215
FOOT = {2: np.array([900, 500, 200, 60.]), 3: np.array([60, 300, 900, 500.]),
        "a": np.array([200, 900, 600, 100.]), "b": np.array([500, 100, 400, 800.]), "c": np.array([150, 150, 700, 300.])}
ENV = dict(os.environ, PATH=SCRIPTS + os.pathsep + os.environ.get("PATH", ""))
for k in ("NDM_NODE", "NDM_NODE_PARAMS", "NDM_UPSTREAM_PARAMS", "NDM_ROUND"):
    ENV.pop(k, None)
fails = 0


def check(ok, what, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    if not ok and detail:
        print("        " + str(detail).replace("\n", "\n        ")[-1500:])
    fails += not ok


def wave(t, gains):
    return np.outer(-np.exp(-(t / 1.6) ** 2) + 0.35 * np.exp(-((t - 5.0) / 3.0) ** 2), gains)


def recording(seed=3, seconds=40):
    """(x: the recording, f: its high-pass band, slow: the slow wave, times, labels), all int16 but the last two."""
    rng = np.random.default_rng(seed)
    n = SR * seconds
    slow = np.round(300 * np.sin(2 * np.pi * 8 * np.arange(n) / SR)).astype(np.int64)[:, None] * np.ones((1, NCH), np.int64)
    hf = rng.normal(0, 12, (n, NCH))
    rows = []

    def place(t0, gains, amp=1.0):
        idx = np.arange(t0 - 40, t0 + 50)
        hf[idx] += amp * wave(idx - t0, gains)

    for t0 in range(2000, n - 2000, 300):
        kind = rng.choice(["u2", "u3", "mua", "noise", "rsv", "mua2", "rsv_unit"], p=[0.30, 0.30, 0.14, 0.06, 0.08, 0.06, 0.06])
        if kind in ("u2", "u3"):
            c = int(kind[1])
            place(t0, FOOT[c], rng.uniform(0.95, 1.05)); rows.append((t0, c))
        elif kind == "mua":                                   # one of three shapes, at any size: no common template
            place(t0, FOOT[rng.choice(["a", "b", "c"])], rng.uniform(0.5, 1.5)); rows.append((t0, 1))
        elif kind == "noise":
            rows.append((t0, 0))
        elif kind == "rsv":                                   # a unit's spike and a second one that has no row
            place(t0, FOOT[int(rng.choice([2, 3]))], 1.0)
            place(t0 + int(rng.integers(5, 16)), FOOT[rng.choice(["a", "b", "c"])], rng.uniform(0.6, 1.2))
            rows.append((t0, RSV))
        elif kind == "mua2":                                  # two of them 10 samples apart, both rows
            place(t0, FOOT["a"], rng.uniform(0.5, 1.5)); place(t0 + 10, FOOT["b"], rng.uniform(0.5, 1.5))
            rows += [(t0, 1), (t0 + 10, 1)]
        else:                                                 # a reserved row and a unit's row 12 samples later
            place(t0, FOOT["c"], rng.uniform(0.8, 1.2)); place(t0 + 12, FOOT[2], rng.uniform(0.95, 1.05))
            rows += [(t0, RSV), (t0 + 12, 2)]
    f = np.round(hf).astype(np.int64)
    times = np.array([r[0] for r in rows], np.int64)
    lab = np.array([r[1] for r in rows], np.int64)
    return (slow + f).astype(np.int16), f.astype(np.int16), slow, times, lab


def covered(n, times):
    """(n,) bool: the samples inside the window of one of `times`; and (n,) how many windows hold each."""
    cnt = np.zeros(n, np.int32)
    for t in times:
        cnt[t - PEAK:t - PEAK + NS] += 1
    return cnt > 0, cnt


def run(d, x, f, times, lab, out, *flags, strip="-"):
    x.tofile(f"{d}/s.dat")
    times.astype(np.int64).tofile(f"{d}/s.res.1")
    np.stack([f[t - PEAK:t - PEAK + NS] for t in times]).astype(np.int16).tofile(f"{d}/s.spk.1")
    np.concatenate([[len(np.unique(lab))], lab]).astype(np.int32).tofile(f"{d}/s.clu.1")
    spec = f"{d}/s.res.1:{d}/s.spk.1:{d}/s.clu.1:0,1,2,3:{NS}:{PEAK + 1}:-:{strip}"
    p = subprocess.run([sys.executable, PSS, "-n", str(NCH), "-s", str(SR), *flags, f"{d}/s.dat", f"{d}/{out}", spec],
                       capture_output=True, text=True)
    y = np.fromfile(f"{d}/{out}", np.int16).reshape(-1, NCH).astype(np.int64) if p.returncode == 0 else None
    return y, p.stdout + p.stderr


def rms(a):
    return float(np.sqrt((a.astype(np.float64) ** 2).mean())) if a.size else float("nan")


def stripdat(d, params):
    Path(f"{d}/n11.params").write_text("program: ndm_stripdat\n" + "".join(f"{k}\t{v}\n" for k, v in params.items()))
    Path(f"{d}/n11.upstream").write_text("program: ndm_fiber-kit\nprofile\tcluster\nprofileFile\tfk-r2.yaml\n")
    env = dict(ENV, NDM_NODE="n11@r2", NDM_ROUND="2", NDM_NODE_PARAMS=f"{d}/n11.params", NDM_UPSTREAM_PARAMS=f"{d}/n11.upstream")
    if os.path.exists(f"{d}/s-es2.dat"):
        os.remove(f"{d}/s-es2.dat")
    r = subprocess.run(["bash", os.path.join(SCRIPTS, "ndm_stripdat"), "s-e"], cwd=d, capture_output=True, text=True, env=env)
    return r, r.stdout + r.stderr


def main():
    import importlib.util
    if importlib.util.find_spec("scipy") is None:
        print("test_subtractspikes_strip_rest: SKIP (scipy not installed)")
        return 0
    x, f, slow, times, lab = recording()
    xi, n = x.astype(np.int64), x.shape[0]
    rest = ~np.isin(lab, [2, 3])
    U, cnt_rest = covered(n, times[rest])                 # the samples in a window outside the strip set
    in_unit, _ = covered(n, times[~rest])
    shared_rest, shared_unit = cnt_rest > 1, U & in_unit
    n0, n1, nr = int((lab == 0).sum()), int((lab == 1).sum()), int((lab == RSV).sum())
    print(f"    {len(times)} rows: units {int((~rest).sum())}, cluster 0 {n0}, cluster 1 {n1}, reserved {nr}; samples two of "
          f"those windows share {int(shared_rest.sum())}, samples a unit's window shares {int(shared_unit.sum())}")
    model = ("--subtraction-mode", "model")
    with tempfile.TemporaryDirectory() as d:
        yw, outw = run(d, x, f, times, lab, "w.dat", *model, "--strip-rest", "windows")
        y0, out0 = run(d, x, f, times, lab, "0.dat", *model)
        ok = yw is not None and y0 is not None
        check(ok and np.array_equal(yw[U], slow[U]) and shared_rest.sum() > 0 and shared_unit.sum() > 0,
              "the band is gone from every window outside the strip set, sample for sample, also where two of them "
              "overlap and where a unit's window overlaps one; the slow wave is left", outw[-900:])
        check(ok and f"strip-rest: {n0 + n1 + nr} spike(s) outside the strip set (cluster 0: {n0}, cluster 1: {n1}, "
              f"reserved: {nr}, other clusters: 0)" in outw, "the log counts them by kind", outw[-900:])
        check(ok and np.array_equal(yw[~U], y0[~U]) and rms((y0 - slow)[in_unit & ~U]) < 0.2 * rms(f[in_unit & ~U]),
              "outside those windows the output is the one without the option: the units are subtracted as before "
              f"(band left in their windows {rms(f[in_unit & ~U]):.0f} -> {rms((y0 - slow)[in_unit & ~U]) if ok else 0:.0f})")
        alone = U & ~in_unit
        check(ok and np.array_equal(y0[alone], xi[alone]) and "strip-rest" not in out0 and "left in the recording" in out0,
              f"NEGATIVE CONTROL: without the option those spikes stay, sample for sample (band {rms(f[alone]):.0f})",
              out0[-600:])
        ya, outa = run(d, x, f, times, lab, "a.dat", *model, strip="all")
        left_all = rms((ya - slow)[alone]) if ya is not None else 0.0
        check(ya is not None and left_all > 3 * 12 and rms((yw - slow)[alone]) == 0.0,
              f"NEGATIVE CONTROL: stripped as clusters (`all`, model mode) they are not removed: band left "
              f"{rms(f[alone]):.0f} -> {left_all:.0f} (the noise is 12), with the option 0", outa[-600:])

        yc, outc = run(d, x, f, times, lab, "c.dat", *model, "--strip-rest", "windows", "--chunk-frames", "1777")
        borders = np.arange(1777, n, 1777)
        cut = int(sum(U[b - 1] and U[b] for b in borders))
        check(yc is not None and np.array_equal(yc, yw) and cut > 20,
              f"chunks of 1777 samples ({cut} borders cut such a window): the same output", outc[-600:])
        for mode in ("raw", "knn", "botm"):
            ym, outm = run(d, x, f, times, lab, "m.dat", "--subtraction-mode", mode, "--strip-rest", "windows")
            check(ym is not None and np.array_equal(ym[U], slow[U]), f"{mode} mode with the option: those windows are emptied too",
                  outm[-600:])

        u = ~rest                                             # a sort with units only: nothing outside the strip set
        y1, out1 = run(d, x, f, times[u], lab[u], "u1.dat", *model, "--strip-rest", "windows")
        y2, _ = run(d, x, f, times[u], lab[u], "u2.dat", *model)
        check(y1 is not None and np.array_equal(y1, y2) and "strip-rest: no spike outside the strip set" in out1,
              "a sort with no spike outside the strip set: the option changes nothing, and says so", out1[-600:])
        y3, out3 = run(d, x, f, times, lab, "a2.dat", *model, "--strip-rest", "windows", strip="all")
        check(y3 is not None and np.array_equal(y3, ya), "strip `all`: every cluster is stripped, the option has nothing to take")

        # ndm_stripdat, as a pipeline step on a signal base
        if importlib.util.find_spec("yaml") is None:
            print("    ndm_stripdat: SKIP (PyYAML not installed)")
        else:
            Path(f"{d}/s.yaml").write_text("acquisitionSystem: {nChannels: 4, samplingRate: 32552, nBits: 16}\nspikeDetection:\n"
                                           "  channelGroups:\n    - channels: [0, 1, 2, 3]\n      nSamples: 42\n"
                                           "      peakSampleIndex: 21\n")
            x.tofile(f"{d}/s.dat")
            shutil.copyfile(f"{d}/s.dat", f"{d}/s-e.dat")
            for a in (["record", "s-e", "--parent", "s", "--step", "ndm_extractemg", "--code", "e", "--", "cp", "s.dat", "s-e.dat"],
                      ["ensure-yaml", "s-e"]):
                subprocess.run([sys.executable, os.path.join(SCRIPTS, "ndm_lineage"), *a], cwd=d, capture_output=True, env=ENV)
            times.astype(np.int64).tofile(f"{d}/s-e.res.stderiv.1")
            np.stack([f[t - PEAK:t - PEAK + NS] for t in times]).astype(np.int16).tofile(f"{d}/s-e.spk.standard.1")
            np.r_[len(np.unique(lab)), lab].astype(np.int32).tofile(f"{d}/s-e.clu.stderiv.1.r1")
            Path(f"{d}/fk-r2.yaml").write_text("pipeline:\n  - {stage: fiber-cluster, name: cluster, out: fc_cluster}\n")
            base = dict(method="stderiv", subtractionMode="model", inPlace="no", overwrite="true", naming="lineage",
                        autoStrip="false", cluStage="r1", round="2")

            def out_dat(r):
                return np.fromfile(f"{d}/s-es2.dat", np.int16).reshape(-1, NCH).astype(np.int64) if r.returncode == 0 else None

            r, out = stripdat(d, dict(base, stripRest="windows"))
            y = out_dat(r)
            lin = Path(f"{d}/s.lineage").read_text() if os.path.exists(f"{d}/s.lineage") else ""
            check(y is not None and np.array_equal(y, yw) and "(stripRest: windows)" in out and "stripRest: windows" in lin
                  and "- --strip-rest" in lin,
                  "ndm_stripdat stripRest windows: the output of the option, said in the log and recorded in the lineage",
                  out[-900:] + "\n" + lin[-400:])
            r, out = stripdat(d, base)
            y = out_dat(r)
            check(y is not None and np.array_equal(y, y0) and "stripRest" not in out,
                  "NEGATIVE CONTROL: ndm_stripdat without it: those spikes stay", out[-600:])
            r, out = stripdat(d, dict(base, stripRest="yes"))
            check(r.returncode != 0 and "stripRest must be 'no' or 'windows'" in out and not os.path.exists(f"{d}/s-es2.dat"),
                  "NEGATIVE CONTROL: another value stops the step before it writes", out[-400:])
    print("test_subtractspikes_strip_rest:", "PASS" if not fails else f"{fails} FAILED")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
