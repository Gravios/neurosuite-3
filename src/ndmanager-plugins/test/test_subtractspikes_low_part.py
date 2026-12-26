#!/usr/bin/env python3
"""--low-part / lowPart: the part of a spike that its high-passed .spk waveform does not hold is subtracted too.

A recording of two units with a slow wave after the spike, on a background with a 1/f spectrum, theta
and gamma, theta-locked firing, and .spk waveforms cut from its high-passed copy.  The spikes put in are
known, so what a subtraction leaves of them, and what it takes of the background, is measured.

  1. The operator: a spike inside its window comes out whole, a constant offset not at all.
  2. Under 200 Hz the option leaves less than a quarter of the spikes' power; CONTROL: without it, over 70 %.
     Outside the windows the recording is the input, sample for sample.
  3. The output does not depend on the chunks, on --in-place or on --sub-record, whose record holds.
  4. A cluster that is not stripped keeps its spikes whole.
  5. --strip-rest windows: a stored window that overlaps does not put the low part back.
  6. OUTPUT.low: the bands and the units; what is left is small against the low part.
  7. Refused without knn mode or a sampling rate; too short a recording stops before anything is written.
  8. --pair-fit: a partner without a row loses its low part too; CONTROL: without the option it stays.
  9. ndm_stripdat: lowPart yes is passed on, said and recorded; another value, or another mode, stops it.
"""
import importlib.machinery
import importlib.util
import io
import os
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.abspath(os.path.join(HERE, "..", "scripts"))
PSS = os.path.join(SCRIPTS, "process_subtractspikes")
SR, NCH, NS, PEAK = 20000, 4, 32, 14
FOOT = {2: np.array([900, 560, 240, 90.0]), 3: np.array([80, 260, 520, 800.0]), 1: np.array([300, 700, 500, 200.0])}
ENV = dict(os.environ, PATH=SCRIPTS + os.pathsep + os.environ.get("PATH", ""))
for k_ in ("NDM_NODE", "NDM_NODE_PARAMS", "NDM_UPSTREAM_PARAMS", "NDM_ROUND"):
    ENV.pop(k_, None)
fails = 0


def check(ok, what, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what + ("" if ok else f"\n        {str(detail)[-1200:]}"))
    fails += not ok


def module():
    loader = importlib.machinery.SourceFileLoader("pss", PSS)
    m = importlib.util.module_from_spec(importlib.util.spec_from_loader("pss", loader))
    sys.modules["pss"] = m
    loader.exec_module(m)
    return m


def wave(gains):
    """From 15 samples before the trough to 45 after it: the spike and a slow wave that ends in the window."""
    k = np.arange(-15, 46)
    slow = np.where(k > 0, np.sin(np.pi * np.clip(k, 0, 45) / 45) ** 2, 0)
    return np.outer(-np.exp(-(k / 2.2) ** 2) + 0.38 * slow, gains)


def bandpass(x, lo, hi):
    """The part of x between two frequencies (no phase shift)."""
    F = np.fft.rfft(x, axis=0)
    f = np.fft.rfftfreq(len(x), 1 / SR)
    F[(f < lo) | (f >= hi)] = 0
    return np.fft.irfft(F, len(x), axis=0)


def recording(seconds=60, hidden=0, seed=5):
    """(x int16, .fil int16, the spikes {cluster: (n, NCH)}, times, labels).  `hidden`: every so many
    spikes of cluster 2 one of cluster 3 lies 3 samples later and has no row (its part: key 'hidden')."""
    rng = np.random.default_rng(seed)
    n = SR * seconds
    f = np.fft.rfftfreq(n, 1 / SR)
    low = np.fft.irfft(np.fft.rfft(rng.normal(size=n)) / np.maximum(f, 1.0) ** 1.0 * (f < 2000), n)
    theta = np.sin(2 * np.pi * 8 * np.arange(n) / SR + 0.3 * np.sin(2 * np.pi * 0.2 * np.arange(n) / SR))
    gamma = bandpass(rng.normal(size=n), 40, 80)
    lfp = 500 * low / low.std() + 600 * theta + 150 * gamma / gamma.std()
    x = lfp[:, None] * np.array([1.0, 0.95, 0.9, 0.85]) + rng.normal(0, 15, (n, NCH))
    S = {c: np.zeros((n, NCH)) for c in (1, 2, 3, "hidden")}
    t, lab, n2 = [], [], 0
    at = 1000
    while at < n - 1000:
        if rng.random() < 0.55 + 0.4 * theta[at]:            # locked to theta
            c = int(rng.choice([1, 2, 3], p=[0.1, 0.45, 0.45]))
            S[c][at - 15:at + 46] += rng.normal(1, 0.05) * wave(FOOT[c])
            t.append(at)
            lab.append(c)
            n2 += c == 2
            if hidden and c == 2 and n2 % hidden == 0:
                S["hidden"][at - 12:at + 49] += wave(FOOT[3])
        at += int(rng.integers(20, 420))
    x = np.round(x + sum(S.values())).astype(np.int16)
    fil = np.round(bandpass(x.astype(np.float64), 400, SR)).astype(np.int16)
    return x, fil, S, np.array(t, np.int64), np.array(lab, np.int64)


