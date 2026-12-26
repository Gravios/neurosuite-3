#!/usr/bin/env python3
"""ndm_stripdat takes each spike out where the extractor cut it.

process_extractspikes cuts a spike's window from t - (peakSampleIndex - 1): peakSampleIndex is
1-based (formats/spk.md).  process_subtractspikes read the same number as 0-based, so every waveform
was subtracted one sample early, and more than a third of the spike stayed in the recording to be
detected again.  The windows here are cut by the extractor itself, not by this test:

  1. raw mode: at spikes with no other near, what is left is zero in every sample of the window.
  2. model and knn mode: the median waveform of what is left is under 15 and 8 % of the peak.
  3. ndm_stripdat, with the peakSampleIndex of the session's .yaml: as 1.
  4. NEGATIVE CONTROLS: the window one sample early (the old reading) leaves over 25 % in each
     mode; a peakSample of 0 is refused.

Uses the built process_extractspikes (PROCESS_EXTRACTSPIKES_BIN from ctest, else PATH); SKIPPED
without it.
"""
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.abspath(os.path.join(HERE, "..", "scripts"))
EXTRACT = os.environ.get("PROCESS_EXTRACTSPIKES_BIN") or shutil.which("process_extractspikes")
if not (EXTRACT and os.path.isfile(EXTRACT)):
    print("SKIPPED: process_extractspikes not found")
    sys.exit(0)
SR, NCH, NS, PEAK = 32552, 4, 32, 14
fails = 0


def check(ok, what, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what + ("" if ok else f"\n        {str(detail)[-900:]}"))
    fails += not ok


def make(d):
    """s.dat (= s.fil: nothing to filter), s.res.1, s.clu.1 of two units, and the extractor's s.spk.1."""
    rng = np.random.default_rng(4)
    n = 30 * SR
    x = rng.normal(0, 12, (n, NCH))
    k = np.arange(-12, 20)
    times = np.arange(400, n - 400, 220)
    times = times + rng.integers(-40, 40, times.size)
    unit = rng.integers(0, 2, times.size)
    for t, u in zip(times, unit, strict=True):
        w = -900 * np.exp(-0.5 * (k / (1.8 + 0.8 * u)) ** 2) + 300 * np.exp(-0.5 * ((k - 8) / 4.0) ** 2)
        x[t - 12:t + 20] += rng.normal(1, 0.08) * w[:, None] * np.roll([1.0, 0.6, 0.35, 0.2], 2 * u)
    x = np.clip(np.round(x), -32768, 32767).astype("<i2")
    x.tofile(os.path.join(d, "s.dat"))
    x.tofile(os.path.join(d, "s.fil"))
    times.astype("<i8").tofile(os.path.join(d, "s.res.1"))
    np.concatenate([[2], unit + 2]).astype("<i4").tofile(os.path.join(d, "s.clu.1"))
    r = subprocess.run([EXTRACT, "-R", "-w", str(NS), "-p", str(PEAK), "-n", str(NCH), "-c", "0,1,2,3", "s"],
                       cwd=d, capture_output=True, text=True)
    return x.astype(float), times, unit, r


def strip(d, mode, peak):
    out = os.path.join(d, "out.dat")
    r = subprocess.run([sys.executable, os.path.join(SCRIPTS, "process_subtractspikes"), "-n", str(NCH), "-s", str(SR),
                        "--subtraction-mode", mode, "s.dat", "out.dat", f"s.res.1:s.spk.1:s.clu.1:0,1,2,3:{NS}:{peak}"],
                       cwd=d, capture_output=True, text=True)
    return r, np.fromfile(out, "<i2").reshape(-1, NCH).astype(float) if r.returncode == 0 else None


def main():
    with tempfile.TemporaryDirectory() as d:
        x, times, unit, r = make(d)
        spk = os.path.join(d, "s.spk.1")
        check(r.returncode == 0 and os.path.getsize(spk) == times.size * NS * NCH * 2, "(the extractor cut the windows)", r.stderr)
        rows = np.arange(NS) - (PEAK - 1)

        def left(y):
            """Largest leftover of a unit's median waveform, as part of its peak."""
            out = []
            for u in (0, 1):
                at = times[unit == u][:, None] + rows
                out.append(np.abs(np.median(y[at], 0)).max() / np.abs(np.median(x[at], 0)).max())
            return max(out)

        r, y = strip(d, "raw", PEAK)
        check(y is not None and not y[times[:, None] + rows].any(), "raw mode leaves zero in every window", r.stderr)
        for mode, limit in (("model", 0.15), ("knn", 0.08)):
            r, y = strip(d, mode, PEAK)
            check(y is not None and left(y) < limit, f"{mode} mode leaves under {100 * limit:.0f} % of the spike",
                  r.stderr if y is None else f"{100 * left(y):.1f} %")

        Path(d, "s.yaml").write_text(
            f"acquisitionSystem: {{nBits: 16, nChannels: {NCH}, samplingRate: {SR}}}\n"
            "spikeDetection:\n  channelGroups:\n    - channels: [0, 1, 2, 3]\n"
            f"      nSamples: {NS}\n      peakSampleIndex: {PEAK}\n      nFeatures: 3\n"
            "programs:\n  - name: ndm_stripdat\n    parameters:\n"
            "      - {name: subtractionMode, value: raw, status: Optional}\n"
            "      - {name: suffix, value: '-x', status: Optional}\n")
        env = {k: v for k, v in os.environ.items() if not k.startswith("NDM_")}
        env["PATH"] = os.pathsep.join([SCRIPTS, env.get("PATH", "")])
        r = subprocess.run(["bash", os.path.join(SCRIPTS, "ndm_stripdat"), "s"], cwd=d, env=env, capture_output=True, text=True)
        made = [f for f in sorted(os.listdir(d)) if f.endswith(".dat") and f not in ("s.dat", "out.dat")]
        y = np.fromfile(os.path.join(d, made[0]), "<i2").reshape(-1, NCH) if len(made) == 1 else None
        check(r.returncode == 0 and y is not None and not y[times[:, None] + rows].any(),
              "ndm_stripdat with the session's peakSampleIndex leaves zero too", (made, r.stdout[-400:], r.stderr))

        print("NEGATIVE CONTROLS")
        # the old reading put the window one sample early, which PEAK + 1 does now
        for mode in ("raw", "model", "knn"):
            r, y = strip(d, mode, PEAK + 1)
            check(y is not None and left(y) > 0.25, f"{mode} mode with the window one sample early leaves over 25 %",
                  r.stderr if y is None else f"{100 * left(y):.1f} %")
        r, y = strip(d, "raw", 0)
        check(r.returncode != 0 and "1 to nSamples" in r.stderr, "a peakSample of 0 is refused", r.stderr)
    print("FAILED" if fails else "all passed")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
