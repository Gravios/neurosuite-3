#!/usr/bin/env python3
"""
The curated sort of a base, per spike group, recorded in <session>.lineage.

  - ndm_lineage curate --stage S records <GB>.clu.[m.]g.S; --after EPOCH the .clu
    of the group saved after it (the newest); `curated` prints it back, the last
    record of a base and group holding.  The same file and digest again adds no
    entry.  The pointers are not bases: show/current/record (the made-again
    count) are as without them.  NEGATIVE CONTROL: no .clu after the epoch ->
    nothing recorded; no record -> `curated` prints nothing.
  - ndm_gate records it when it opens: released by hand, then run again -> the
    .clu saved while it waited.  NEGATIVE CONTROL: curatedStage none records
    nothing; a .clu older than the gate's arrival is not taken.
  - ndm_stripdat in a pipeline run with no cluStage and no fiber-kit step before
    it strips with the recorded sort (it otherwise stops: stages on disk).  A
    named cluStage wins over it.  NEGATIVE CONTROL: a pointer to the bare .clu
    (cluster 1 only) subtracts nothing; a pointer to another method's .clu is
    not used (warned).
"""
import os
import shutil
import subprocess
import sys
import tempfile
import time

import numpy as np
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.abspath(os.path.join(HERE, "..", "scripts"))
sys.path.insert(0, HERE)

ENV = dict(os.environ, PATH=SCRIPTS + os.pathsep + os.environ.get("PATH", ""))
for k in ("NDM_NODE", "NDM_NODE_PARAMS", "NDM_UPSTREAM_PARAMS", "NDM_ROUND", "NDM_GATES", "NDM_PIPELINE"):
    ENV.pop(k, None)
LIN = [sys.executable, os.path.join(SCRIPTS, "ndm_lineage")]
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


def run(cmd, d, env=None):
    r = subprocess.run(cmd, cwd=d, capture_output=True, text=True, env=env or ENV)
    return r, r.stdout + r.stderr


def lineage_entries(d):
    import yaml
    return yaml.safe_load(Path(f"{d}/s.lineage").read_text()) or []


def touch_later(f, after):
    t = max(after + 2, time.time())
    os.utime(f, (t, t))


def gate(d, params, key="n10@r1"):
    Path(f"{d}/n10.params").write_text("program: ndm_gate\n" + "".join(f"{k}\t{v}\n" for k, v in params.items()))
    env = dict(ENV, NDM_NODE=key, NDM_ROUND="1", NDM_NODE_PARAMS=f"{d}/n10.params", NDM_GATES=f"{d}/s.gates")
    return run(["bash", os.path.join(SCRIPTS, "ndm_gate"), "s-e"], d, env)


def release(d, key="n10@r1"):
    return run(["bash", os.path.join(SCRIPTS, "ndm_gate"), "--release", key, "s-e"], d,
               dict(ENV, NDM_GATES=f"{d}/s.gates"))


def arrival(d, key="n10@r1"):
    t = ""
    for line in Path(f"{d}/s.gates").read_text().splitlines(keepends=True):
        k, st, _, ep = line.rstrip("\n").split("\t")
        if k == key and st == "arrived" and not t:
            t = ep
    return float(t)


def strip(d, params):
    Path(f"{d}/n11.params").write_text("program: ndm_stripdat\n" + "".join(f"{k}\t{v}\n" for k, v in params.items()))
    env = dict(ENV, NDM_NODE="n11@r1", NDM_ROUND="1", NDM_NODE_PARAMS=f"{d}/n11.params")
    if os.path.exists(f"{d}/s-es1.dat"):
        os.remove(f"{d}/s-es1.dat")
    return run(["bash", os.path.join(SCRIPTS, "ndm_stripdat"), "s-e"], d, env)


