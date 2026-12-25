#!/usr/bin/env python3
"""
ndm_stripdat subtracts the RAW waveforms, whatever space the sort was made in.

A session sorted in the stderiv space has two waveform files per group: .spk.standard.N, the raw
windows, and .spk.stderiv.N, in the extractor's own domain (the spatial and temporal derivative).
The recording is raw, so only the raw windows cancel a spike.  The step used to take the sort's own
file (method stderiv -> .spk.stderiv.N) when it was there.

  - method stderiv, both files there: the step reads .spk.standard.N and says so, and the units are
    subtracted, in model mode and in raw mode.
    NEGATIVE CONTROL (the fault): process_subtractspikes given the derivative-domain file leaves
    the spikes in and alters the recording.
  - only the sort's own file: the step stops, names it, and writes nothing.
    NEGATIVE CONTROL: with the untagged raw .spk.N beside it the step runs and reads that one.

The derivative-domain file here is the time difference of the raw windows: a stand-in with the one
property that matters, that it is not the recording's waveform.
"""
import os
import shutil
import subprocess
import sys
import tempfile

import numpy as np
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.abspath(os.path.join(HERE, "..", "scripts"))
sys.path.insert(0, HERE)
import test_subtractspikes_pairfit as PF  # noqa: E402

ENV = dict(os.environ, PATH=SCRIPTS + os.pathsep + os.environ.get("PATH", ""))
for k in ("NDM_NODE", "NDM_NODE_PARAMS", "NDM_UPSTREAM_PARAMS", "NDM_ROUND"):
    ENV.pop(k, None)
fails = 0

YAML = """acquisitionSystem: {nChannels: 4, samplingRate: 32552, nBits: 16}
spikeDetection:
  channelGroups:
    - channels: [0, 1, 2, 3]
      nSamples: 42
      peakSampleIndex: 20
"""
UP = "program: ndm_fiber-kit\nprofile\tcluster\nprofileFile\tfk-r1.yaml\n"
BASE = dict(method="stderiv", subtractionMode="model", inPlace="no", overwrite="true", naming="lineage",
            autoStrip="false")