def write(d, x, fil, t, lab, base="s", spk="spk.1", clu="clu.1", res="res.1"):
    x.tofile(f"{d}/{base}.dat")
    t.astype("<i8").tofile(f"{d}/{base}.{res}")
    np.stack([fil[a - PEAK:a - PEAK + NS] for a in t]).tofile(f"{d}/{base}.{spk}")
    np.r_[len(np.unique(lab)), lab].astype("<i4").tofile(f"{d}/{base}.{clu}")


def run(d, *flags, strip="-", inp="s.dat", out="o.dat", mode="knn", rate=True):
    spec = f"{d}/s.res.1:{d}/s.spk.1:{d}/s.clu.1:0,1,2,3:{NS}:{PEAK + 1}:-:{strip}"
    r = subprocess.run([sys.executable, PSS, "-n", str(NCH), *(["-s", str(SR)] if rate else []), "--subtraction-mode", mode,
                        *flags, f"{d}/{inp}", f"{d}/{out}", spec], capture_output=True, text=True)
    return r, np.fromfile(f"{d}/{out}", np.int16).reshape(-1, NCH).astype(np.int64) if r.returncode == 0 else None


def left(y, x, S, clusters, hi=200):
    """The power under `hi` Hz of the error against the recording without these spikes, as a share of theirs."""
    s = sum(S[c] for c in clusters)
    return float((bandpass(y - (x - s), 1, hi) ** 2).sum() / (bandpass(s, 1, hi) ** 2).sum())


