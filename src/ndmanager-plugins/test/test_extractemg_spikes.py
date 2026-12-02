#!/usr/bin/env python3
"""process_extractemg (--method ica) removes only what is flat across the channels, not spikes.

The EMG trace was the projection (x - mu) . Ws, a weighted sum over the
channels: a spike on a few channels was in it, and As . trace subtracted a
scaled copy of the spike from every channel of the probe.  The trace is now,
per sample, the mean over the channels of the high-passed signal divided by
the loading, leaving out the channels more than 3 robust SDs from the
channels' median; and a probe whose loading is not flat (cos(As, 1) under
--min-flatness, default 0.9) is copied unchanged.

Synthetic recordings, 8 channels at 20 kHz, 30 s: 8 Hz LFP, 30-1000 Hz EMG
in 1.5 s bursts every 6 s, independent noise SD 20, and three units firing
at 10 Hz each, with a 1.6 ms waveform on 2-3 channels (peaks 250-400):
  A  EMG gains 1 +- 0.05 (flat):
     - at the spike peaks outside the bursts, under 3 % of each unit's peak is
       removed on its main channel, and the copy on the channels the unit is
       not on is under 8 (the noise SD is 20);
     - the EMG is removed: what is left in the bursts above 100 Hz, spikes and
       LFP taken out, is within 1.5x the independent noise there;
     - the .emg.meta.yaml says trace: robust, removed: true, all 8 channels in
       the estimate;
  B  EMG gains falling from 1 to 0.05 across the channels (cos 0.86, not flat):
     - nothing is removed: the cleaned recording equals the raw one, and the
       meta file says removed: false.
NEGATIVE CONTROLS: --trace projection on A removes over 8 % of a unit's peak
and copies spikes of over 30 onto channels without the unit; --min-flatness 0
on B removes the component.

Uses numpy only.  The binary is taken from $PROCESS_EXTRACTEMG_BIN, else PATH;
when absent the test says SKIPPED and exits 0.  Exits nonzero on failure.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile

import numpy as np

BIN = os.environ.get("PROCESS_EXTRACTEMG_BIN") or shutil.which("process_extractemg")
FS, NCH, SECONDS, NOISE = 20000, 8, 30, 20.0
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
    """x (n x ch) restricted to lo..hi Hz by an FFT mask (zero-phase)."""
    f = np.fft.rfftfreq(x.shape[0], 1.0 / FS)
    X = np.fft.rfft(x, axis=0)
    X[(f < lo) | (f > hi)] = 0
    return np.fft.irfft(X, n=x.shape[0], axis=0)


def make(path, emg_gain):
    rng = np.random.default_rng(5)
    n = FS * SECONDS
    t = np.arange(n) / FS
    lfp = np.outer(300.0 * np.sin(2 * np.pi * 8 * t), 1 + 0.08 * rng.standard_normal(NCH))
    spec = np.fft.rfft(rng.standard_normal(n))
    f = np.fft.rfftfreq(n, 1.0 / FS)
    spec[(f < 30) | (f > 1000)] = 0
    emg = np.fft.irfft(spec, n=n)
    emg *= 150.0 / emg.std()
    gate = np.zeros(n, bool)
    for s in range(3, SECONDS - 3, 6):
        gate[s * FS:int((s + 1.5) * FS)] = True
    emg[~gate] = 0.0
    ws = np.arange(32) / FS
    w = -np.exp(-((ws - 0.0004) / 0.00015) ** 2) + 0.35 * np.exp(-((ws - 0.0009) / 0.0003) ** 2)
    spk = np.zeros((n, NCH))
    times = []
    for load in UNITS:
        tt = np.sort(rng.choice(np.arange(100, n - 100), 10 * SECONDS, replace=False))
        for t0 in tt:
            spk[t0:t0 + 32] += np.outer(w, load)
        times.append(tt + int(np.argmin(w)))          # the peak samples
    x = lfp + np.outer(emg, emg_gain) + spk + NOISE * rng.standard_normal((n, NCH))
    np.clip(np.round(x), -32768, 32767).astype(np.int16).tofile(path + ".dat")
    return lfp, spk, times, gate


def run(base, *extra):
    cmd = [BIN, "--method", "ica", "-n", str(NCH), "-s", str(FS), "-c", ",".join(map(str, range(NCH))),
           "-i", "0", "-Z", "20", *extra, base]
    p = subprocess.run(cmd, capture_output=True, text=True)
    if p.returncode != 0:
        print(p.stdout + p.stderr)
        raise SystemExit("process_extractemg failed: " + " ".join(cmd))
    with open(base + ".emg.meta.yaml") as f:
        meta = f.read()
    clean = np.fromfile(base + "-emgclean.dat", np.int16).reshape(-1, NCH).astype(float)
    return meta, clean


def field(meta, name):
    m = re.search(r"^\s*" + name + r": (.*)$", meta, re.M)
    return m.group(1).strip() if m else None


def spike_damage(raw, clean, times, gate):
    """Per unit: % of its peak removed on its main channel, and the largest
    mean removal at its peaks on a channel it is not on (outside the bursts)."""
    removed = raw - clean
    out = []
    for load, tt in zip(UNITS, times):
        tt = tt[~gate[tt]]
        at_peak = removed[tt].mean(0)
        main = int(np.argmax(load))
        peak = -load[main]                          # the waveform's peak is -1
        out.append((100.0 * at_peak[main] / peak, float(np.abs(at_peak[load == 0]).max())))
    return out


def main():
    if not BIN or not os.path.exists(BIN):
        print("SKIPPED: process_extractemg not found")
        return 0
    with tempfile.TemporaryDirectory() as d:
        a = os.path.join(d, "a")
        gain_a = 1.0 + 0.05 * np.random.default_rng(3).standard_normal(NCH)
        lfp, spk, times, gate = make(a, gain_a)
        raw = np.fromfile(a + ".dat", np.int16).reshape(-1, NCH).astype(float)

        meta, clean = run(a)
        dmg = spike_damage(raw, clean, times, gate)
        for u, (pct, copy) in enumerate(dmg):
            print(f"  A unit {u}: {pct:.1f} % of the peak removed, largest copy {copy:.1f}")
        check("A: under 3 % of every unit's peak is removed on its main channel",
              all(abs(p) < 3.0 for p, _ in dmg), str([round(p, 1) for p, _ in dmg]))
        check("A: the copy on channels without the unit is under 8 (noise SD 20)",
              all(c < 8.0 for _, c in dmg), str([round(c, 1) for _, c in dmg]))
        left = band(clean - lfp - spk, 100, FS / 2)[gate]
        noise_hp = NOISE ** 2 * (FS / 2 - 100) / (FS / 2)
        ratio = (left ** 2).mean() / noise_hp
        print(f"  A: EMG left / noise above 100 Hz in the bursts {ratio:.2f}")
        check("A: the EMG is removed (left within 1.5x the noise)", ratio < 1.5, f"{ratio:.2f}")
        check("A: meta says trace: robust, removed: true, all 8 channels in the estimate",
              field(meta, "trace") == "robust" and field(meta, "removed") == "true"
              and field(meta, "estimateChannels") == "[" + ", ".join(map(str, range(NCH))) + "]",
              f"{field(meta, 'trace')}, {field(meta, 'removed')}, {field(meta, 'estimateChannels')}")

        _, proj = run(a, "--trace", "projection")
        dmg_p = spike_damage(raw, proj, times, gate)
        print("  A --trace projection: " + ", ".join(f"{p:.1f} % / {c:.1f}" for p, c in dmg_p))
        check("NEGATIVE CONTROL: --trace projection removes over 8 % of a unit's peak",
              max(abs(p) for p, _ in dmg_p) > 8.0, str([round(p, 1) for p, _ in dmg_p]))
        check("NEGATIVE CONTROL: --trace projection copies a spike of over 30 onto other channels",
              max(c for _, c in dmg_p) > 30.0, str([round(c, 1) for _, c in dmg_p]))

        b = os.path.join(d, "b")
        make(b, np.linspace(1.0, 0.05, NCH))
        raw_b = np.fromfile(b + ".dat", np.int16).reshape(-1, NCH).astype(float)
        meta_b, clean_b = run(b)
        print(f"  B: flatness {field(meta_b, 'flatness')}, removed {field(meta_b, 'removed')}")
        check("B: a falling loading is not flat: the cleaned recording is the raw one",
              np.array_equal(clean_b, raw_b) and field(meta_b, "removed") == "false"
              and float(field(meta_b, "flatness")) < 0.9,
              f"max change {np.abs(clean_b - raw_b).max()}, {field(meta_b, 'removed')}")
        meta_b0, clean_b0 = run(b, "--min-flatness", "0")
        check("NEGATIVE CONTROL: --min-flatness 0 removes it",
              field(meta_b0, "removed") == "true" and np.abs(clean_b0 - raw_b).max() > 100,
              f"{field(meta_b0, 'removed')}, max change {np.abs(clean_b0 - raw_b).max()}")
    print("PASSED" if fails == 0 else f"FAILED ({fails})")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