def lineage_part(d):
    print("ndm_lineage curate / curated")
    r, out = run(LIN + ["curated", "s-e", "1"], d)
    check(r.returncode == 0 and out.strip() == "", "NEGATIVE CONTROL: nothing recorded -> curated prints nothing", out)
    r, out = run(LIN + ["curate", "s-e", "--group", "1", "--stage", "fc_cluster", "--gate", "g", "--node", "n10@r1"], d)
    check(r.returncode == 0 and out.strip() == "s-e.clu.stderiv.1.fc_cluster", "--stage records that stage's .clu", out)
    r, out = run(LIN + ["curated", "s-e", "1"], d)
    check(out.strip().endswith("s-e.clu.stderiv.1.fc_cluster"), "curated prints it back", out)
    n = len(lineage_entries(d))
    run(LIN + ["curate", "s-e", "--group", "1", "--stage", "fc_cluster"], d)
    check(len(lineage_entries(d)) == n, "the same file and digest again: no new entry")
    r, out = run(LIN + ["curate", "s-e", "--group", "1", "--stage", "nope"], d)
    check(r.returncode != 0 and "no .clu of stage 'nope'" in out, "an unknown stage is an error", out)
    r, out = run(LIN + ["curate", "s-e", "--group", "1", "--after", str(time.time() + 3600)], d)
    check(r.returncode == 0 and out.strip() == "" and len(lineage_entries(d)) == n,
          "NEGATIVE CONTROL: no .clu after the epoch: nothing recorded", out)
    r, out = run(LIN + ["show", "s-e"], d)
    check(r.returncode == 0 and "curated: s-e group 1: s-e.clu.stderiv.1.fc_cluster" in out
          and out.count("-> s-e.dat") == 1, "show lists the chain once and the pointer", out)
    r, out = run(LIN + ["current", "s"], d)
    check(out.strip().endswith("s-e"), "current is unaffected by the pointers", out)
    r, out = run(LIN + ["record", "s-e", "--parent", "s", "--step", "ndm_extractemg", "--code", "e",
                        "--", "cp", "s.dat", "s-e.dat"], d)
    last = lineage_entries(d)[-1]
    check(r.returncode == 0 and last.get("remade") == 1,
          "a base made again counts its made records only (1, not the pointers)", str(last))
    r, out = run(LIN + ["curated", "s-e", "1"], d)
    check(out.strip().endswith("s-e.clu.stderiv.1.fc_cluster"), "the pointer outlives a later record of its base", out)
    # an edit after it was recorded: used, with a note
    f = f"{d}/s-e.clu.stderiv.1.fc_cluster"
    keep = Path(f).read_bytes()
    with open(f, "ab") as fh:                            # opened for append, nothing written
        fh.write(b"")
    with open(f, "r+b") as fh:
        fh.seek(4)
        fh.write(fh.read(4))
    r, out = run(LIN + ["curated", "s-e", "1"], d)
    check(r.returncode == 0 and "changed since it was recorded" in out, "a pointed .clu edited since: a note", out)
    Path(f).write_bytes(keep)


def gate_part(d):
    print("ndm_gate records the curated sort when it opens")
    for e in ("s.lineage",):
        os.remove(f"{d}/{e}")
    run(LIN + ["record", "s-e", "--parent", "s", "--step", "ndm_extractemg", "--code", "e", "--", "cp", "s.dat", "s-e.dat"], d)
    r, out = gate(d, {"waitFor": "manual"})
    check(r.returncode == 12, "the gate pauses", out)
    t0 = arrival(d)
    touch_later(f"{d}/s-e.clu.stderiv.1.fc_cluster", t0)     # curated while it waited
    release(d)
    r, out = gate(d, {"waitFor": "manual", "curatedStage": "none"})
    check(r.returncode == 0 and not any(e.get("kind") == "curated" for e in lineage_entries(d)),
          "NEGATIVE CONTROL: curatedStage none: nothing recorded", out)
    r, out = gate(d, {"waitFor": "manual"})
    cur = [e for e in lineage_entries(d) if e.get("kind") == "curated"]
    check(r.returncode == 0 and len(cur) == 1 and cur[0]["clu"] == "s-e.clu.stderiv.1.fc_cluster"
          and cur[0]["gate"] == "n10@r1" and "recorded as the curated sort" in out,
          "released: the .clu saved while the gate waited is recorded", out)
    # a second gate whose arrival is after every .clu: nothing taken
    old = time.time() - 3600
    os.utime(f"{d}/s-e.clu.stderiv.1.fc_cluster", (old, old))
    r, out = gate(d, {"waitFor": "manual"}, key="n12@r1")
    time.sleep(1.1)
    release(d, "n12@r1")
    r, out = gate(d, {"waitFor": "manual"}, key="n12@r1")
    cur2 = [e for e in lineage_entries(d) if e.get("kind") == "curated"]
    check(r.returncode == 0 and len(cur2) == 1 and "no .clu saved while the gate waited" in out,
          "NEGATIVE CONTROL: no .clu newer than the gate's arrival: nothing recorded", out)
    r, out = gate(d, {"waitFor": "manual", "curatedStage": "fc_cluster"}, key="n12@r1")
    cur3 = [e for e in lineage_entries(d) if e.get("kind") == "curated"]
    check(r.returncode == 0 and len(cur3) == 1, "curatedStage naming the recorded file again: no new entry", out)