def main():
    m = module()
    print("1. the operator")
    rng = np.random.default_rng(0)
    rec = np.cumsum(rng.normal(0, 5, (20 * SR, 1)), 0)
    rec -= np.linspace(0, 1, len(rec))[:, None] * rec[-1]
    f, P, nfft = m.spectrum(rec, [0], SR)
    M = m.spike_operator(P, nfft, 20, 50, 200)
    w = np.zeros(470)
    w[200:270] = rng.normal(0, 100, 70)
    check(np.allclose(M @ w, w[200:270], atol=0.1), "a spike inside the window comes out whole", np.abs(M @ w - w[200:270]).max())
    check(np.abs(M @ np.full(470, 1000.0)).max() < 5, "an offset of 1000 not at all", np.abs(M @ np.full(470, 1000.0)).max())
    check(np.isclose(P[1:].sum(), np.median([rec[a:a + nfft].var() for a in range(0, len(rec) - nfft, nfft)]), rtol=0.8),
          "(the spectrum adds up to the variance of a piece)", (P.sum(), rec.var()))

    with tempfile.TemporaryDirectory() as d:
        x, fil, S, t, lab = recording()
        write(d, x, fil, t, lab)
        units = (2, 3)
        print("2. what stays of the spikes")
        r0, y0 = run(d)
        r1, y1 = run(d, "--low-part")
        check(r0.returncode == 0 and r1.returncode == 0, "(both run)", r0.stderr[-500:] + r1.stderr[-900:])
        e0, e1 = left(y0, x, S, units), left(y1, x, S, units)
        check(e1 < 0.25, "with the option under a quarter of their power below 200 Hz", f"{e1:.3f}")
        check(e0 > 0.70, "CONTROL: without it over 70 %", f"{e0:.3f}")
        print(f"        ({100 * e1:.1f} % against {100 * e0:.1f} %)")
        before, after = 20, 50
        inside = np.zeros(len(x), bool)
        for a in t[lab != 1]:
            inside[a - before:a + after] = True
        check(np.array_equal(y1[~inside], x[~inside]), "outside the windows of the stripped spikes: the input")
        check(not np.array_equal(y1, y0) and not os.path.exists(f"{d}/o.dat.pairs"), "(the option changes the output)")

        print("3. chunks, in place, the record")
        r, y = run(d, "--low-part", "--chunk-frames", "777", out="c.dat")
        check(y is not None and np.array_equal(y, y1), "chunks of 777 samples: the same output", r.stderr[-500:])
        x.tofile(f"{d}/ip.dat")
        r, y = run(d, "--low-part", "--in-place", inp="ip.dat", out="ip-s1.dat")
        check(y is not None and np.array_equal(y, y1) and not os.path.exists(f"{d}/ip.dat")
              and os.path.exists(f"{d}/ip-s1.dat.low"), "in place: the same output", r.stderr[-500:])
        r, y = run(d, "--low-part", "--sub-record", "--chunk-frames", "5000", out="rec.dat")
        check(y is not None and np.array_equal(y, y1), "with --sub-record: the same output, and the run's own check of it", r.stderr[-700:])
        if y is not None:
            sys.path.insert(0, SCRIPTS)
            import ndm_subrecord as R
            check(R.check_files(f"{d}/s.dat", f"{d}/rec.dat", [R.SubRecord(f"{d}/rec.sub.1")], NCH)[0] == 0,
                  "the record accounts for every sample")

        print("4. a cluster that is not stripped")
        r, y = run(d, "--low-part", strip="2")
        only3 = np.zeros(len(x), bool)
        for a in t[lab == 2]:
            only3[a - before:a + after] = True
        check(y is not None and np.array_equal(y[~only3], x[~only3]) and left(y, x, S, (2,)) < 0.3,
              "only cluster 2 leaves the recording", r.stderr[-500:])

        print("5. stored windows")
        _, w0 = run(d, "--strip-rest", "windows")
        _, w1 = run(d, "--strip-rest", "windows", "--low-part")
        check(np.abs((w1 - w0) - (y1 - y0)).max() <= 2, "the low part comes out the same beside them",
              np.abs((w1 - w0) - (y1 - y0)).max())
        check(np.abs(w0 - y0).max() > 100, "(CONTROL: they do change the recording)")

        print("6. the table")
        rows = [ln.split("\t") for ln in Path(f"{d}/c.dat.low").read_text(encoding="utf-8").splitlines()]
        bands = [r_ for r_ in rows if r_[0] == "#band" and r_[1] == "1"]
        body = {r_[1]: r_ for r_ in rows if r_[0] == "1"}
        check(len(bands) == 5 and set(body) == {"2", "3"}, "five bands and the two stripped units", rows)
        ok = [int(b[8]) >= 30 and float(b[6]) < 2 * float(b[7]) + 0.05 * float(b[5]) for b in body.values()]
        check(all(ok), "what is left on spikes no template was made from is what averaging alone leaves", body)
        # the same measured on the recording that was stripped without the option
        lp = m.load_group(f"{d}/s.res.1", f"{d}/s.spk.1", f"{d}/s.clu.1", [0, 1, 2, 3], NS, PEAK, SR, False, 5, 0, 2, 50.0, 0.3)
        m.attach_knn(lp, f"{d}/s.clu.1", 100, "atom")
        lp.plan = m.plan_model_fits(lp, log=io.StringIO())
        low = m.LowPart(lp, x, SR)
        was = {c: m.low_left(low, y0, t[m.low_report_rows(low, int(c))], int(body[c][3])) for c in body}
        check(all(was[c] > 0.8 * float(body[c][5]) for c in body), "CONTROL: without the option that measure finds the low part", (was, body))
        true = {str(c): np.abs(wave(FOOT[c])).max() for c in units}
        check(all(abs(float(body[c][4]) / true[c] - 1) < 0.1 for c in body), "the peak of the whole spike", (body, true))

        print("7. refused")
        os.remove(f"{d}/o.dat")
        r, _ = run(d, "--low-part", mode="model")
        check(r.returncode != 0 and "needs --subtraction-mode knn" in r.stderr and not os.path.exists(f"{d}/o.dat"), "in model mode", r.stderr)
        r, _ = run(d, "--low-part", rate=False)
        check(r.returncode != 0 and "sampling rate" in r.stderr and not os.path.exists(f"{d}/o.dat"), "without a sampling rate", r.stderr)
        write(d, x[:900], fil, np.arange(100, 800, 25), np.full(28, 2))
        r, _ = run(d, "--low-part", "--in-place")
        check(r.returncode != 0 and "too short" in r.stderr and os.path.exists(f"{d}/s.dat"), "too short a recording, and it is still there", r.stderr[-400:])

        print("8. a partner without a row")
        x, fil, S, t, lab = recording(hidden=6)
        write(d, x, fil, t, lab)
        flags = ("--pair-fit", "--pair-max-lag", "4", "--pair-fpr", "0.01")
        r, y0 = run(d, *flags)
        r, y1 = run(d, *flags, "--low-part")
        at = [int(ln.split("\t")[2]) for ln in Path(f"{d}/o.dat.pairs").read_text(encoding="utf-8").splitlines() if ln[:1].isdigit()]
        truth = x - S[2] - S[3] - S["hidden"]
        far = np.array(at)[:, None] + np.arange(20, 45)      # the slow wave, past the .spk window
        e = [np.abs((y - truth)[far][:, :, 3].mean()) for y in (y0, y1)]
        check(len(at) > 60 and e[1] < 0.2 * e[0], "found partners lose their slow wave", (len(at), e))
        check(e[0] > 0.15 * FOOT[3][3], "CONTROL: without the option it stays", e)

        print("9. ndm_stripdat")
        if importlib.util.find_spec("yaml") is None:
            print("    SKIP (PyYAML not installed)")
        else:
            plugin(d, x, fil, t, lab)
    print("test_subtractspikes_low_part:", "PASS" if not fails else f"{fails} FAILED")
    return 1 if fails else 0


