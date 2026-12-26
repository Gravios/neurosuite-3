#!/usr/bin/env python3
"""
process_subtractspikes: option edge cases (model mode).

  - --pair-fit with --pair-max-lag 1 runs (its self control has no lag of 2
    or more) and claims partners within 1 sample; NEGATIVE CONTROL: with no
    partners added it claims (almost) none.
  - a row listed twice (same time, same cluster) is subtracted once, in model
    and raw mode; NEGATIVE CONTROL: two clusters at the same time are both
    subtracted.
  - pair_thresholds: a host unit whose controls all failed the acceptance
    rules gets 0 (their false-positive rate is 0 at any threshold); a unit
    with controls gets their (1 - fpr) quantile, or their maximum when it has
    fewer than 1 / fpr spikes.
  - a cluster whose spikes are all collision-free gets their plain mean as
    its template (it was trimmed as if it had too few clean spikes);
    NEGATIVE CONTROL: a cluster below --min-clean-frac gets the trimmed mean.
  - impossible option combinations stop before the output is written;
    NEGATIVE CONTROL: the edge values that can run (lag 1, fpr just under 1) run.
  - --in-place writes the same output as a copy, from the input itself (no
    second recording on disk), and refuses an existing output;
    NEGATIVE CONTROL: without it the input is left as it was.
  - .pairs names each partner's electrode group by its number, also when a
    group without a .clu comes first; NEGATIVE CONTROL: that group has none.
"""
import os
import subprocess
import sys
import tempfile

import numpy as np
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import test_subtractspikes_pairfit as PF  # noqa: E402  (its synthetic recording)

SCRIPT = PF.SCRIPT
fails = 0


def check(ok, what):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    fails += not ok


def write_group(d, x, times, lab, tag="1"):
    times.astype(np.int64).tofile(f"{d}/s.res.{tag}")
    np.stack([x[r - PF.PEAK:r - PF.PEAK + PF.NS] for r in times]).tofile(f"{d}/s.spk.{tag}")
    np.concatenate([[lab.max() + 1], lab]).astype(np.int32).tofile(f"{d}/s.clu.{tag}")
    return f"{d}/s.res.{tag}:{d}/s.spk.{tag}:{d}/s.clu.{tag}:0,1,2,3:{PF.NS}:{PF.PEAK + 1}"


def run(d, out, specs, *flags):
    p = subprocess.run([sys.executable, SCRIPT, "-n", str(PF.NCH), "-s", str(PF.SR), *flags,
                        f"{d}/s.dat", f"{d}/{out}", *specs], capture_output=True, text=True)
    return p.returncode, p.stderr


def pairs_rows(path):
    if not os.path.exists(path):
        return None
    return [ln.rstrip("\n").split("\t") for ln in Path(path).read_text().splitlines(keepends=True) if not ln.startswith(("#", "group"))]


def load_script():
    from importlib.machinery import SourceFileLoader
    from importlib.util import module_from_spec, spec_from_loader
    loader = SourceFileLoader("process_subtractspikes", SCRIPT)
    mod = module_from_spec(spec_from_loader("process_subtractspikes", loader))
    loader.exec_module(mod)
    return mod


