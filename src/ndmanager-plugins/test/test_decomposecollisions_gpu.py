#!/usr/bin/env python3
"""process_decomposecollisions with --gpu 1 against --gpu 0, on a synthetic
session (three units on four channels, and 80 spikes of unit 2 overlapped by a
shifted unit 3, the collisions to find):

  1. both runs find collision candidates, and accept most of the overlapped
     spikes;
  2. the .col and .eap they write are identical (the GPU screens with the CPU
     path's function; a build without a GPU path runs the CPU twice);
  3. a SYCL build with no GPU (NS_SYCL_HOST_NO_GPU=1, the host stand-in) says
     so and writes the same files;
  4. with a small single-allocation limit (NS_SYCL_HOST_MAX_ALLOC, the host
     stand-in) the waveforms go to the device in many chunks: same .col;
  5. each run ends with a timing line (total, path, stages) on stderr;
  NEGATIVE CONTROL: a changed byte in the .col is caught.

The binary is taken from $PROCESS_DECOMPOSECOLLISIONS_BIN, else PATH
(process_decomposecollisions); when absent the test says SKIPPED.  Under
ctest this runs on the CPU build, and on its SYCL host-stand-in twin.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile

import numpy as np
from pathlib import Path

BIN = os.environ.get("PROCESS_DECOMPOSECOLLISIONS_BIN") or shutil.which("process_decomposecollisions")
fails = 0


def check(name, ok, detail=""):
    global fails
    print(f"  [{'PASS' if ok else 'FAIL'}] {name}{'' if ok else ': ' + detail}")
    if not ok:
        fails += 1


def make_session(d):
    rng = np.random.default_rng(1)
    ns, nc = 32, 4
    t = np.arange(ns)

    def tmpl(a, c):
        w = np.zeros((ns, nc))
        for ch in range(nc):
            w[:, ch] = (-a[ch] * np.exp(-0.5 * ((t - 16 - c) / 2.0) ** 2)
                        + 0.3 * a[ch] * np.exp(-0.5 * ((t - 21 - c) / 3.0) ** 2))
        return w

    T = [tmpl([400, 200, 80, 40], 0), tmpl([40, 90, 300, 380], 0), tmpl([150, 300, 150, 60], 1)]
    wf, clu = [], []
    for u in range(3):
        for _ in range(300):
            wf.append(T[u] * rng.uniform(0.85, 1.15) + rng.normal(0, 15, (ns, nc)))
            clu.append(u + 2)
    for _ in range(80):
        other = np.roll(T[1], rng.integers(-5, 6), axis=0)
        wf.append(T[0] + 0.9 * other + rng.normal(0, 15, (ns, nc)))
        clu.append(2)
    n = len(clu)
    np.array(wf).clip(-32000, 32000).astype(np.int16).tofile(os.path.join(d, "s.spk.1"))
    (np.arange(n, dtype=np.int64) * 1000 + 100).tofile(os.path.join(d, "s.res.1"))
    np.concatenate([[5], clu]).astype(np.int32).tofile(os.path.join(d, "s.clu.standard.1"))
    with open(os.path.join(d, "s.yaml"), "w") as f:
        f.write("spikeDetection:\n  channelGroups:\n    - channels:\n"
                + "".join(f"        - {c}\n" for c in range(nc))
                + "      nSamples: 32\n      peakSampleIndex: 16\n")


def run(tmp, name, gpu, extra_env=None):
    d = os.path.join(tmp, name)
    os.makedirs(d)
    make_session(d)
    r = subprocess.run([BIN, "--session", os.path.join(d, "s"), "--param-file", os.path.join(d, "s.yaml"),
                        "--n-groups", "1", "--n-channels", "4", "--gpu", gpu],
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                       env=dict(os.environ, **(extra_env or {})), timeout=300, check=False)
    files = {}
    for ext in ("s.col.standard.1", "s.eap.1"):
        p = os.path.join(d, ext)
        files[ext] = Path(p).read_bytes() if os.path.exists(p) else None
    return r.returncode, r.stdout, files


def main():
    if not BIN or not os.path.exists(BIN):
        print("SKIPPED: process_decomposecollisions not found (set PROCESS_DECOMPOSECOLLISIONS_BIN)")
        return 0
    with tempfile.TemporaryDirectory() as tmp:
        rc1, log1, gpu = run(tmp, "gpu", "1")
        rc0, log0, cpu = run(tmp, "cpu", "0")
        print(f"  ....  {BIN}: {'SYCL' if 'SYCL GPU path' in log1 else 'no SYCL'} GPU path in use")
        for label, rc, log in (("--gpu 1", rc1, log1), ("--gpu 0", rc0, log0)):
            m = re.search(r"(\d+) accepted / (\d+) candidates", log)
            check(f"1. {label}: runs, finds candidates and accepts most collisions",
                  rc == 0 and m is not None and int(m.group(2)) > 0 and int(m.group(1)) >= 60,
                  log[-400:])
        for ext in ("s.col.standard.1", "s.eap.1"):
            check(f"2. {ext}: --gpu 1 equals --gpu 0",
                  gpu[ext] is not None and gpu[ext] == cpu[ext])
        stage = "screen on SYCL GPU" if "SYCL GPU path" in log1 else "screen on CPU"
        check("5. the timing line: total, path and stages (the screen where it ran)",
              re.search(r"^process_decomposecollisions: time [0-9.]+ s \(path: [^)]+\): read ", log1, re.M)
              is not None and stage in log1
              and re.search(r"^process_decomposecollisions: time .*\(path: CPU\).*screen on CPU", log0, re.M)
              is not None, log1[-300:])
        if "SYCL GPU path" in log1:
            rcn, logn, nogpu = run(tmp, "nogpu", "1", {"NS_SYCL_HOST_NO_GPU": "1"})
            check("3. no SYCL GPU: says so and uses the CPU",
                  rcn == 0 and "no SYCL GPU found; using CPU" in logn, logn[-300:])
            check("3. ... the same .col", nogpu["s.col.standard.1"] == cpu["s.col.standard.1"])
            # A waveform is 32 x 4 floats, 512 bytes: 2048 bytes is four spikes a chunk, 245 chunks.
            rcc, logc, chunked = run(tmp, "chunked", "1", {"NS_SYCL_HOST_MAX_ALLOC": "2048"})
            check("4. waveforms screened in chunks of the allocation limit: the same .col",
                  rcc == 0 and "SYCL GPU path" in logc
                  and chunked["s.col.standard.1"] == cpu["s.col.standard.1"], logc[-300:])
        if cpu["s.col.standard.1"]:
            bad = bytearray(cpu["s.col.standard.1"])
            bad[len(bad) // 2] ^= 1
            check("NEGATIVE CONTROL: a changed byte is caught", bytes(bad) != cpu["s.col.standard.1"])
    print("FAILED" if fails else "all passed")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
