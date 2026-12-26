#!/usr/bin/env python3
"""
The last pass of the cluster-morpho pipeline file: ndm_stripdat after the loop, on the base the last round
made, takes every detection out with its stored window, without a sort.

The step is run as ndm_start runs the file's node: with the parameters and the upstream parameters that
ndm_pipeline.py emits for it from templates/pipelines/two-round-cluster-morpho.pipeline (method standard,
cluStage base, allowNoClusters yes, no round; the rounds' merge is the nearest fiber-kit step before it),
outside a loop (NDM_ROUND empty).  The session: a recording carried on to s-es1s2, the pass's .fil, its
detections (.res.cmstd.1) and their raw windows (.spk.standard.1), and no .clu on that base.

  - it runs, makes s-es1s2s3 (the next round) in place and removes the pass's .fil: the raw recording and
    the new one are the recording-size files left, and the lineage has the new base as the current one;
  - every detected spike's window is taken out -- the windows are the recording's own samples, so nothing
    is left in them -- and no sample outside the windows changes;
  - with a sort as the nearest fiber-kit step before it (a pipeline without the merge) it runs the same;
    NEGATIVE CONTROL: without cluStage base the stage that sort ends with is looked for on this base, is not
    there, and the step stops and writes nothing;
  - NEGATIVE CONTROL: with allowNoClusters at its default in a pipeline run (no) the step stops instead of
    taking every spike out, and the recording and its .fil are as they were.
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
PIPELINE = os.path.abspath(os.path.join(HERE, "..", "..", "..", "templates", "pipelines", "two-round-cluster-morpho.pipeline"))
sys.path.insert(0, HERE)
import test_subtractspikes_pairfit as PF  # noqa: E402

ENV = dict(os.environ, PATH=SCRIPTS + os.pathsep + os.environ.get("PATH", ""))
for k in ("NDM_NODE", "NDM_NODE_PARAMS", "NDM_UPSTREAM_PARAMS", "NDM_ROUND"):
    ENV.pop(k, None)
fails = 0

YAML = f"""acquisitionSystem: {{nChannels: {PF.NCH}, samplingRate: {PF.SR}, nBits: 16}}
spikeDetection:
  channelGroups:
    - channels: [0, 1, 2, 3]
      nSamples: {PF.NS}
      peakSampleIndex: {PF.PEAK + 1}
"""
SORT = "program: ndm_fiber-kit\nprofile\tcluster-morpho\nprofileFile\tfiber-kit-r2.yaml\n"


def check(ok, what, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    if not ok and detail:
        print("        " + str(detail).replace("\n", "\n        ")[-1500:])
    fails += not ok


def the_pass(d):
    """(key, parameters, upstream parameters) of the strip after the loop, as ndm_pipeline.py emits them."""
    out = os.path.join(d, "plan")
    r = subprocess.run([sys.executable, os.path.join(SCRIPTS, "ndm_pipeline.py"), "emit", PIPELINE, out],
                       capture_output=True, text=True)
    rows = [ln.split("\t") for ln in r.stdout.splitlines()]
    mine = [x for x in rows if len(x) > 4 and x[1] == "ndm_stripdat" and x[2] == "0"]
    if len(mine) != 1:
        return None, r.stdout + r.stderr, ""
    pf = mine[0][4]
    return mine[0][0], Path(pf).read_text(), Path(pf[:-len(".params")] + ".upstream").read_text()


def session(d, x, times):
    """A session whose recording was carried on to s-es1s2, with the pass's .fil, detections and raw windows."""
    lineage = [sys.executable, os.path.join(SCRIPTS, "ndm_lineage")]
    Path(f"{d}/s.yaml").write_text(YAML)
    x.tofile(f"{d}/s.dat")
    shutil.copyfile(f"{d}/s.dat", f"{d}/s-e.dat")
    steps = [("s-e", "s", "ndm_extractemg", "e", []), ("s-es1", "s-e", "ndm_stripdat", "s1", ["--in-place"]),
             ("s-es1s2", "s-es1", "ndm_stripdat", "s2", ["--in-place"])]
    for base, parent, step, code, more in steps:
        if more:
            os.rename(f"{d}/{parent}.dat", f"{d}/{base}.dat")
        r = subprocess.run(lineage + ["record", base, "--parent", parent, "--step", step, "--code", code] + more,
                           cwd=d, capture_output=True, text=True, env=ENV)
        if r.returncode:
            return r.stdout + r.stderr
    subprocess.run(lineage + ["ensure-yaml", "s-es1s2"], cwd=d, capture_output=True, env=ENV)
    shutil.copyfile(f"{d}/s-es1s2.dat", f"{d}/s-es1s2.fil")
    times.astype(np.int64).tofile(f"{d}/s-es1s2.res.cmstd.1")
    np.stack([x[r - PF.PEAK:r - PF.PEAK + PF.NS] for r in times]).tofile(f"{d}/s-es1s2.spk.standard.1")
    Path(f"{d}/fiber-kit-rounds-merge.yaml").write_text("pipeline:\n  - {stage: fiber-rounds, name: rounds}\n")
    Path(f"{d}/fiber-kit-r2.yaml").write_text("pipeline:\n  - {stage: fiber-cluster, name: cluster, out: fc_cluster_final}\n"
                                              "  - {stage: fiber-pursue, name: pursue, out: fc_cluster_final_pursue}\n")
    return ""