def main():
    import importlib.util
    if importlib.util.find_spec("scipy") is None:
        print("test_subtractspikes_options: SKIP (scipy not installed)")
        return 0
    with tempfile.TemporaryDirectory() as d:
        x, times, lab, host, plag, pcl = PF.recording(7, partner_lags=(-1, 2))
        x.tofile(f"{d}/s.dat")
        spec = write_group(d, x, times, lab)

        print("--pair-max-lag 1")
        rc, err = run(d, "l1.dat", [spec], "--pair-fit", "--pair-max-lag", "1")
        check(rc == 0, f"runs (exit {rc}{': ' + err.strip().splitlines()[-1] if rc else ''})")
        p1 = pairs_rows(f"{d}/l1.dat.pairs") or []
        check(len(p1) > 0 and all(abs(int(r[5])) <= 1 for r in p1),
              f"{len(p1)} partners claimed, all within 1 sample")
    with tempfile.TemporaryDirectory() as d:
        x, times, lab, *_ = PF.recording(8, partners=False)
        x.tofile(f"{d}/s.dat")
        spec = write_group(d, x, times, lab)
        rc, _ = run(d, "n1.dat", [spec], "--pair-fit", "--pair-max-lag", "1")
        n1 = pairs_rows(f"{d}/n1.dat.pairs") or []
        nu = int(np.sum(lab >= 2))
        check(rc == 0 and len(n1) <= 0.01 * nu,
              f"NEGATIVE CONTROL: no partners added -> {len(n1)} claims of {nu} unit spikes")

    print("duplicate rows")
    with tempfile.TemporaryDirectory() as d:
        x, times, lab, *_ = PF.recording(9, partners=False)
        x.tofile(f"{d}/s.dat")
        k = int(np.flatnonzero(lab == 2)[100])
        t2, l2 = np.insert(times, k + 1, times[k]), np.insert(lab, k + 1, 2)
        spec = write_group(d, x, t2, l2)
        w = slice(int(times[k]) - 15, int(times[k]) + 15)
        xs = x.astype(np.float64)
        for mode in ("model", "raw"):
            rc, err = run(d, f"dup_{mode}.dat", [spec], "--subtraction-mode", mode)
            y = np.fromfile(f"{d}/dup_{mode}.dat", np.int16).reshape(-1, PF.NCH).astype(np.float64)
            r = np.abs(y[w, 0]).max()
            check(rc == 0 and r < 0.15 * np.abs(xs[w, 0]).max() and "1 duplicate row" in err,
                  f"{mode}: the duplicated spike leaves {r:.0f} (spike {np.abs(xs[w, 0]).max():.0f}), logged")
        # NEGATIVE CONTROL: the second row at the same time belongs to another cluster
        x3 = x.copy()
        idx = np.arange(int(times[k]) - 40, int(times[k]) + 50)
        x3[idx] = np.round(x3[idx] + PF.wave(idx - times[k], PF.G[3])).astype(np.int16)
        x3.tofile(f"{d}/s.dat")
        spec = write_group(d, x3, t2, np.insert(lab, k + 1, 3))
        rc, err = run(d, "two.dat", [spec], "--subtraction-mode", "model")
        y = np.fromfile(f"{d}/two.dat", np.int16).reshape(-1, PF.NCH).astype(np.float64)
        r = np.abs(y[w]).max()
        check(rc == 0 and r < 0.15 * np.abs(x3[w].astype(np.float64)).max() and "duplicate" not in err,
              f"NEGATIVE CONTROL: units 2 and 3 on one sample are both subtracted (left {r:.0f})")

    print("pair thresholds")
    m = load_script()
    hosts = np.array([2] * 50 + [3] * 2000)
    dctrl = np.concatenate([np.full(50, -np.inf), np.linspace(0.0, 100.0, 2000)])
    thr = m.pair_thresholds(hosts, dctrl, 1e-3)
    check(thr[2] == 0.0, f"unit whose controls all failed the rules: threshold {thr[2]}")
    check(abs(thr[3] - np.quantile(dctrl[50:], 0.999)) < 1e-9,
          f"unit with 2,000 controls: their 0.999 quantile ({thr[3]:.2f})")
    thr = m.pair_thresholds(np.array([4] * 20), np.r_[np.full(10, -np.inf), np.arange(10.0)], 1e-3)
    check(thr[4] == 9.0, f"unit with 20 spikes: its largest control ({thr[4]})")

    print("template of a fully clean cluster")
    rng = np.random.default_rng(4)
    spk = (PF.wave(np.arange(PF.NS) - PF.PEAK, PF.G[2])[None] * rng.uniform(0.6, 1.4, (200, 1, 1))
           + rng.normal(0, 12, (200, PF.NS, PF.NCH))).astype(np.float32)
    tms = np.arange(200, dtype=np.int64) * 1000
    allclean = np.ones(200, bool)
    cmod = m.ClusterModel(2, spk, tms, PF.SR, False, 5, 50.0, allclean)
    check(np.allclose(cmod.template, spk.mean(0), atol=1e-3),
          f"all 200 spikes clean: template = their mean (max diff {np.abs(cmod.template - spk.mean(0)).max():.2f})")
    emod = m.ExponentialWaveformModel(2, spk, allclean, PF.PEAK, PF.SR)
    check(np.allclose(emod._mean_wf_flat, spk.mean(0).ravel(), atol=1e-3), "Layer 2: the same mean")
    few = np.zeros(200, bool); few[:20] = True
    cfew = m.ClusterModel(2, spk, tms, PF.SR, False, 5, 50.0, few)
    check(np.allclose(cfew.template, m.trimmed_mean_waveforms(spk), atol=1e-3)
          and not np.allclose(cfew.template, spk.mean(0), atol=1e-3),
          "NEGATIVE CONTROL: 20 of 200 clean (< 30 %): the trimmed mean of all")

    print("option checks")
    with tempfile.TemporaryDirectory() as d:
        x, times, lab, *_ = PF.recording(2, partners=False)
        x.tofile(f"{d}/s.dat")
        spec = write_group(d, x, times, lab)
        for flags in (["--subtraction-mode", "raw", "--pair-fit"], ["--subtraction-mode", "botm", "--cleaned-spk"],
                      ["--pair-fit", "--pair-max-lag", "0"], ["--pair-fit", "--pair-fpr", "2"],
                      ["--pair-fit", "--pair-fpr", "0"]):
            rc, err = run(d, "bad.dat", [spec], *flags)
            check(rc == 1 and not os.path.exists(f"{d}/bad.dat") and "copying" not in err,
                  f"{' '.join(flags)}: refused before copying ({err.strip().splitlines()[-1]})")
        rc, _ = run(d, "ok.dat", [spec], "--pair-fit", "--pair-max-lag", "1", "--pair-fpr", "0.999")
        check(rc == 0, "NEGATIVE CONTROL: --pair-max-lag 1 --pair-fpr 0.999 runs")

    print("--in-place")
    with tempfile.TemporaryDirectory() as d:
        x, times, lab, *_ = PF.recording(5)
        x.tofile(f"{d}/s.dat")
        spec = write_group(d, x, times, lab)
        rc, _ = run(d, "copy.dat", [spec])
        same = Path(f"{d}/s.dat").read_bytes() == x.tobytes()
        check(rc == 0 and same, "NEGATIVE CONTROL: without --in-place the input is unchanged")
        x.tofile(f"{d}/w.dat")
        p = subprocess.run([sys.executable, SCRIPT, "-n", str(PF.NCH), "-s", str(PF.SR), "--in-place",
                            f"{d}/w.dat", f"{d}/w2.dat", spec], capture_output=True, text=True)
        ok = (p.returncode == 0 and not os.path.exists(f"{d}/w.dat") and not os.path.exists(f"{d}/w2.dat.partial")
              and Path(f"{d}/w2.dat").read_bytes() == Path(f"{d}/copy.dat").read_bytes())
        check(ok, "--in-place: w.dat became w2.dat, byte for byte the copy's output, no .partial left")
        x.tofile(f"{d}/w.dat")
        p = subprocess.run([sys.executable, SCRIPT, "-n", str(PF.NCH), "--in-place",
                            f"{d}/w.dat", f"{d}/w2.dat", spec], capture_output=True, text=True)
        check(p.returncode == 1 and os.path.exists(f"{d}/w.dat") and "exists already" in p.stderr,
              "--in-place refuses an existing output and leaves the input")

    print(".pairs group numbers")
    with tempfile.TemporaryDirectory() as d:
        x, times, lab, *_ = PF.recording(1)
        x.tofile(f"{d}/s.dat")
        spec5 = write_group(d, x, times, lab, tag="5")
        times[:200].astype(np.int64).tofile(f"{d}/s.res.2")
        np.stack([x[r - PF.PEAK:r - PF.PEAK + PF.NS] for r in times[:200]]).tofile(f"{d}/s.spk.2")
        spec2 = f"{d}/s.res.2:{d}/s.spk.2:-:0,1,2,3:{PF.NS}:{PF.PEAK + 1}"
        rc, err = run(d, "g.dat", [spec2, spec5], "--pair-fit")
        rows = pairs_rows(f"{d}/g.dat.pairs") or []
        gs = sorted({r[0] for r in rows})
        check(rc == 0 and gs == ["5"], f"partners listed under group {gs} (group 5's .res is s.res.5)")
        check("2" not in gs, "NEGATIVE CONTROL: group 2 (no .clu) has no partners")

    print("test_subtractspikes_options: " + ("PASS" if fails == 0 else f"FAIL ({fails})"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