def check(ok, what, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    if not ok and detail:
        print("        " + str(detail).replace("\n", "\n        ")[-1500:])
    fails += not ok


def strip(d, params):
    Path(f"{d}/n11.params").write_text("program: ndm_stripdat\n" + "".join(f"{k}\t{v}\n" for k, v in params.items()))
    Path(f"{d}/n11.upstream").write_text(UP)
    env = dict(ENV, NDM_NODE="n11@r1", NDM_ROUND="1", NDM_NODE_PARAMS=f"{d}/n11.params",
               NDM_UPSTREAM_PARAMS=f"{d}/n11.upstream")
    if os.path.exists(f"{d}/s-es1.dat"):
        os.remove(f"{d}/s-es1.dat")
    r = subprocess.run(["bash", os.path.join(SCRIPTS, "ndm_stripdat"), "s-e"], cwd=d,
                       capture_output=True, text=True, env=env)
    return r, r.stdout + r.stderr


def session(d):
    """The recording, its spike times, and the raw and the derivative-domain windows (not yet on disk)."""
    x, times, lab, *_ = PF.recording(7, partners=False)
    Path(f"{d}/s.yaml").write_text(YAML)
    x.tofile(f"{d}/s.dat")
    shutil.copyfile(f"{d}/s.dat", f"{d}/s-e.dat")
    for a in (["record", "s-e", "--parent", "s", "--step", "ndm_extractemg", "--code", "e", "--", "cp", "s.dat", "s-e.dat"],
              ["ensure-yaml", "s-e"]):
        subprocess.run([sys.executable, os.path.join(SCRIPTS, "ndm_lineage"), *a], cwd=d, capture_output=True, env=ENV)
    times.astype(np.int64).tofile(f"{d}/s-e.res.stderiv.1")
    raw = np.stack([x[r - PF.PEAK:r - PF.PEAK + PF.NS] for r in times])
    der = np.zeros_like(raw)
    der[:, 1:] = np.diff(raw.astype(np.int32), axis=1).clip(-32768, 32767).astype(raw.dtype)
    np.r_[2, np.ones(times.size)].astype(np.int32).tofile(f"{d}/s-e.clu.stderiv.1")
    np.r_[lab.max() + 1, lab].astype(np.int32).tofile(f"{d}/s-e.clu.stderiv.1.fc_cluster")
    Path(f"{d}/fk-r1.yaml").write_text("pipeline:\n  - {stage: fiber-cluster, name: cluster, out: fc_cluster}\n")
    return x.reshape(-1, 4).astype(np.float64), times, raw, der


def main():
    import importlib.util
    if importlib.util.find_spec("scipy") is None or importlib.util.find_spec("yaml") is None:
        print("test_stripdat_raw_spk: SKIP (scipy or PyYAML not installed)")
        return 0
    with tempfile.TemporaryDirectory() as d:
        x0, times, raw, der = session(d)
        w = np.concatenate([np.arange(t - 10, t + 10) for t in times])

        def rms(y):
            return float(np.sqrt((y[w] ** 2).mean()))

        def out_dat(r):
            return np.fromfile(f"{d}/s-es1.dat", np.int16).reshape(-1, 4).astype(np.float64) if r.returncode == 0 else x0

        raw.tofile(f"{d}/s-e.spk.standard.1")
        der.tofile(f"{d}/s-e.spk.stderiv.1")
        r, out = strip(d, BASE)
        y = out_dat(r)
        check(r.returncode == 0 and "waveforms from s-e.spk.standard.1 (raw)" in out,
              "method stderiv, both files: the raw windows are read", out[-800:])
        check(rms(y) < 0.5 * rms(x0), f"... and the units are subtracted (RMS at the spikes {rms(x0):.0f} -> {rms(y):.0f})")
        r, out = strip(d, dict(BASE, subtractionMode="raw"))
        y = out_dat(r)
        check(r.returncode == 0 and rms(y) < 0.1 * rms(x0),
              f"raw mode: the raw windows cancel the spikes ({rms(x0):.0f} -> {rms(y):.0f})", out[-800:])

        spec = f"{d}/s-e.res.stderiv.1:{d}/s-e.spk.stderiv.1:{d}/s-e.clu.stderiv.1.fc_cluster:0,1,2,3:42:20:-:-"
        p = subprocess.run([sys.executable, os.path.join(SCRIPTS, "process_subtractspikes"), "-n", "4", "-s", "32552",
                            "--subtraction-mode", "model", f"{d}/s-e.dat", f"{d}/fault.dat", spec],
                           capture_output=True, text=True, env=ENV)
        z = np.fromfile(f"{d}/fault.dat", np.int16).reshape(-1, 4).astype(np.float64) if p.returncode == 0 else x0
        check(p.returncode == 0 and rms(z) > 0.9 * rms(x0) and float(np.sqrt(((z - x0)[w] ** 2).mean())) > 0.3 * rms(x0),
              f"NEGATIVE CONTROL: the sort's own waveforms subtracted leave the spikes in ({rms(x0):.0f} -> {rms(z):.0f}) "
              f"and alter the recording (RMS of the change {float(np.sqrt(((z - x0)[w] ** 2).mean())):.0f})",
              (p.stdout + p.stderr)[-800:])

        os.remove(f"{d}/s-e.spk.standard.1")
        r, out = strip(d, BASE)
        check(r.returncode != 0 and "no raw waveforms (s-e.spk.standard.1)" in out and "s-e.spk.stderiv.1" in out
              and not os.path.exists(f"{d}/s-es1.dat"),
              "only the sort's own waveform file: the step stops, names it, writes nothing", out[-800:])
        raw.tofile(f"{d}/s-e.spk.1")
        r, out = strip(d, BASE)
        y = out_dat(r)
        check(r.returncode == 0 and "waveforms from s-e.spk.1 (raw)" in out and rms(y) < 0.5 * rms(x0),
              "NEGATIVE CONTROL: with the untagged raw .spk.N beside it the step runs and reads that one", out[-800:])
    print("test_stripdat_raw_spk:", "PASS" if not fails else f"{fails} FAILED")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
