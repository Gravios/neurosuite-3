#!/usr/bin/env python3
"""ndm_extractspikes cuts at the sub-sample spike times of the .rsf beside the .res.

A recording with four spikes, two of them with their trough between two samples; the .res holds the
whole sample, the .rsf (beside it, same name with `res` -> `rsf`) the rest:

  1. standard: with the .rsf the trough of each spike lands on the window's peak sample (its depth
     within 2 % of the planted one); without it (NEGATIVE CONTROL) the half-sample spikes are cut a
     half sample off and their windows differ;
  2. a .rsf of all zeros cuts the same bytes as no .rsf;
  3. stderiv_S1: the windows are the order-1 stderiv of the fractionally cut raw samples -- the
     .spk.stderiv_S1 written with the .rsf differs from the one without it in the half-sample rows
     only;
  4. a .rsf of another length is not used (whole-sample times), with a warning.

Runs the real ndm_extractspikes with the real engines (ctest passes PROCESS_EXTRACTSPIKES_BIN,
PROCESS_EXTRACTSPIKES_SDIFF_BIN, PROCESS_EXTRACTSPIKES_STDERIV_BIN); SKIPPED without them.
"""
import os
import shutil
import struct
import subprocess
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.join(HERE, "..", "scripts")


def find(var, name):
    p = os.environ.get(var)
    return p if p else shutil.which(name)


BINS = {k: find(v, k) for k, v in (
    ("process_extractspikes", "PROCESS_EXTRACTSPIKES_BIN"),
    ("process_extractspikes_sdiff", "PROCESS_EXTRACTSPIKES_SDIFF_BIN"),
    ("process_extractspikes_stderiv", "PROCESS_EXTRACTSPIKES_STDERIV_BIN"))}
if not all(BINS.values()) or not all(os.path.isfile(b) for b in BINS.values()):
    print(f"SKIPPED: extractor binaries not found ({BINS})")
    sys.exit(0)

fails = 0


def check(ok, what):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    fails += not ok


SR, NCH, NS, PEAK = 20000, 4, 32, 11          # peakSampleIndex 11 (1-based): the peak is window sample 10
CH = [0, 1]


def write_rsf(path, offsets, group=1):
    with open(path, "wb") as fh:
        fh.write(b"RSF\x01" + struct.pack("<QII", len(offsets), group, 0) + b"\x00" * 12)
        np.asarray(offsets, "<f4").tofile(fh)