def plugin(d, x, fil, t, lab):
    import yaml
    write(d, x, fil, t, lab, base="p-e")
    x.tofile(f"{d}/p.dat")
    params = dict(subtractionMode="knn", inPlace="no", overwrite="true", autoStrip="false", round="1")

    def step(**more):
        block = [{"name": k, "value": v, "status": "Optional"} for k, v in dict(params, **more).items()]
        Path(f"{d}/p.yaml").write_text(yaml.safe_dump({
            "acquisitionSystem": {"nChannels": NCH, "samplingRate": SR, "nBits": 16},
            "spikeDetection": {"channelGroups": [{"channels": [0, 1, 2, 3], "nSamples": NS, "peakSampleIndex": PEAK + 1}]},
            "programs": [{"name": "ndm_stripdat", "parameters": block}]}), encoding="utf-8")
        for a in (["record", "p-e", "--parent", "p", "--step", "ndm_extractemg", "--code", "e", "--", "cp", "p.dat", "p-e.dat"],
                  ["ensure-yaml", "p-e"]):
            subprocess.run([sys.executable, os.path.join(SCRIPTS, "ndm_lineage"), *a], cwd=d, capture_output=True, env=ENV)
        for f in ("p-es1.dat", "p-es1.dat.low"):
            Path(f"{d}/{f}").unlink(missing_ok=True)
        r = subprocess.run(["bash", os.path.join(SCRIPTS, "ndm_stripdat"), "p-e"], cwd=d, capture_output=True, text=True, env=ENV)
        y = np.fromfile(f"{d}/p-es1.dat", np.int16).reshape(-1, NCH).astype(np.int64) if r.returncode == 0 else None
        return r, r.stdout + r.stderr, y

    write(d, x, fil, t, lab)
    _, plain = run(d)
    _, low = run(d, "--low-part")
    r, out, y = step(lowPart="yes")
    lin = Path(f"{d}/p.lineage").read_text(encoding="utf-8") if os.path.exists(f"{d}/p.lineage") else ""
    check(y is not None and np.array_equal(y, low) and not np.array_equal(y, plain) and "(lowPart: yes)" in out
          and "lowPart" in lin and "--low-part" in lin and os.path.exists(f"{d}/p-es1.dat.low"),
          "lowPart yes: the option's output, said in the log and recorded in the lineage", out[-900:] + lin[-600:])
    r, out, y = step()
    check(y is not None and "lowPart" not in out and not os.path.exists(f"{d}/p-es1.dat.low"), "CONTROL: without it, as before", out[-600:])
    r, out, y = step(lowPart="on")
    check(r.returncode != 0 and "lowPart must be 'yes' or 'no'" in out and y is None, "another value stops the step", out[-400:])
    r, out, y = step(lowPart="yes", subtractionMode="raw")
    check(r.returncode != 0 and "lowPart=yes needs subtractionMode=knn" in out and y is None, "so does another mode", out[-400:])


if __name__ == "__main__":
    sys.exit(main())
