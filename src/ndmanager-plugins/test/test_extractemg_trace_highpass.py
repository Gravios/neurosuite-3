#!/usr/bin/env python3
"""process_extractemg (--method ica) subtracts, and detects events on, the high-passed EMG trace.

The component is found on high-passed data, but its unmixing row also picks up
the lower-frequency signal.  Subtracting the full-band trace took most of a
volume-conducted LFP out of the cleaned recording, and that LFP in the trace
set a threshold no EMG burst reached.  The trace is now high-passed,
zero-phase, at -H (default -f) before both.

A synthetic recording, 8 channels at 20 kHz, 40 s:
  LFP    8 Hz theta, nearly the same on every channel (gains 1 +- 0.08)
  EMG    30-1000 Hz noise in 1.5 s bursts every 8 s, gains 1 +- 0.05
  noise  independent per channel, SD 20
Checks, with the default (-H = -f = 100 Hz):
  - the cleaned recording keeps the LFP: < 1 % of its power below 20 Hz removed;
  - it loses the EMG: what is left above 100 Hz in the bursts is within 1.5x
    the independent noise there;
  - every burst gives events, and no event falls outside a burst;
  - the outputs do not depend on the chunk size (-k 4096 vs one chunk);
  - the threshold comes from the high-passed trace; traceHpFreq is in the
    .emg.meta.yaml.
NEGATIVE CONTROL: -H 0 (the full-band trace, as before) removes over half of
the LFP and finds fewer than half of the bursts.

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
FS, NCH, SECONDS, NOISE = 20000, 8, 40, 20.0

fails = 0


def check(name, ok, detail=""):
    global fails
    print(f"  [{'PASS' if ok else 'FAIL'}] {name}{'' if ok else ': ' + detail}")
    if not ok:
        fails += 1


def band(x, lo, hi):
    """x (n or n x ch) restricted to lo..hi Hz by an FFT mask (zero-phase)."""
    f = np.fft.rfftfreq(x.shape[0], 1.0 / FS)
    m = (f >= lo) & (f <= hi)
    X = np.fft.rfft(x, axis=0)
    X[~m] = 0
    return np.fft.irfft(X, n=x.shape[0], axis=0)


def make(d):
    rng = np.random.default_rng(7)
    n = FS * SECONDS
    t = np.arange(n) / FS
    lfp = 300.0 * np.sin(2 * np.pi * 8 * t) * (1 + 0.3 * np.sin(2 * np.pi * 0.1 * t))
    lfp_gain = 1.0 + 0.08 * rng.standard_normal(NCH)
    emg = band(rng.standard_normal(n), 30, 1000)
    emg *= 150.0 / emg.std()
    bursts = [(int(s * FS), int((s + 1.5) * FS)) for s in range(4, SECONDS - 4, 8)]
    gate = np.zeros(n, bool)
    for a, b in bursts:
        gate[a:b] = True
    emg[~gate] = 0.0
    emg_gain = 1.0 + 0.05 * rng.standard_normal(NCH)
    lfp_x = np.outer(lfp, lfp_gain)
    emg_x = np.outer(emg, emg_gain)
    x = lfp_x + emg_x + NOISE * rng.standard_normal((n, NCH))
    np.clip(np.round(x), -32768, 32767).astype(np.int16).tofile(os.path.join(d, "s.dat"))
    return lfp_x, emg_x, bursts, gate


def run(d, *extra):
    for f in os.listdir(d):
        if f != "s.dat":
            os.remove(os.path.join(d, f))
    cmd = [BIN, "--method", "ica", "-n", str(NCH), "-s", str(FS), "-c", ",".join(map(str, range(NCH))),
           "-i", "0", "-Z", "30", *extra, os.path.join(d, "s")]
    p = subprocess.run(cmd, capture_output=True, text=True)
    if p.returncode != 0:
        print(p.stdout + p.stderr)
        raise SystemExit("process_extractemg failed: " + " ".join(cmd))
    out = {}
    for name in ("s-emgclean.dat", "s.emg.0", "s.res.emg.0", "s.emg.meta.yaml"):
        with open(os.path.join(d, name), "rb") as f:
            out[name] = f.read()
    return out


def measure(d, out, lfp_x, emg_x, bursts, gate):
    raw = np.fromfile(os.path.join(d, "s.dat"), np.int16).reshape(-1, NCH).astype(float)
    clean = np.frombuffer(out["s-emgclean.dat"], np.int16).reshape(-1, NCH).astype(float)
    removed_lfp = (band(raw - clean, 0, 20) ** 2).mean() / (band(lfp_x, 0, 20) ** 2).mean()
    left = band(clean - lfp_x, 100, FS / 2)[gate]
    emg_hp = band(emg_x, 100, FS / 2)[gate]
    noise_hp = NOISE ** 2 * (FS / 2 - 100) / (FS / 2)     # white noise above 100 Hz
    left_ratio = (left ** 2).mean() / noise_hp
    ev = np.frombuffer(out["s.res.emg.0"], np.int64)
    found = sum(1 for a, b in bursts if ((ev >= a) & (ev < b)).any())
    outside = int(sum(1 for e in ev if not gate[e]))
    return removed_lfp, left_ratio, (emg_hp ** 2).mean() / noise_hp, found, outside, len(ev)


def main():
    if not BIN or not os.path.exists(BIN):
        print("SKIPPED: process_extractemg not found")
        return 0
    with tempfile.TemporaryDirectory() as d:
        lfp_x, emg_x, bursts, gate = make(d)

        out = run(d)
        removed, left, emg_power, found, outside, nev = measure(d, out, lfp_x, emg_x, bursts, gate)
        print(f"  default: LFP removed {removed:.4f}, EMG left / noise {left:.2f} "
              f"(EMG before {emg_power:.0f}), bursts {found}/{len(bursts)}, "
              f"events {nev} ({outside} outside)")
        check("the cleaned recording keeps the LFP (< 1 % of it below 20 Hz removed)",
              removed < 0.01, f"{removed:.4f}")
        check("the EMG is removed: what is left in the bursts above 100 Hz is "
              "within 1.5x the independent noise", left < 1.5, f"{left:.2f}")
        check("every burst gives events", found == len(bursts), f"{found}/{len(bursts)}")
        check("no event outside a burst", outside == 0, f"{outside} of {nev}")
        meta = out["s.emg.meta.yaml"].decode()
        check("traceHpFreq: 100 in the .emg.meta.yaml",
              re.search(r"^traceHpFreq: 100$", meta, re.M) is not None)

        small = run(d, "-k", "4096")
        check("the outputs do not depend on the chunk size (-k 4096)",
              all(small[k] == out[k] for k in ("s-emgclean.dat", "s.emg.0", "s.res.emg.0")))

        full = run(d, "-H", "0")
        removed0, _, _, found0, _, _ = measure(d, full, lfp_x, emg_x, bursts, gate)
        print(f"  -H 0:    LFP removed {removed0:.4f}, bursts {found0}/{len(bursts)}")
        check("NEGATIVE CONTROL: -H 0 (full-band trace) removes over half of the LFP",
              removed0 > 0.5, f"{removed0:.4f}")
        check("NEGATIVE CONTROL: -H 0 finds fewer than half of the bursts",
              found0 < len(bursts) / 2, f"{found0}/{len(bursts)}")
    print("PASSED" if fails == 0 else f"FAILED ({fails})")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
