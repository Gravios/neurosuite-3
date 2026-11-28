#!/usr/bin/env python3
"""The detect -> extract -> PCA steps in a units databank session.

A session of two spike groups, group 2 on probeId 1, a .fil with spikes planted on both groups'
channels.  The same session twice: flat (no databank key) and units (databank: {layout: units,
version: 1}).  In each: ndm_detectspikes, ndm_extractspikes (standard and stderiv_S1),
ndm_extractspikes --allMethods, and ndm_pca (with the PCA binaries).

  - in the units session every group file is under units/probe_<id+1>/spk_group_<g>/ (group 2 under
    probe_0002) and none at the top; the session-wide files are where they were;
  - every group file of the units session is byte for byte the flat one's at the same name: the
    steps read the session's .fil and YAML and their own group's files;
  - NEGATIVE CONTROL: the comparison sees a difference -- the units session run with group 1's
    nSamples changed gives another .spk;
  - a session naming a layout version not known: the steps refuse, nothing written.

Runs the real scripts and engines (PROCESS_*_BIN from ctest, else PATH); SKIPPED without them.
"""
import os
import shutil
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
    ("process_extractspikes_stderiv", "PROCESS_EXTRACTSPIKES_STDERIV_BIN"),
    ("process_pca", "PROCESS_PCA_BIN"),
    ("process_mergefeatures", "PROCESS_MERGEFEATURES_BIN"),
    ("process_pca_stderiv", "PROCESS_PCA_STDERIV_BIN"),
    ("process_medianthreshold", "PROCESS_MEDIANTHRESHOLD_BIN"))}
if not all(BINS.values()) or not all(os.path.isfile(b) for b in BINS.values()):
    print(f"SKIPPED: engine binaries not found ({BINS})")
    sys.exit(0)

SR, NCH, NS, PEAK = 20000, 8, 32, 11
fails = 0


def check(ok, what, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what + ("" if ok else f"\n        {detail}"))
    fails += not ok


def yaml_text(databank="", ns1=NS):
    return f"""{databank}acquisitionSystem: {{nBits: 16, nChannels: {NCH}, samplingRate: {SR}}}
spikeDetection:
  channelGroups:
    - channels: [0, 1, 2, 3]
      nSamples: {ns1}
      peakSampleIndex: {PEAK}
      nFeatures: 3
    - channels: [4, 5, 6, 7]
      nSamples: {NS}
      peakSampleIndex: {PEAK}
      nFeatures: 3
      probeId: 1
programs:
  - name: ndm_detectspikes
    parameters:
      - {{name: method, value: standard, status: Optional}}
      - {{name: thresholdFactor, value: 1.5, status: Optional}}
      - {{name: refractoryPeriod, value: 25, status: Optional}}
      - {{name: peakSearchLength, value: 50, status: Optional}}
      - {{name: start, value: 0, status: Optional}}
      - {{name: duration, value: 5, status: Optional}}
  - name: ndm_extractspikes
    parameters:
      - {{name: method, value: standard, status: Optional}}
      - {{name: noiseWindows, value: 100, status: Optional}}
      - {{name: dedupSamples, value: 0, status: Optional}}
"""


def make(d, databank="", ns1=NS):
    os.makedirs(d)
    rng = np.random.default_rng(11)
    n = 200000
    fil = rng.normal(0, 25, (n, NCH))
    t = np.arange(-10, 22)
    w = -2500 * np.exp(-0.5 * (t / 2.0) ** 2) + 700 * np.exp(-0.5 * ((t - 7) / 3.0) ** 2)
    for g, chans in ((1, range(4)), (2, range(4, 8))):
        for c in rng.choice(np.arange(2000, n - 2000, 50), 300, replace=False):
            for k, ch in enumerate(chans):
                fil[c - 10:c + 22, ch] += w * (1.0, 0.7, 0.45, 0.25)[k if g == 1 else 3 - k]
    fil.round().clip(-32768, 32767).astype(np.int16).tofile(os.path.join(d, "s.fil"))
    with open(os.path.join(d, "s.yaml"), "w") as fh:
        fh.write(yaml_text(databank, ns1))


def files(d):
    out = {}
    for root, _, fs in os.walk(d):
        for f in fs:
            out[os.path.relpath(os.path.join(root, f), d)] = os.path.join(root, f)
    return out


