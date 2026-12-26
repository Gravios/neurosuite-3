#!/usr/bin/env python3
"""process_subtractspikes, model mode, Layer 1: a spike whose window straddles a chunk
boundary.  Layer 1 projected the partial window on the full template, a shape error that
aborted the run.

Synthetic 4-channel recording, one unit (200 spikes); Layer 1 is forced with a huge
--min-exp-spikes.  With 997-frame chunks (many windows straddle a boundary; the test checks
that some do) the output must equal the one-chunk output exactly, and the run must succeed.
"""
import os
import subprocess
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPT = os.path.join(HERE, "..", "scripts", "process_subtractspikes")
SR, NCH, NS, PEAK, CHUNK = 32552, 4, 42, 20, 997

fails = 0


def check(ok, what):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    fails += not ok


def main():
    with tempfile.TemporaryDirectory() as d:
        rng = np.random.default_rng(3)
        n = SR * 4
        x = rng.normal(0, 12, (n, NCH))
        g = np.array([1000, 600, 200, 80.0])
        res = np.sort(rng.choice(np.arange(200, n - 200, 300), 200, replace=False)).astype(np.int64)
        t = np.arange(-20, 22)
        w = -np.exp(-(t / 1.6) ** 2) + 0.3 * np.exp(-((t - 5) / 3.0) ** 2)
        for r in res:
            x[r - 20:r + 22] += np.outer(w, g) * rng.uniform(0.9, 1.1)
        xi = np.round(x).astype(np.int16)
        xi.tofile(f"{d}/s.dat"); res.tofile(f"{d}/s.res.1")
        np.stack([xi[r - PEAK:r - PEAK + NS] for r in res]).tofile(f"{d}/s.spk.1")
        np.concatenate([[3], np.full(res.size, 2)]).astype(np.int32).tofile(f"{d}/s.clu.1")
        spec = f"{d}/s.res.1:{d}/s.spk.1:{d}/s.clu.1:0,1,2,3:{NS}:{PEAK + 1}"
        straddle = np.sum((res - PEAK) // CHUNK != (res - PEAK + NS - 1) // CHUNK)
        check(straddle >= 5, f"{straddle} spike windows straddle a {CHUNK}-frame chunk boundary")
        outs = {}
        for name, chunk in (("small", CHUNK), ("one", n)):
            p = subprocess.run([sys.executable, SCRIPT, "-n", str(NCH), "-s", str(SR), "--subtraction-mode", "model",
                                "--min-exp-spikes", "1000000000", "--chunk-frames", str(chunk),
                                f"{d}/s.dat", f"{d}/{name}.dat", spec], capture_output=True, text=True)
            check(p.returncode == 0, f"{chunk}-frame chunks: the run succeeds"
                  + ("" if p.returncode == 0 else " -- " + p.stderr.strip().splitlines()[-1]))
            outs[name] = np.fromfile(f"{d}/{name}.dat", np.int16) if p.returncode == 0 else None
        if outs["small"] is not None and outs["one"] is not None:
            check(np.array_equal(outs["small"], outs["one"]), "small chunks give exactly the one-chunk output")
            before = np.sqrt(np.mean([(xi[r - PEAK:r - PEAK + NS].astype(float) ** 2).mean() for r in res]))
            o = outs["one"].reshape(-1, NCH)
            after = np.sqrt(np.mean([(o[r - PEAK:r - PEAK + NS].astype(float) ** 2).mean() for r in res]))
            check(after < 0.5 * before, f"the spikes were subtracted (window RMS {before:.0f} -> {after:.0f})")
    print(f"test_subtractspikes_chunk_boundary: {'PASS' if not fails else 'FAIL'}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
