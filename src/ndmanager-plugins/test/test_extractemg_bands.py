#!/usr/bin/env python3
"""process_extractemg, bands method: the EMG is removed where and when it is, and nothing else.

The EMG is a distant source: one loading over the probe (the channels' gains), in bursts.  Other
signal has that loading too (the reference, the far field), so a spatial filter alone takes it out
with the EMG.  The bands method takes the loading from the bursts, estimates the flat source per
frequency band, and subtracts it by a gain that follows the EMG envelope.

A synthetic recording, 8 channels at 20 kHz, 60 s:
  theta      8 Hz, loading 0.6 .. 1.4 across the channels (structured LFP)
  background 1-600 Hz, 1/f, the SAME loading as the EMG (what a re-reference removes)
  local      1/f noise per channel, and white noise SD 20
  EMG        30-1000 Hz, 1.5 s bursts every 6 s, loading 1 +- 0.05
  spikes     three units at 10 Hz on 2-3 channels (peaks 250-400)
A  that recording:
   - the loading is found (cos > 0.999 with the true one), the group is cleaned;
   - outside the bursts under 0.5 % of the channel power is removed, and under 0.1 % below 30 Hz;
   - in the bursts, 100-1000 Hz: the error against the recording without the EMG is under a quarter
     of the EMG's power, and the 200-600 Hz power is within 0.7-1.3 of the true one (over 3 raw);
   - raw = cleaned + loading x the .emg trace, within 2 counts;
   - the burst intervals hold over 90 % of the bursts and under 5 % of the rest;
   - the .flat.emg trace follows the true flat signal (r > 0.8; 8 channels' local noise is in it);
   - spikes: under 5 % of a unit's peak is subtracted outside the bursts, under 15 % inside (a
     spike on 2-3 of 8 channels weighs about a fifth of its peak in a sum over them; with gain 1
     at all times that would be subtracted everywhere);
   - the outputs do not depend on -k or on the number of threads;
   - the segments the filters run on join without a seam: the recording without its first 10000
     samples (so the segments fall elsewhere) gives the same .emg and .flat.emg traces within 10
     counts after its first second (without the filters' margins: hundreds);
   - --gain wiener has no more error in the bursts than the default.
   NEGATIVE CONTROL: --gain full (the whole flat component, as a re-reference) removes over 5 %
   of the channel power below 30 Hz outside the bursts, and over 10 % of a unit's peak there.
B  EMG gains falling from 1 to 0.05 across the channels: not flat, so nothing is removed (the
   cleaned recording is the raw one).  NEGATIVE CONTROL: --min-flatness 0 removes it.
C  the EMG at all times, no bursts: nothing is removed.

Uses numpy only.  The binary is taken from $PROCESS_EXTRACTEMG_BIN, else PATH; when absent the
test says SKIPPED and exits 0.  Exits nonzero on failure.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile

import numpy as np

BIN = os.environ.get("PROCESS_EXTRACTEMG_BIN") or shutil.which("process_extractemg")
FS, NCH, SECONDS, NOISE = 20000, 8, 60, 20.0
N = FS * SECONDS
UNITS = [np.array([0, 0, 300, 400, 0, 0, 0, 0.]),
         np.array([0, 0, 0, 0, 0, 250, 80, 0.]),
         np.array([300, 350, 150, 0, 0, 0, 0, 0.])]

fails = 0


def check(name, ok, detail=""):
    global fails
    print(f"  [{'PASS' if ok else 'FAIL'}] {name}{'' if ok else ': ' + detail}")
    if not ok:
        fails += 1


def band(x, lo, hi):
    """x (n or n x ch) restricted to lo..hi Hz by an FFT mask (zero-phase)."""
    f = np.fft.rfftfreq(x.shape[0], 1.0 / FS)
    X = np.fft.rfft(x, axis=0)
    X[(f < lo) | (f > hi)] = 0
    return np.fft.irfft(X, n=x.shape[0], axis=0)


def pink(rng, shape, lo, hi, sd):
    """Noise of 1/f power between lo and hi Hz, SD sd."""
    x = rng.standard_normal(shape)
    f = np.fft.rfftfreq(x.shape[0], 1.0 / FS)
    g = np.where((f >= lo) & (f <= hi), 1.0 / np.sqrt(np.maximum(f, lo)), 0.0)
    X = np.fft.rfft(x, axis=0) * (g if x.ndim == 1 else g[:, None])
    y = np.fft.irfft(X, n=x.shape[0], axis=0)
    return y * (sd / y.std())


def make(path, emg_gain, bursts=True):
    rng = np.random.default_rng(5)
    t = np.arange(N) / FS
    theta = np.outer(300.0 * np.sin(2 * np.pi * 8 * t), np.linspace(0.6, 1.4, NCH))
    background = pink(rng, N, 1, 600, 80.0)
    local = pink(rng, (N, NCH), 1, 600, 60.0) + NOISE * rng.standard_normal((N, NCH))
    emg = band(rng.standard_normal(N), 30, 1000)
    emg *= 150.0 / emg.std()
    gate = np.zeros(N, bool)
    for s in range(3, SECONDS - 3, 6):
        gate[s * FS:int((s + 1.5) * FS)] = True
    if bursts:
        emg[~gate] = 0.0
    ws = np.arange(32) / FS
    w = -np.exp(-((ws - 0.0004) / 0.00015) ** 2) + 0.35 * np.exp(-((ws - 0.0009) / 0.0003) ** 2)
    spk = np.zeros((N, NCH))
    times = []
    for load in UNITS:
        tt = np.sort(rng.choice(np.arange(100, N - 100), 10 * SECONDS, replace=False))
        for t0 in tt:
            spk[t0:t0 + 32] += np.outer(w, load)
        times.append(tt + int(np.argmin(w)))
    gain = emg_gain / emg_gain.mean()
    without = theta + np.outer(background, gain) + local + spk
    x = without + np.outer(emg, gain)
    np.clip(np.round(x), -32768, 32767).astype(np.int16).tofile(path + ".dat")
    return dict(without=without, emg=emg, background=background, gain=gain, gate=gate, times=times)


def run(base, *extra, env=None):
    for f in os.listdir(os.path.dirname(base)):
        if f.startswith(os.path.basename(base) + ".") and not f.endswith(".dat") or f.endswith("-emgclean.dat"):
            os.remove(os.path.join(os.path.dirname(base), f))
    cmd = [BIN, "-n", str(NCH), "-s", str(FS), "-c", ",".join(map(str, range(NCH))), "-i", "0",
           "--no-waveforms", *extra, base]
    p = subprocess.run(cmd, capture_output=True, text=True, env=env)
    if p.returncode != 0:
        print(p.stdout + p.stderr)
        raise SystemExit("process_extractemg failed: " + " ".join(cmd))
    out = {"stderr": p.stderr}
    for key, name in (("clean", "-emgclean.dat"), ("emg", ".emg.0"), ("flat", ".flat.emg.0"),
                      ("env", ".env.emg.0"), ("bst", ".bst.emg.0"), ("meta", ".emg.meta.yaml")):
        with open(base + name, "rb") as f:
            out[key] = f.read()
    return out


def field(meta, name):
    m = re.search(r"^\s*" + name + r": (.*)$", meta, re.M)
    return m.group(1).strip() if m else None


def measure(base, out, truth):
    """The numbers of recording A's checks for one run."""
    raw = np.fromfile(base + ".dat", np.int16).reshape(-1, NCH).astype(float)
    clean = np.frombuffer(out["clean"], np.int16).reshape(-1, NCH).astype(float)
    gate = truth["gate"]
    guard = np.convolve(gate.astype(float), np.ones(int(0.4 * FS)), "same") > 0     # the bursts and 0.2 s around
    quiet, removed = ~guard, raw - clean
    m = {}
    m["quiet_removed"] = (removed[quiet] ** 2).mean() / (raw[quiet] ** 2).mean()
    m["quiet_removed_low"] = (band(removed, 0, 30)[quiet] ** 2).mean() / (band(raw, 0, 30)[quiet] ** 2).mean()
    emg_x = np.outer(truth["emg"], truth["gain"])
    m["burst_error"] = ((band(clean - truth["without"], 100, 1000)[gate] ** 2).mean()
                        / (band(emg_x, 100, 1000)[gate] ** 2).mean())
    true_power = (band(truth["without"], 200, 600)[gate] ** 2).mean()
    m["burst_power"] = (band(clean, 200, 600)[gate] ** 2).mean() / true_power
    m["burst_power_raw"] = (band(raw, 200, 600)[gate] ** 2).mean() / true_power
    return m, raw, clean