def strip_part(d, x, times):
    print("ndm_stripdat reads the recorded sort")
    import test_subtractspikes_pairfit as PF
    base = dict(method="stderiv", subtractionMode="model", inPlace="no", overwrite="true", naming="lineage", autoStrip="false")
    w = np.concatenate([np.arange(t - 10, t + 10) for t in times])
    x0 = x.reshape(-1, 4).astype(np.float64)
    def rms(y):
        return np.sqrt((y[w] ** 2).mean())
    _ = PF
    r, out = strip(d, base)
    y = np.fromfile(f"{d}/s-es1.dat", np.int16).reshape(-1, 4).astype(np.float64) if r.returncode == 0 else x0
    check(r.returncode == 0 and "clusters from s-e.clu.stderiv.1.fc_cluster (the curated sort recorded in the lineage)" in out,
          "no cluStage, no fiber-kit step: the recorded sort is read", out[-800:])
    check(rms(y) < 0.5 * rms(x0), f"the units are subtracted (RMS at the spikes {rms(x0):.0f} -> {rms(y):.0f})")
    r, out = strip(d, dict(base, cluStage="base"))
    y = np.fromfile(f"{d}/s-es1.dat", np.int16).reshape(-1, 4).astype(np.float64) if r.returncode == 0 else None
    check(r.returncode == 0 and y is not None and np.array_equal(y, x0),
          "a named cluStage (base) wins over the pointer: nothing subtracted", out[-800:])
    os.utime(f"{d}/s-e.clu.stderiv.1", None)
    run(LIN + ["curate", "s-e", "--group", "1", "--after", str(time.time() - 1)], d)
    r, out = run(LIN + ["curated", "s-e", "1"], d)
    check(out.strip().endswith("s-e.clu.stderiv.1"), "a later record (the bare .clu) holds", out)
    r, out = strip(d, base)
    y = np.fromfile(f"{d}/s-es1.dat", np.int16).reshape(-1, 4).astype(np.float64) if r.returncode == 0 else None
    check(r.returncode == 0 and y is not None and np.array_equal(y, x0),
          "NEGATIVE CONTROL: a pointer to the bare .clu (cluster 1): nothing subtracted", out[-800:])
    np.fromfile(f"{d}/s-e.clu.stderiv.1", np.int32).tofile(f"{d}/s-e.clu.other.1")
    os.utime(f"{d}/s-e.clu.other.1", (time.time() + 5, time.time() + 5))
    run(LIN + ["curate", "s-e", "--group", "1", "--after", str(time.time() + 1)], d)
    r, out = run(LIN + ["curated", "s-e", "1"], d)
    check(out.strip().endswith("s-e.clu.other.1"), "(a pointer to another method's .clu recorded)", out)
    r, out = strip(d, base)
    check(r.returncode != 0 and "is not a stage of s-e.clu.stderiv.1" in out and "has stages: fc_cluster" in out,
          "NEGATIVE CONTROL: another method's .clu is not used (warned; no stage -> stops)", out[-800:])


def main():
    import importlib.util
    if importlib.util.find_spec("scipy") is None or importlib.util.find_spec("yaml") is None:
        print("test_curated_pointer: SKIP (scipy or PyYAML not installed)")
        return 0
    import test_subtractspikes_pairfit as PF
    with tempfile.TemporaryDirectory() as d:
        x, times, lab, *_ = PF.recording(7, partners=False)
        Path(f"{d}/s.yaml").write_text(YAML)
        x.tofile(f"{d}/s.dat")
        shutil.copyfile(f"{d}/s.dat", f"{d}/s-e.dat")
        run(LIN + ["record", "s-e", "--parent", "s", "--step", "ndm_extractemg", "--code", "e",
                   "--", "cp", "s.dat", "s-e.dat"], d)
        run(LIN + ["ensure-yaml", "s-e"], d)
        times.astype(np.int64).tofile(f"{d}/s-e.res.stderiv.1")
        np.stack([x[r - PF.PEAK:r - PF.PEAK + PF.NS] for r in times]).tofile(f"{d}/s-e.spk.standard.1")   # raw: what the strip subtracts
        np.r_[2, np.ones(times.size)].astype(np.int32).tofile(f"{d}/s-e.clu.stderiv.1")
        np.r_[lab.max() + 1, lab].astype(np.int32).tofile(f"{d}/s-e.clu.stderiv.1.fc_cluster")
        old = time.time() - 3600
        for f in ("s-e.clu.stderiv.1", "s-e.clu.stderiv.1.fc_cluster"):
            os.utime(f"{d}/{f}", (old, old))
        lineage_part(d)
        gate_part(d)
        strip_part(d, x, times)
    print("test_curated_pointer:", "PASS" if not fails else f"{fails} FAILED")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