def run_steps(d, env):
    log = ""
    for script, args in (("ndm_detectspikes", []), ("ndm_extractspikes", []),
                         ("ndm_extractspikes", ["--method", "stderiv_S1"]),
                         ("ndm_extractspikes", ["--allMethods"]),
                         ("ndm_pca", ["--method", "standard"]), ("ndm_pca", ["--method", "stderiv_S1"])):
        r = subprocess.run(["bash", os.path.join(SCRIPTS, script), "s"] + args, cwd=d, capture_output=True,
                           text=True, env=env, timeout=600)
        log += f"== {script} {' '.join(args)} rc={r.returncode}\n" + r.stdout[-1500:] + r.stderr[-1500:]
        if r.returncode != 0:
            return False, log
    return True, log


def main():
    td = tempfile.mkdtemp()
    try:
        bind = os.path.join(td, "bin")
        os.makedirs(bind)
        for name, path in BINS.items():
            os.symlink(os.path.abspath(path), os.path.join(bind, name))
        with open(os.path.join(bind, "xpathReader"), "w") as fh:
            fh.write("#!/bin/bash\necho stub\n")
        os.chmod(os.path.join(bind, "xpathReader"), 0o755)
        env = dict(os.environ)
        env["PATH"] = bind + os.pathsep + os.path.abspath(SCRIPTS) + os.pathsep + env.get("PATH", "")

        flat, units, other, unknown = (os.path.join(td, x) for x in ("flat", "units", "other", "unknown"))
        key = "databank: {layout: units, version: 1}\n"
        make(flat)
        make(units, key)
        okf, logf = run_steps(flat, env)
        oku, logu = run_steps(units, env)
        check(okf and oku, "the steps run in both sessions", (logf if not okf else logu)[-3000:])
        if not (okf and oku):
            return 1

        ff, fu = files(flat), files(units)
        top = sorted(n for n in fu if "/" not in n)
        check(top == ["s.fil", "s.yaml"], "the units session keeps only the session-wide files at the top", top)
        g1 = sorted(n for n in fu if n.startswith("units/probe_0001/spk_group_0001/"))
        g2 = sorted(n for n in fu if n.startswith("units/probe_0002/spk_group_0002/"))
        check(len(g1) >= 7 and len(g2) >= 7 and all(n.split("/")[-1].endswith(".1") for n in g1)
              and all(n.split("/")[-1].endswith(".2") for n in g2) and len(g1) + len(g2) + 2 == len(fu),
              "every group file is in its group's directory: group 1 in probe_0001/spk_group_0001, group 2 (probeId 1) "
              "in probe_0002/spk_group_0002", sorted(fu))
        flat_group = sorted(n for n in ff if n not in ("s.fil", "s.yaml"))
        same = [n for n in flat_group
                if any(open(ff[n], "rb").read() == open(fu[u], "rb").read() for u in fu if u.endswith("/" + n))]
        check(flat_group and same == flat_group and len(flat_group) == len(g1) + len(g2),
              f"every group file of the units session is byte for byte the flat one's ({len(same)} files)",
              sorted(set(flat_group) - set(same)))

        # NEGATIVE CONTROL: a change the comparison must see
        make(other, key, ns1=40)
        oko, logo = run_steps(other, env)
        a = open(os.path.join(units, "units/probe_0001/spk_group_0001/s.spk.standard.1"), "rb").read()
        b = open(os.path.join(other, "units/probe_0001/spk_group_0001/s.spk.standard.1"), "rb").read() if oko else b""
        check(oko and a != b, "NEGATIVE CONTROL: group 1 with nSamples 40 gives another .spk", logo[-1500:])

        # a layout version not known
        make(unknown, "databank: {layout: units, version: 9}\n")
        r = subprocess.run(["bash", os.path.join(SCRIPTS, "ndm_detectspikes"), "s"], cwd=unknown, capture_output=True,
                           text=True, env=env, timeout=120)
        check(r.returncode != 0 and "version 9 is not known" in r.stderr + r.stdout
              and sorted(files(unknown)) == ["s.fil", "s.yaml"],
              "a layout version not known: the step refuses and writes nothing", (r.stdout + r.stderr)[-800:])
    finally:
        shutil.rmtree(td, ignore_errors=True)
        print("FAILED" if fails else "PASSED", f"({fails} failure(s))" if fails else "")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