def main():
    if not BIN or not os.path.exists(BIN):
        print("SKIPPED: process_extractemg not found")
        return 0
    rng = np.random.default_rng(3)
    with tempfile.TemporaryDirectory() as d:
        a = os.path.join(d, "a")
        truth = make(a, 1.0 + 0.05 * rng.standard_normal(NCH))
        out = run(a)
        meta = out["meta"].decode()
        loading = np.array([float(v) for v in field(meta, "loading").strip("[]").split(",")])
        cos = float(loading @ truth["gain"] / np.linalg.norm(loading) / np.linalg.norm(truth["gain"]))
        check("A: the loading is found (cos > 0.999) and the group is cleaned",
              cos > 0.999 and field(meta, "removed") == "true" and field(meta, "method") == "bands",
              f"cos {cos:.5f}, removed {field(meta, 'removed')}")
        m, raw, clean = measure(a, out, truth)
        print(f"  A: outside the bursts {100 * m['quiet_removed']:.3f} % of the power removed "
              f"({100 * m['quiet_removed_low']:.4f} % below 30 Hz); in the bursts error / EMG "
              f"{m['burst_error']:.3f}, 200-600 Hz power / true {m['burst_power']:.2f} "
              f"(raw {m['burst_power_raw']:.1f})")
        check("A: outside the bursts under 0.5 % of the channel power is removed, under 0.1 % below 30 Hz",
              m["quiet_removed"] < 0.005 and m["quiet_removed_low"] < 0.001,
              f"{m['quiet_removed']:.5f}, {m['quiet_removed_low']:.6f}")
        check("A: in the bursts the error is under a quarter of the EMG's power (100-1000 Hz)",
              m["burst_error"] < 0.25, f"{m['burst_error']:.3f}")
        check("A: in the bursts the 200-600 Hz power is within 0.7-1.3 of the true one (raw: over 3)",
              0.7 < m["burst_power"] < 1.3 and m["burst_power_raw"] > 3,
              f"{m['burst_power']:.2f}, raw {m['burst_power_raw']:.2f}")
        emg = np.frombuffer(out["emg"], np.int16).astype(float)
        diff = float(np.abs(raw - clean - np.outer(emg, loading)).max())
        check("A: raw = cleaned + loading x the .emg trace, within 2 counts", diff <= 2.0, f"{diff:.2f}")
        bst = np.frombuffer(out["bst"], np.int64).reshape(-1, 2)
        flagged = np.zeros(N, bool)
        for s, e in bst:
            flagged[s:e] = True
        hit, false = flagged[truth["gate"]].mean(), flagged[~truth["gate"]].mean()
        check("A: the burst intervals hold over 90 % of the bursts and under 5 % of the rest",
              hit > 0.9 and false < 0.05, f"{hit:.3f}, {false:.3f} ({len(bst)} intervals)")
        flat = np.frombuffer(out["flat"], np.int16).astype(float)
        true_flat = band(truth["background"] + truth["emg"], 0, 2000)
        r = float(np.corrcoef(flat, true_flat)[0, 1])
        check("A: the .flat.emg trace follows the true flat signal (r > 0.8)", r > 0.8, f"{r:.3f}")

        def spike_share(cleaned):
            worst = {False: 0.0, True: 0.0}
            for load, tt in zip(UNITS, truth["times"]):
                main_ch = int(np.argmax(load))
                for inside in (False, True):
                    sel = tt[truth["gate"][tt] == inside]
                    worst[inside] = max(worst[inside],
                                        abs(float((raw - cleaned)[sel, main_ch].mean())) / load[main_ch])
            return worst

        worst = spike_share(clean)
        check("A: under 5 % of a unit's peak is subtracted outside the bursts, under 15 % inside",
              worst[False] < 0.05 and worst[True] < 0.15, f"{worst[False]:.4f}, {worst[True]:.4f}")
        keys = ("clean", "emg", "flat", "env", "bst", "meta")
        small = run(a, "-k", "4096", env=dict(os.environ, OMP_NUM_THREADS="1"))
        check("A: the outputs do not depend on -k or on the number of threads",
              all(small[k] == out[k] for k in keys), str([k for k in keys if small[k] != out[k]]))

        cut = 10000
        shifted = os.path.join(d, "shifted")
        raw.astype(np.int16)[cut:].tofile(shifted + ".dat")
        out_s = run(shifted)
        seam = max(float(np.abs(np.frombuffer(out[k], np.int16).astype(float)[cut + FS:]
                                - np.frombuffer(out_s[k], np.int16).astype(float)[FS:]).max())
                   for k in ("emg", "flat"))
        check("A: no seam: without its first 10000 samples the traces agree within 10 counts",
              seam <= 10.0, f"max difference {seam:.1f}")
        os.remove(shifted + ".dat")

        wiener = run(a, "--gain", "wiener")
        mw, _, _ = measure(a, wiener, truth)
        check("A: --gain wiener has no more error in the bursts than the default",
              mw["burst_error"] <= m["burst_error"] * 1.01, f"{mw['burst_error']:.3f} against {m['burst_error']:.3f}")
        full = run(a, "--gain", "full")
        mf, _, clean_full = measure(a, full, truth)
        worst_full = spike_share(clean_full)
        print(f"  A --gain full: outside the bursts {100 * mf['quiet_removed_low']:.1f} % of the power "
              f"below 30 Hz removed, {100 * worst_full[False]:.1f} % of a unit's peak")
        check("NEGATIVE CONTROL: --gain full removes over 5 % of the power below 30 Hz outside the "
              "bursts, and over 10 % of a unit's peak there",
              mf["quiet_removed_low"] > 0.05 and worst_full[False] > 0.10,
              f"{mf['quiet_removed_low']:.3f}, {worst_full[False]:.3f}")

        b = os.path.join(d, "b")
        make(b, np.linspace(1.0, 0.05, NCH))
        raw_b = np.fromfile(b + ".dat", np.int16)
        out_b = run(b)
        meta_b = out_b["meta"].decode()
        check("B: a falling loading is not flat: nothing is removed, and the reason is given",
              np.array_equal(np.frombuffer(out_b["clean"], np.int16), raw_b)
              and field(meta_b, "removed") == "false" and "not flat" in (field(meta_b, "notRemovedBecause") or "")
              and "not flat" in out_b["stderr"],
              f"{field(meta_b, 'removed')}, {field(meta_b, 'notRemovedBecause')}")
        out_b0 = run(b, "--min-flatness", "0")
        change = int(np.abs(np.frombuffer(out_b0["clean"], np.int16).astype(int) - raw_b).max())
        check("NEGATIVE CONTROL: --min-flatness 0 removes it",
              field(out_b0["meta"].decode(), "removed") == "true" and change > 100, f"max change {change}")

        c = os.path.join(d, "c")
        make(c, 1.0 + 0.05 * rng.standard_normal(NCH), bursts=False)
        out_c = run(c)
        meta_c = out_c["meta"].decode()
        check("C: EMG at all times, no bursts: nothing is removed",
              np.array_equal(np.frombuffer(out_c["clean"], np.int16), np.fromfile(c + ".dat", np.int16))
              and field(meta_c, "removed") == "false" and "no EMG bursts" in (field(meta_c, "notRemovedBecause") or ""),
              f"{field(meta_c, 'removed')}, {field(meta_c, 'notRemovedBecause')}")
    print("PASSED" if fails == 0 else f"FAILED ({fails})")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
