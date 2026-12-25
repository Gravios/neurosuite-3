#!/usr/bin/env python3
"""
ndm_stripdat in a pipeline run strips with the sort the steps before it made.

  - cluStage empty: the stage the nearest ndm_fiber-kit step ends with (the last
    pipeline entry of its profileFile, its out:) is read -- here fc_cluster,
    which holds the units; the bare .clu (fiber-kit's first over-clustering)
    holds only cluster 1.  The recording at the spikes loses most of its power.
    NEGATIVE CONTROL: cluStage base reads the bare .clu, and nothing is
    subtracted.
  - no fiber-kit step before it, stages on disk, cluStage empty: stops and lists
    the stages; so does a profile whose last entry names no out:.
  - no .clu at all (the method is not the sort's variant): stops instead of
    subtracting every spike raw; allowNoClusters=yes lets it.  NEGATIVE
    CONTROL: run by hand (no NDM_NODE) it subtracts raw, as before.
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


def check(ok, what, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    if not ok and detail:
        print("        " + detail.replace("\n", "\n        ")[-1500:])
    fails += not ok


def strip(d, params, upstream=None, node=True):
    Path(f"{d}/n11.params").write_text("program: ndm_stripdat\n" + "".join(f"{k}\t{v}\n" for k, v in params.items()))
    env = dict(ENV)
    if node:
        env.update(NDM_NODE="n11@r1", NDM_ROUND="1", NDM_NODE_PARAMS=f"{d}/n11.params")
        if upstream is not None:
            Path(f"{d}/n11.upstream").write_text(upstream)
            env["NDM_UPSTREAM_PARAMS"] = f"{d}/n11.upstream"
    else:
        env["NDM_NODE_PARAMS"] = f"{d}/n11.params"   # read only for its own program; no NDM_NODE
    for f in ("s-es1.dat",):
        if os.path.exists(f"{d}/{f}"):
            os.remove(f"{d}/{f}")
    r = subprocess.run(["bash", os.path.join(SCRIPTS, "ndm_stripdat"), "s-e"], cwd=d,
                       capture_output=True, text=True, env=env)
    return r, r.stdout + r.stderr


def main():
    import importlib.util
    if importlib.util.find_spec("scipy") is None or importlib.util.find_spec("yaml") is None:
        print("test_stripdat_pipeline_clu: SKIP (scipy or PyYAML not installed)")
        return 0
    with tempfile.TemporaryDirectory() as d:
        x, times, lab, *_ = PF.recording(7, partners=False)
        Path(f"{d}/s.yaml").write_text(YAML)
        x.tofile(f"{d}/s.dat")
        shutil.copyfile(f"{d}/s.dat", f"{d}/s-e.dat")
        subprocess.run([sys.executable, os.path.join(SCRIPTS, "ndm_lineage"), "record", "s-e", "--parent", "s",
                        "--step", "ndm_extractemg", "--code", "e", "--", "cp", "s.dat", "s-e.dat"],
                       cwd=d, capture_output=True, env=ENV)
        subprocess.run([sys.executable, os.path.join(SCRIPTS, "ndm_lineage"), "ensure-yaml", "s-e"],
                       cwd=d, capture_output=True, env=ENV)
        times.astype(np.int64).tofile(f"{d}/s-e.res.stderiv.1")
        np.stack([x[r - PF.PEAK:r - PF.PEAK + PF.NS] for r in times]).tofile(f"{d}/s-e.spk.standard.1")   # raw: what the strip subtracts
        np.r_[2, np.ones(times.size)].astype(np.int32).tofile(f"{d}/s-e.clu.stderiv.1")          # over-clustering stand-in
        np.r_[lab.max() + 1, lab].astype(np.int32).tofile(f"{d}/s-e.clu.stderiv.1.fc_cluster")   # the units
        Path(f"{d}/fk-r1.yaml").write_text("pipeline:\n  - {stage: fiber-cluster, name: cluster, out: fc_cluster}\n")
        up = "program: ndm_fiber-kit\nprofile\tcluster\nprofileFile\tfk-r1.yaml\n"
        base = dict(method="stderiv", subtractionMode="model", inPlace="no", overwrite="true", naming="lineage", autoStrip="false")
        w = np.concatenate([np.arange(t - 10, t + 10) for t in times])
        x0 = x.reshape(-1, 4).astype(np.float64)
        def rms(y):
            return np.sqrt((y[w] ** 2).mean())

        r, out = strip(d, base, up)
        y = np.fromfile(f"{d}/s-es1.dat", np.int16).reshape(-1, 4).astype(np.float64) if r.returncode == 0 else x0
        check(r.returncode == 0 and "clusters from s-e.clu.stderiv.1.fc_cluster (the stage fk-r1.yaml ends with)" in out,
              "cluStage empty: the stage the fiber-kit step before it ends with (fc_cluster)", out[-800:])
        check(rms(y) < 0.5 * rms(x0), f"the units are subtracted (RMS at the spikes {rms(x0):.0f} -> {rms(y):.0f})")

        r, out = strip(d, dict(base, cluStage="base"), up)
        y = np.fromfile(f"{d}/s-es1.dat", np.int16).reshape(-1, 4).astype(np.float64) if r.returncode == 0 else None
        check(r.returncode == 0 and y is not None and np.array_equal(y, x0),
              "NEGATIVE CONTROL: cluStage base reads the bare .clu (cluster 1 only): nothing subtracted", out[-800:])

        r, out = strip(d, base, None)
        check(r.returncode != 0 and "has stages: fc_cluster" in out and not os.path.exists(f"{d}/s-es1.dat"),
              "no fiber-kit step before it, stages on disk, no cluStage: stops and lists them", out[-600:])
        Path(f"{d}/fk-r2.yaml").write_text("pipeline:\n  - {stage: fiber-rounds, name: rounds}\n")
        r, out = strip(d, base, "program: ndm_fiber-kit\nprofileFile\tfk-r2.yaml\n")
        check(r.returncode != 0 and "has stages: fc_cluster" in out,
              "a profile whose last entry names no out: gives no stage: stops", out[-600:])

        r, out = strip(d, dict(base, method="standard"), up)
        check(r.returncode != 0 and "s-e.clu.standard.1.fc_cluster not found" in out and not os.path.exists(f"{d}/s-es1.dat"),
              "a method that is not the sort's variant: stops (no clustering of that method)", out[-600:])
        for f in ("s-e.clu.stderiv.1", "s-e.clu.stderiv.1.fc_cluster"):
            os.remove(f"{d}/{f}")
        r, out = strip(d, base, None)
        check(r.returncode != 0 and "no clustering at s-e.clu.stderiv.1" in out and not os.path.exists(f"{d}/s-es1.dat"),
              "no .clu in a pipeline run: stops instead of subtracting every spike raw", out[-600:])
        r, out = strip(d, dict(base, allowNoClusters="yes"), None)
        check(r.returncode == 0 and os.path.exists(f"{d}/s-es1.dat"), "allowNoClusters=yes: subtracted raw", out[-600:])
        r, out = strip(d, base, None, node=False)
        check(r.returncode == 0 and os.path.exists(f"{d}/s-es1.dat"),
              "NEGATIVE CONTROL: run by hand, no .clu: subtracted raw as before", out[-600:])
    print("test_stripdat_pipeline_clu:", "PASS" if not fails else f"{fails} FAILED")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