def strip(d, key, params, upstream):
    Path(f"{d}/node.params").write_text(params)
    Path(f"{d}/node.upstream").write_text(upstream)
    env = dict(ENV, NDM_NODE=key, NDM_ROUND="", NDM_NODE_PARAMS=f"{d}/node.params", NDM_UPSTREAM_PARAMS=f"{d}/node.upstream")
    r = subprocess.run(["bash", os.path.join(SCRIPTS, "ndm_stripdat"), "s-es1s2"], cwd=d, capture_output=True, text=True, env=env)
    return r, r.stdout + r.stderr


def recordings(d):
    return sorted(f for f in os.listdir(d) if f.endswith((".dat", ".fil", ".partial")))


def without(params, name):
    return "".join(ln + "\n" for ln in params.splitlines() if not ln.startswith(name + "\t"))


def main():
    import importlib.util
    if importlib.util.find_spec("scipy") is None or importlib.util.find_spec("yaml") is None:
        print("test_stripdat_last_pass: SKIP (scipy or PyYAML not installed)")
        return 0
    x, times, _lab, *_ = PF.recording(11, partners=False)
    inside = np.zeros(len(x), bool)
    for t in times:
        inside[t - PF.PEAK:t - PF.PEAK + PF.NS] = True
    x0 = x.astype(np.float64)

    def rms(y):
        return float(np.sqrt((y[inside] ** 2).mean()))

    with tempfile.TemporaryDirectory() as top:
        key, params, upstream = the_pass(top)
        got = dict(ln.split("\t", 1) for ln in params.splitlines()[1:] if "\t" in ln) if key else {}
        check(key is not None and got.get("cluStage") == "base" and got.get("allowNoClusters") == "yes"
              and "round" not in got and "profile\trounds" in upstream,
              f"the file's strip after the loop ({key}): cluStage base, allowNoClusters yes, no round; the rounds' merge "
              "is the nearest fiber-kit step before it", params + upstream)
        if key is None:
            print("test_stripdat_last_pass: 1 FAILED")
            return 1

        d = os.path.join(top, "a")
        os.mkdir(d)
        err = session(d, x, times)
        before = recordings(d)
        check(not err and before == ["s-es1s2.dat", "s-es1s2.fil", "s.dat"],
              "the session before the pass's strip: the raw recording, s-es1s2.dat and its .fil", err or before)

        # the two ways it must not run, on the untouched session
        r, out = strip(d, key, without(params, "cluStage"), SORT)
        check(r.returncode != 0 and "fc_cluster_final_pursue" in out and "not found" in out and recordings(d) == before,
              "NEGATIVE CONTROL: without cluStage base, behind a sort: the stage that sort ends with is looked for, "
              "is not there, and the step stops and writes nothing", out[-700:])
        r, out = strip(d, key, without(params, "allowNoClusters"), upstream)
        same = recordings(d) == before and np.array_equal(np.fromfile(f"{d}/s-es1s2.dat", np.int16).reshape(-1, PF.NCH), x)
        check(r.returncode != 0 and "no clustering at s-es1s2.clu.standard.1" in out and same,
              "NEGATIVE CONTROL: allowNoClusters at its pipeline default: the step stops; the recording and its .fil "
              "are as they were", out[-700:])

        # as the file has it
        r, out = strip(d, key, params, upstream)
        after = recordings(d)
        check(r.returncode == 0 and after == ["s-es1s2s3.dat", "s.dat"],
              f"the pass's strip runs: s-es1s2.dat is s-es1s2s3.dat now and the pass's .fil is removed ({' '.join(after)})",
              out[-900:])
        if r.returncode == 0 and os.path.exists(f"{d}/s-es1s2s3.dat"):
            y = np.fromfile(f"{d}/s-es1s2s3.dat", np.int16).reshape(-1, PF.NCH).astype(np.float64)
            check(rms(y) == 0.0 and rms(x0) > 100,
                  f"every one of the {times.size:,} detections is taken out (RMS in their windows {rms(x0):.0f} -> {rms(y):.1f})")
            check(np.array_equal(y[~inside], x0[~inside]), "no sample outside the windows changes")
        cur = subprocess.run([sys.executable, os.path.join(SCRIPTS, "ndm_lineage"), "current", "s"], cwd=d,
                             capture_output=True, text=True, env=ENV)
        check(os.path.basename(cur.stdout.strip()) == "s-es1s2s3", "the lineage has s-es1s2s3 as the current base",
              cur.stdout + cur.stderr)

        # behind a sort instead of the merge
        d = os.path.join(top, "b")
        os.mkdir(d)
        session(d, x, times)
        r, out = strip(d, key, params, SORT)
        y = np.fromfile(f"{d}/s-es1s2s3.dat", np.int16).reshape(-1, PF.NCH).astype(np.float64) if r.returncode == 0 else x0
        check(r.returncode == 0 and rms(y) == 0.0 and recordings(d) == ["s-es1s2s3.dat", "s.dat"],
              "with a sort as the nearest fiber-kit step before it: the same", out[-700:])
    print("test_stripdat_last_pass:", "PASS" if not fails else f"{fails} FAILED")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
