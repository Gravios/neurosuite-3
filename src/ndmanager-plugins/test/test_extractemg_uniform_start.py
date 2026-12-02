#!/usr/bin/env python3
"""process_extractemg (--method ica) finds the EMG component with one FastICA run from the
uniform direction, and falls back to the full search when that is not it.

Only the EMG component is used, and it is the one most equal across the
channels.  By default (--ica-search uniform) FastICA extracts one component,
started from the direction that extracts a source equal on every channel, and
keeps it when it converged and its loading is within cos 0.8 of uniform; else
the full deflation search runs, as --ica-search all always does.

Synthetic recordings, 8 channels at 20 kHz, 30 s, 30-1000 Hz EMG bursts plus
independent noise:
  A  EMG gains 1 +- 0.05 (uniform):
     - the default keeps the uniform start (search: uniform in the meta file)
       in at most 50 iterations;
     - it gives the same component as the full search (loading cos > 0.9999,
       norms within 0.1 %), so the same cleaned recording within +-1 count;
  B  EMG gains alternating in sign (no uniform component):
     - the default rejects the uniform start and runs the full search
       (search: all (uniform start rejected)).
NEGATIVE CONTROL: --ica-search all on A runs the full search (search: all)
and takes over 100 iterations.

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
FS, NCH, SECONDS = 20000, 8, 30

fails = 0


def check(name, ok, detail=""):
    global fails
    print(f"  [{'PASS' if ok else 'FAIL'}] {name}{'' if ok else ': ' + detail}")
    if not ok:
        fails += 1


def make(path, gains):
    rng = np.random.default_rng(11)
    n = FS * SECONDS
    spec = np.fft.rfft(rng.standard_normal(n))
    f = np.fft.rfftfreq(n, 1.0 / FS)
    spec[(f < 30) | (f > 1000)] = 0
    emg = np.fft.irfft(spec, n=n)
    emg *= 150.0 / emg.std()
    gate = np.zeros(n, bool)
    for s in range(3, SECONDS - 3, 6):
        gate[s * FS:int((s + 1.5) * FS)] = True
    emg[~gate] = 0.0
    x = np.outer(emg, gains) + 20.0 * rng.standard_normal((n, NCH))
    np.clip(np.round(x), -32768, 32767).astype(np.int16).tofile(path + ".dat")


def run(base, *extra):
    cmd = [BIN, "--method", "ica", "-n", str(NCH), "-s", str(FS), "-c", ",".join(map(str, range(NCH))),
           "-i", "0", "-Z", "20", *extra, base]
    p = subprocess.run(cmd, capture_output=True, text=True)
    if p.returncode != 0:
        print(p.stdout + p.stderr)
        raise SystemExit("process_extractemg failed: " + " ".join(cmd))
    with open(base + ".emg.meta.yaml") as f:
        meta = f.read()
    with open(base + "-emgclean.dat", "rb") as f:
        clean = np.frombuffer(f.read(), np.int16).astype(np.int32)
    search = re.search(r"^\s+search: (.*)$", meta, re.M).group(1).strip()
    iters = int(re.search(r"^\s+iterations: (\d+)$", meta, re.M).group(1))
    loading = np.array([float(v) for v in
                        re.search(r"^\s+loading: \[(.*)\]$", meta, re.M).group(1).split(",")])
    return search, iters, loading, clean


def main():
    if not BIN or not os.path.exists(BIN):
        print("SKIPPED: process_extractemg not found")
        return 0
    rng = np.random.default_rng(3)
    with tempfile.TemporaryDirectory() as d:
        a = os.path.join(d, "a")
        make(a, 1.0 + 0.05 * rng.standard_normal(NCH))
        s_u, it_u, load_u, clean_u = run(a)
        s_a, it_a, load_a, clean_a = run(a, "--ica-search", "all")
        print(f"  A: default {s_u} in {it_u} iterations; --ica-search all: {s_a} in {it_a}")
        check("A: the default keeps the uniform start", s_u == "uniform", s_u)
        check("A: ... in at most 50 iterations", it_u <= 50, str(it_u))
        cos = float(load_u @ load_a / np.linalg.norm(load_u) / np.linalg.norm(load_a))
        ratio = float(np.linalg.norm(load_u) / np.linalg.norm(load_a))
        check("A: the same component as the full search (cos > 0.9999, norms within 0.1 %)",
              cos > 0.9999 and abs(ratio - 1) < 1e-3, f"cos {cos:.6f}, norm ratio {ratio:.5f}")
        diff = int(np.abs(clean_u - clean_a).max())
        check("A: the same cleaned recording within 1 count", diff <= 1, f"max difference {diff}")
        check("NEGATIVE CONTROL: --ica-search all runs the full search",
              s_a == "all" and it_a > 100, f"{s_a}, {it_a} iterations")

        b = os.path.join(d, "b")
        make(b, np.array([1.0, -1.0] * (NCH // 2)) * (1.0 + 0.05 * rng.standard_normal(NCH)))
        s_b, it_b, _, _ = run(b)
        print(f"  B: default {s_b} in {it_b} iterations")
        check("B: no uniform component, so the uniform start is rejected and the full "
              "search runs", s_b == "all (uniform start rejected)", s_b)
    print("PASSED" if fails == 0 else f"FAILED ({fails})")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