def main():
    td = tempfile.mkdtemp()
    try:
        bind = os.path.join(td, "bin"); os.makedirs(bind)
        for name, path in BINS.items():
            os.symlink(os.path.abspath(path), os.path.join(bind, name))
        sd = os.path.join(td, "s"); os.makedirs(sd)
        base = os.path.join(sd, "s")
        rng = np.random.default_rng(5)
        n = 30000
        fil = rng.normal(0, 3, (n, NCH))
        t = np.arange(-10, 22, dtype=float)
        centres = [(5000, 0.0), (9000, 0.5), (13000, -0.25), (17000, 0.375)]
        for c, frac in centres:
            for ch in CH:
                fil[c - 10:c + 22, ch] += -3000 * np.exp(-0.5 * ((t - frac) / 2.5) ** 2) * (1.0 if ch == 0 else 0.6)
        fil.astype(np.int16).tofile(base + ".fil")
        res = np.array([c for c, _ in centres], np.int64)
        res.tofile(base + ".res.standard.1")
        offs = np.array([f for _, f in centres], np.float32)
        with open(base + ".yaml", "w") as fh:
            fh.write(f"""acquisitionSystem: {{nBits: 16, nChannels: {NCH}, samplingRate: {SR}}}
spikeDetection:
  channelGroups:
    - channels: [0, 1]
      nSamples: {NS}
      peakSampleIndex: {PEAK}
programs:
  - name: ndm_detectspikes
    parameters:
      - {{name: method, value: standard, status: Optional}}
  - name: ndm_extractspikes
    parameters:
      - {{name: method, value: standard, status: Optional}}
      - {{name: dedupSamples, value: 0, status: Optional}}
""")
        env = dict(os.environ)
        env["PATH"] = bind + os.pathsep + os.path.abspath(SCRIPTS) + os.pathsep + env.get("PATH", "")

        def extract(method, rsf):
            rsf_path = base + ".rsf.standard.1"
            if os.path.exists(rsf_path):
                os.remove(rsf_path)
            if rsf is not None:
                write_rsf(rsf_path, rsf)
            spk = base + f".spk.{method}.1"
            if os.path.exists(spk):
                os.remove(spk)
            r = subprocess.run(["bash", os.path.join(SCRIPTS, "ndm_extractspikes"), "s", "--method", method],
                               cwd=sd, capture_output=True, text=True, env=env, timeout=300)
            w = np.fromfile(spk, np.int16).reshape(-1, NS, 2) if r.returncode == 0 and os.path.exists(spk) else None
            return w, r.stdout + r.stderr

        with_rsf, out = extract("standard", offs)
        without, _ = extract("standard", None)
        zeros, _ = extract("standard", np.zeros(4, np.float32))
        if with_rsf is None or without is None:
            print(out[-2000:])
            check(False, "the extractions ran")
            return 1
        tr = with_rsf[:, :, 0].astype(float)
        check(all(int(np.argmin(tr[i])) == PEAK - 1 for i in range(4)),
              "standard with the .rsf: every trough on the window's peak sample")
        depth = tr[:, PEAK - 1]
        check(np.all(np.abs(depth + 3000) <= 60), f"... at the planted depth (within 2 %): {depth.tolist()}")
        half = [1, 2, 3]
        check(np.array_equal(with_rsf[0], without[0]) and all(not np.array_equal(with_rsf[i], without[i]) for i in half),
              "NEGATIVE CONTROL: without the .rsf only the whole-sample spike is cut the same")
        miss = np.abs(without[1, PEAK - 1, 0].astype(float) + 3000)
        check(miss > 3 * np.abs(depth[1] + 3000), f"... the half-sample spike misses its trough by {miss:.0f} without it")
        check(np.array_equal(zeros, without), "a .rsf of zeros cuts the same bytes as no .rsf")
        check("sub-sample times" in out, "the run says it cuts at the .rsf's times")

        sd_with, _ = extract("stderiv_S1", offs)
        sd_without, _ = extract("stderiv_S1", None)
        ok = sd_with is not None and sd_without is not None
        check(ok and np.array_equal(sd_with[0], sd_without[0])
              and all(not np.array_equal(sd_with[i], sd_without[i]) for i in half),
              "stderiv_S1: the .rsf changes the half-sample rows only")
        if ok:
            # order 1 on a two-channel group: channel 0 - channel 1, then the temporal difference;
            # the stderiv of the fractional raw cut (seeded by the fractional sample before the window)
            raw_ext = []
            for _i, (c, frac) in enumerate(centres):
                lead = extract_one(base + ".fil", c, frac)
                raw_ext.append(lead)
            got = True
            for i in range(4):
                sp = raw_ext[i][:, 0].astype(np.int32) - raw_ext[i][:, 1].astype(np.int32)
                want = np.clip(np.diff(sp), -32768, 32767)
                got &= np.max(np.abs(sd_with[i, :, 0] - want)) <= 1
            check(got, "stderiv_S1: channel 0 is the order-1 stderiv of the fractionally cut raw samples (within 1)")

        _, out = extract("standard", np.zeros(3, np.float32))
        check("not a .rsf of these" in out, "a .rsf of another length is not used, with a warning")
    finally:
        shutil.rmtree(td, ignore_errors=True)
    print("test_extract_rsf:", "PASS" if not fails else f"{fails} FAIL")
    return 1 if fails else 0


def extract_one(fil_path, centre, frac):
    """The window and the sample before it, cut at centre + frac: the natural cubic spline through
    the raw samples with 3 of margin, rounded -- the arithmetic of supersample.hpp's fractionalChannel."""
    sig = np.fromfile(fil_path, np.int16).reshape(-1, NCH)
    start = centre - (PEAK - 1)
    lo, hi = start - 3, start + NS + 3
    out = np.empty((NS + 1, 2), np.int16)
    for k, ch in enumerate(CH):
        x = sig[lo:hi, ch].astype(float)
        m = natural_m(x)
        for j in range(NS + 1):
            out[j, k] = int(np.rint(spline_at(x, m, 3 - 1 + j + frac)))
    return out


def natural_m(x):
    n = len(x)
    l, mu, z, m = np.ones(n), np.zeros(n), np.zeros(n), np.zeros(n)
    for i in range(1, n - 1):
        a = 3.0 * (x[i + 1] - 2.0 * x[i] + x[i - 1])
        l[i] = 4.0 - mu[i - 1]; mu[i] = 1.0 / l[i]; z[i] = (a - z[i - 1]) / l[i]
    for j in range(n - 2, 0, -1):
        m[j] = z[j] - mu[j] * m[j + 1]
    m[1:n - 1] *= 2.0
    return m


def spline_at(x, m, t):
    i = min(int(t), len(x) - 2); u = t - i; v = 1.0 - u
    return v * x[i] + u * x[i + 1] + ((v ** 3 - v) * m[i] + (u ** 3 - u) * m[i + 1]) / 6.0


if __name__ == "__main__":
    sys.exit(main())
