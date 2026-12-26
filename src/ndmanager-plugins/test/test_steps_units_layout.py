#!/usr/bin/env python3
"""The detect -> extract -> PCA -> KlustaKwik steps in a units databank session.

A session of two spike groups, group 2 on probeId 1, a .fil with spikes planted on both groups'
channels.  The same session twice: flat (no databank key) and units (databank: {layout: units,
version: 1}).  In each: ndm_detectspikes, ndm_extractspikes (standard and stderiv_S1),
ndm_extractspikes --allMethods, ndm_alignspikes (re-cut from the session's .fil), ndm_pca, and
ndm_klustakwik when KiloKlustaKwik is found; then ndm_spikecleaner, ndm_denoiseuniform, ndm_stripdat,
ndm_redetectspikes, ndm_pca_multichannel, process_localise and ndm_drifttracker on the untagged
names, ndm_autoklusta (train, then apply) on .clu.<g>.K/.final pairs (when python3 has scikit-learn
), and whether ndm_lfp sees the
groups' spikes
(KILOKLUSTAKWIK_BIN, else KiloKlustaKwik or KiloKlustaKwik_cpu on PATH) -- KiloKlustaKwik is given
the session's base and finds the group's directory and the session's YAML itself.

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
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.join(HERE, "..", "scripts")
sys.path.insert(0, SCRIPTS)
import ndm_resolve_io as cst   # noqa: E402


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
    ("process_medianthreshold", "PROCESS_MEDIANTHRESHOLD_BIN"),
    ("process_alignspikes", "PROCESS_ALIGNSPIKES_BIN"),
    ("process_refeaturize", "PROCESS_REFEATURIZE_BIN"),
    ("process_spikecleaner", "PROCESS_SPIKECLEANER_BIN"),
    ("process_denoiseuniform", "PROCESS_DENOISEUNIFORM_BIN"),
    ("process_medianfilter", "PROCESS_MEDIANFILTER_BIN"))}
if not all(BINS.values()) or not all(os.path.isfile(b) for b in BINS.values()):
    print(f"SKIPPED: engine binaries not found ({BINS})")
    sys.exit(0)
PDT = os.environ.get("PROCESS_DRIFTTRACKER_BIN") or shutil.which("process_drifttracker")
if PDT and not os.path.isfile(PDT):
    PDT = None
PMC = os.environ.get("PROCESS_PCA_MULTICHANNEL_BIN") or shutil.which("process_pca_multichannel")
if PMC and not os.path.isfile(PMC):
    PMC = None
KK = os.environ.get("KILOKLUSTAKWIK_BIN") or shutil.which("KiloKlustaKwik") or shutil.which("KiloKlustaKwik_cpu")
if KK and not os.path.isfile(KK):
    KK = None
# ndm_autoklusta refuses to run without these, in the python3 it runs (the one on PATH)
AK_PY = shutil.which("python3") is not None and subprocess.run(
    ["python3", "-c", "import yaml, numpy, scipy, sklearn"], capture_output=True).returncode == 0

SR, NCH, NS, PEAK = 20000, 8, 32, 11
fails = 0
FULL = {}                     # session dir -> every step's whole output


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
  - name: ndm_alignspikes
    parameters:
      - {{name: maxShift, value: 3, status: Optional}}
      - {{name: minScore, value: 0.0, status: Optional}}
      - {{name: method, value: standard, status: Optional}}
      - {{name: topChannels, value: 0, status: Optional}}
      - {{name: alignSigma, value: 0.0, status: Optional}}
  - name: ndm_spikecleaner
    parameters:
      - {{name: removeFlatChannels, value: 1, status: Optional}}
      - {{name: dryRun, value: 0, status: Optional}}
  - name: ndm_denoiseuniform
    parameters:
      - {{name: uniformityThreshold, value: 0.30, status: Optional}}
      - {{name: minAmplitude, value: 0, status: Optional}}
      - {{name: removeFlat, value: 1, status: Optional}}
      - {{name: dryRun, value: 0, status: Optional}}
  - name: ndm_stripdat
    parameters:
      - {{name: redetectSpikes, value: 'no', status: Optional}}
      - {{name: stripClusters, value: 'default', status: Optional}}
      - {{name: overwrite, value: 'true', status: Optional}}
      - {{name: subtractionMode, value: 'raw', status: Optional}}
      - {{name: botmRidge, value: '1e-3', status: Optional}}
      - {{name: autoStrip, value: 'true', status: Optional}}
      - {{name: qualityTags, value: 'good,great,excellent', status: Optional}}
  - name: ndm_hipass
    parameters:
      - {{name: windowHalfLength, value: 10, status: Optional}}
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
    fil.round().clip(-32768, 32767).astype(np.int16).tofile(os.path.join(d, "s.dat"))   # the stripped .dat's source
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
    steps = [("ndm_detectspikes", []), ("ndm_extractspikes", []),
             ("ndm_extractspikes", ["--method", "stderiv_S1"]),
             ("ndm_extractspikes", ["--allMethods"]),
             ("ndm_alignspikes", []),
             ("ndm_pca", ["--method", "standard"]), ("ndm_pca", ["--method", "stderiv_S1"])]
    # (ndm_refeaturize is not run: on main it fails in process_mergefeatures whatever the layout)
    if KK:
        steps.append(("ndm_klustakwik", []))
    for script, args in steps:
        r = subprocess.run(["bash", os.path.join(SCRIPTS, script), "s"] + args, cwd=d, capture_output=True,
                           text=True, env=env, timeout=600)
        log += f"== {script} {' '.join(args)} rc={r.returncode}\n" + r.stdout[-1500:] + r.stderr[-1500:]
        FULL[d] = FULL.get(d, "") + r.stdout + r.stderr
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
        if PDT:
            os.symlink(os.path.abspath(PDT), os.path.join(bind, "process_drifttracker"))
        if PMC:
            os.symlink(os.path.abspath(PMC), os.path.join(bind, "process_pca_multichannel"))
        if KK:
            os.symlink(os.path.abspath(KK), os.path.join(bind, "KiloKlustaKwik"))
        else:
            print("  skip: KiloKlustaKwik not found; ndm_klustakwik not run")
        env = dict(os.environ)
        env["PATH"] = bind + os.pathsep + os.path.abspath(SCRIPTS) + os.pathsep + env.get("PATH", "")
        scratch = os.path.join(td, "tmp")              # the steps' temporary files (ndm_pca's logs, ...)
        os.makedirs(scratch)
        env["TMPDIR"] = scratch

        flat, units, other, unknown = (os.path.join(td, x) for x in ("flat", "units", "other", "unknown"))
        key = "databank: {layout: units, version: 1}\n"
        make(flat)
        make(units, key)
        okf, logf = run_steps(flat, env)
        oku, logu = run_steps(units, env)
        check(okf and oku, "the steps run in both sessions", (logf if not okf else logu)[-3000:])
        if not (okf and oku):
            return 1
        check(not os.listdir(scratch), "the steps (ndm_pca on every group: its logs) leave nothing in TMPDIR",
              os.listdir(scratch))

        ff, fu = files(flat), files(units)
        top = sorted(n for n in fu if "/" not in n)
        check(top == ["s.dat", "s.fil", "s.yaml"], "the units session keeps only the session-wide files at the top", top)
        g1 = sorted(n for n in fu if n.startswith("units/probe_0001/spk_group_0001/"))
        g2 = sorted(n for n in fu if n.startswith("units/probe_0002/spk_group_0002/"))
        def group_of(n):                   # the group in the name (custody's parse: a stage may follow it)
            return cst.parse_anchor(n.split("/")[-1]).group
        check(len(g1) >= 7 and len(g2) >= 7 and all(group_of(n) == 1 for n in g1)
              and all(group_of(n) == 2 for n in g2) and len(g1) + len(g2) + 3 == len(fu),
              "every group file is in its group's directory: group 1 in probe_0001/spk_group_0001, group 2 (probeId 1) "
              "in probe_0002/spk_group_0002", sorted(fu))
        # (KiloKlustaKwik's .klg log and .model hold its paths and run time: not compared)
        flat_group = sorted(n for n in ff if n not in ("s.dat", "s.fil", "s.yaml") and ".klg." not in n and ".model." not in n)
        same = [n for n in flat_group
                if any(Path(ff[n]).read_bytes() == Path(fu[u]).read_bytes() for u in fu if u.endswith("/" + n))]
        nlog = sum(1 for n in g1 + g2 if ".klg." in n or ".model." in n)
        check(flat_group and same == flat_group and len(flat_group) + nlog == len(g1) + len(g2),
              f"every group file of the units session is byte for byte the flat one's ({len(same)} files)",
              sorted(set(flat_group) - set(same)))
        if KK:
            clus = sorted(n for n in fu if ".clu.standard." in n)
            check(clus == ["units/probe_0001/spk_group_0001/s.clu.standard.1", "units/probe_0002/spk_group_0002/s.clu.standard.2"]
                  and "not found or unreadable" not in FULL.get(units, "")
                  and "[databank] group 2 files: units/probe_0002/spk_group_0002/s.*  session: s.*" in FULL.get(units, "")
                  and "[YAML] s.yaml group 2" in FULL.get(units, "")
                  and all(any(n.endswith(x) for n in g) for g, x in ((g1, "s.klg.1"), (g2, "s.klg.2"))),
                  "KiloKlustaKwik, given the session's base, writes each group's .clu in its directory, the rate from the "
                  "session's YAML", clus)
            # KiloKlustaKwik given the base of a group's files (Klusters' recluster passes one): the session
            # is found from the directory; and a session of its own there (a sub-session with a flat YAML
            # copy beside it) is taken as it is
            gd = os.path.join(units, "units", "probe_0002", "spk_group_0002")
            r = subprocess.run([KK, os.path.join(gd, "s"), "2", "-Method", "standard"],
                               cwd=units, capture_output=True, text=True, timeout=300)
            check(r.returncode == 0 and f"session: {os.path.join(units, 's')}.*" in r.stderr
                  and f"[YAML] {os.path.join(units, 's')}.yaml group 2" in r.stderr,
                  "KiloKlustaKwik given a group's base finds the session's YAML three levels up", r.stderr[-800:])
            shutil.copyfile(os.path.join(gd, "s.fet.standard.2"), os.path.join(gd, "t.fet.standard.2"))
            with open(os.path.join(units, "s.yaml")) as fh, open(os.path.join(gd, "t.yaml"), "w") as out:
                out.write(fh.read().replace("databank: {layout: units, version: 1}", "databank: {layout: flat, version: 1}"))
            r = subprocess.run([KK, os.path.join(gd, "t"), "2", "-Method", "standard"],
                               cwd=units, capture_output=True, text=True, timeout=300)
            check(r.returncode == 0 and "[databank]" not in r.stderr and os.path.isfile(os.path.join(gd, "t.clu.standard.2"))
                  and f"[YAML] {os.path.join(gd, 't')}.yaml group 2" in r.stderr,
                  "a sub-session with its own flat YAML beside the group's files: its bases are its own", r.stderr[-800:])

        # ndm_subcluster_unmatched on a shadowmark of group 1 (its largest cluster as the unmatched bin):
        # its sandbox KiloKlustaKwik run reads a flat copy of the YAML in a units session
        if KK:
            sublog = {}
            for d in (flat, units):
                where = os.path.join(d, "units/probe_0001/spk_group_0001") if d == units else d
                ids = np.fromfile(os.path.join(where, "s.clu.standard.1"), np.int32)[1:]
                big = int(np.bincount(ids).argmax())
                with open(os.path.join(where, "s.shadowmark.standard.1"), "w") as fh:
                    fh.write(f"unmatched_id {big}\nn_unmatched {int(np.count_nonzero(ids == big))}\n")
                r = subprocess.run(["bash", os.path.join(SCRIPTS, "ndm_subcluster_unmatched"), "s", "1"], cwd=d,
                                   capture_output=True, text=True, env=env, timeout=300)
                sublog[d] = (r.returncode, r.stdout + r.stderr)
            cf = Path(os.path.join(flat, "s.clu.standard.1")).read_bytes()
            cu = Path(os.path.join(units, "units/probe_0001/spk_group_0001/s.clu.standard.1")).read_bytes()
            check(sublog[flat][0] == 0 and sublog[units][0] == 0 and cf == cu
                  and os.path.isfile(os.path.join(units, "units/probe_0001/spk_group_0001/s.clu.standard.1.bak-sub"))
                  and not os.path.exists(os.path.join(units, "s-unmatched-1.yaml"))
                  and "not found or unreadable" not in sublog[units][1],
                  "ndm_subcluster_unmatched: the group's .clu re-clustered in its directory, the flat run's bytes; its "
                  "sandbox read a flat copy of the YAML, removed after", sublog[units][1][-1500:])

        # ndm_autoklusta: train on (K, final) .clu pairs, then apply -- the .clu.<g>.<label> files, the
        # features and the split candidates in each group's directory
        if KK and AK_PY:
            ak = {}
            for d in (flat, units):
                ak[d] = ""
                for g, gdir in ((1, "units/probe_0001/spk_group_0001"), (2, "units/probe_0002/spk_group_0002")):
                    where = os.path.join(d, gdir) if d == units else d
                    for t in ("fet", "res", "spk"):
                        shutil.copyfile(os.path.join(where, f"s.{t}.standard.{g}"), os.path.join(where, f"s.{t}.{g}"))
                    clu = np.fromfile(os.path.join(where, f"s.clu.standard.{g}"), np.int32)
                    clu.tofile(os.path.join(where, f"s.clu.{g}.K"))
                    cur = clu.copy()
                    cur[1:][cur[1:] == 3] = 2                     # the "curator" merged cluster 3 into 2
                    cur.tofile(os.path.join(where, f"s.clu.{g}.final"))
                base_yaml = Path(os.path.join(d, "s.yaml")).read_text()
                for mode in ("train", "apply"):
                    with open(os.path.join(d, "s.yaml"), "w") as fh:
                        fh.write(base_yaml + f"""  - name: ndm_autoklusta
    parameters:
      - {{name: mode, value: {mode}, status: Optional}}
      - {{name: rawCluExt, value: K, status: Optional}}
      - {{name: curatedCluExt, value: final, status: Optional}}
      - {{name: outCluExt, value: auto, status: Optional}}
      - {{name: modelPath, value: {os.path.join(d, 'ak.model')}, status: Optional}}
      - {{name: curationLog, value: {os.path.join(d, 'ak.log')}, status: Optional}}
""")
                    r = subprocess.run(["bash", os.path.join(SCRIPTS, "ndm_autoklusta"), "s"], cwd=d,
                                       capture_output=True, text=True, env=env, timeout=600)
                    ak[d] += f"== {mode} rc={r.returncode}\n" + (r.stdout + r.stderr)[-1500:]
                with open(os.path.join(d, "s.yaml"), "w") as fh:
                    fh.write(base_yaml)
            outs = [f"s.clu.{g}.auto" for g in (1, 2)]
            fu2 = files(units)
            stray = [n for n in fu2 if "/" not in n and (".clu." in n or ".split_candidates." in n)]
            same_auto = [n for n in outs if any(u.endswith("/" + n) and "/spk_group_" in u
                                                and Path(fu2[u]).read_bytes() == Path(os.path.join(flat, n)).read_bytes()
                                                for u in fu2)]
            check("rc=1" not in ak[flat] + ak[units] and "rc=2" not in ak[units] and "train: 2 group(s)" in ak[units]
                  and same_auto == outs and not stray,
                  "ndm_autoklusta: trained on each group's .clu.<g>.K/.final in its directory, the applied .clu.<g>.auto "
                  "there, the flat run's bytes; nothing at the top", ak[units][-2500:] + "\n--- flat ---\n" + ak[flat][-800:])
        elif not KK:
            print("  skip: KiloKlustaKwik not found; ndm_autoklusta not run")
        else:
            print("  skip: python3 lacks one of pyyaml numpy scipy scikit-learn; ndm_autoklusta not run")

        # the steps that work on the untagged legacy names (<base>.res.<g>, <base>.spk.<g>)
        logs = {}
        for d in (flat, units):
            logs[d] = ""
            for g, gdir in ((1, "units/probe_0001/spk_group_0001"), (2, "units/probe_0002/spk_group_0002")):
                where = os.path.join(d, gdir) if d == units else d
                for t in ("res", "spk"):
                    shutil.copyfile(os.path.join(where, f"s.{t}.standard.{g}"), os.path.join(where, f"s.{t}.{g}"))
            for script in ("ndm_spikecleaner", "ndm_denoiseuniform"):
                r = subprocess.run(["bash", os.path.join(SCRIPTS, script), "s"], cwd=d, capture_output=True, text=True,
                                   env=env, timeout=300)
                logs[d] += f"== {script} rc={r.returncode}\n" + (r.stdout + r.stderr)[-1200:]
        legacy = [f"s.{t}.{g}" for g in (1, 2) for t in ("res", "spk")]

        def same_legacy(names):
            fu2 = files(units)
            return [n for n in names if any(u.endswith("/" + n) and "/spk_group_" in u
                                            and Path(fu2[u]).read_bytes() == Path(os.path.join(flat, n)).read_bytes()
                                            for u in fu2)]
        check(same_legacy(legacy) == legacy and "rc=0" in logs[units] and "rc=1" not in logs[units],
              "ndm_spikecleaner and ndm_denoiseuniform on the untagged names: in each group's directory, the flat run's bytes",
              logs[units][-1500:])

        # ndm_stripdat (the sorted units subtracted from the session's .dat) and ndm_redetectspikes (spikes
        # detected again in it, merged into the group's files)
        for d in (flat, units):
            for g, gdir in ((1, "units/probe_0001/spk_group_0001"), (2, "units/probe_0002/spk_group_0002")):
                where = os.path.join(d, gdir) if d == units else d
                src = os.path.join(where, f"s.clu.standard.{g}")
                if os.path.isfile(src):
                    shutil.copyfile(src, os.path.join(where, f"s.clu.{g}"))
            logs[d] = ""
            for script in ("ndm_stripdat", "ndm_redetectspikes"):
                r = subprocess.run(["bash", os.path.join(SCRIPTS, script), "s"], cwd=d, capture_output=True, text=True,
                                   env=env, timeout=600)
                logs[d] += f"== {script} rc={r.returncode}\n" + (r.stdout + r.stderr)[-1500:]
        clean_f = os.path.join(flat, "s-s1.dat")         # lineage naming: s with round 1 subtracted
        clean_u = os.path.join(units, "s-s1.dat")
        check(os.path.isfile(clean_u) and Path(clean_u).read_bytes() == Path(clean_f).read_bytes()
              and "rc=0" in logs[units] and "rc=1" not in logs[units] and "rc=1" not in logs[flat],
              "ndm_stripdat: the units session's s-s1.dat (at the top) is the flat one's -- the group's .res, .spk "
              "and .clu read from its directory", logs[units][-2000:] + logs[flat][-800:])
        # a group with no new spike and no .clu keeps none: raw mode leaves nothing of group 1 to detect
        merged = legacy + [f"s.clu.{g}" for g in (1, 2) if os.path.exists(os.path.join(flat, f"s.clu.{g}"))]
        check(same_legacy(merged) == merged,
              "ndm_redetectspikes: the new spikes merged into each group's .res, .spk, .clu in its directory, "
              "the flat run's bytes", sorted(set(merged) - set(same_legacy(merged))))

        # ndm_pca_multichannel on the untagged names (the merged .spk/.res above), every group: it
        # reads the group count, each group's channels, window and features from the session YAML
        if PMC:
            penv = dict(env)
            for d in (flat, units):
                logs[d] = ""
                r = subprocess.run(["bash", os.path.join(SCRIPTS, "ndm_pca_multichannel"), "s"], cwd=d,
                                   capture_output=True, text=True, env=penv, timeout=600)
                logs[d] += f"== ndm_pca_multichannel rc={r.returncode}\n" + (r.stdout + r.stderr)[-1500:]
            fm = [f"s.fetM.{g}" for g in (1, 2)]
            check(same_legacy(fm) == fm and not any(".fetM." in n for n in files(units) if "/" not in n),
                  "ndm_pca_multichannel: each group's .fetM from its .spk and .res, in its directory, the flat run's bytes",
                  logs[units][-1500:] + "\n--- flat ---\n" + logs[flat][-600:])
        else:
            print("  skip: process_pca_multichannel not found; ndm_pca_multichannel not run")

        # ndm_decomposecollisions on the sorted groups, and ndm_localise on the untagged names
        def run_both(script, *args):
            out = {}
            for d in (flat, units):
                r = subprocess.run(["bash", os.path.join(SCRIPTS, script), "s"] + list(args), cwd=d,
                                   capture_output=True, text=True, env=env, timeout=600)
                out[d] = (r.returncode, (r.stdout + r.stderr)[-1500:])
            return out
        # (ndm_decomposecollisions is not run: on this session it finds fewer than two templates
        # whatever the layout, and writes nothing -- found on main, not fixed here)
        # process_localise.py on the untagged names, given the site count (ndm_localise counts an inline
        # channel list as 0 sites whatever the layout -- found on main, not fixed here)
        lo = {}
        for d in (flat, units):
            lo[d] = ""
            for g in (1, 2):
                gbase = cst.session_of_base(os.path.join(d, "s")).group_base(g)
                r = subprocess.run([sys.executable, os.path.join(SCRIPTS, "process_localise.py"), "--session", "s",
                                    "--param-file", "s.yaml", "--group", str(g), "--n-sites", "4", "--n-samples", str(NS),
                                    "--sampling-rate", str(SR), "--method", "monopole", "--cluster-filter", "all",
                                    "--output", os.path.relpath(gbase, d) + f".loc.{g}"],
                                   cwd=d, capture_output=True, text=True, env=env, timeout=300)
                lo[d] += f"== group {g} rc={r.returncode}\n" + (r.stdout + r.stderr)[-600:]
        loc = [f"s.loc.{g}" for g in (1, 2)]
        check("rc=1" not in lo[flat] + lo[units] and same_legacy(loc) == loc and os.path.isfile(os.path.join(units, "s.loc.yaml")),
              "process_localise: each group's .spk and .clu read from its directory, its .loc there, the flat run's bytes; "
              "the .loc.yaml summary at the session", lo[flat][-700:] + "\n--- units ---\n" + lo[units][-700:])

        # the drift steps: ndm_drifttracker runs on the untagged names; the Python drift processes,
        # which need probe geometry and curated units, are checked for where they look
        if PDT:
            o = run_both("ndm_drifttracker")
            dt = [f"s.clu.{g}.drift" for g in (1, 2) if os.path.exists(os.path.join(flat, f"s.clu.{g}"))]
            check(o[flat][0] == 0 and o[units][0] == 0, "ndm_drifttracker exits 0 when it wrote its files", (o[flat][0], o[units][0]))
            check(same_legacy(dt) == dt and "wrote units/probe_0002/spk_group_0002/s.clu.2.drift" in o[units][1],
                  "ndm_drifttracker: each group's .clu.<g>.drift in its directory, the flat run's bytes", o[units][1])
        else:
            print("  skip: process_drifttracker not found; ndm_drifttracker not run")
        sys.path.insert(0, SCRIPTS)
        import process_driftcorrect as pdc                 # noqa: E402
        import process_estimatedrift as ped                # noqa: E402
        ub = os.path.join(units, "s")
        g2 = os.path.join(units, "units", "probe_0002", "spk_group_0002", "s")
        r = pdc.resolve_spk_path(ub, 2)
        check(ped.group_base(ub, 2) == g2 and pdc.group_base(ub, 2) == g2 and r is not None
              and r[0].startswith(g2 + ".spk.") and pdc.output_spk_path(ub, 2, False) == g2 + ".spkC.2",
              "process_estimatedrift / process_driftcorrect look for group 2's files in probe_0002/spk_group_0002",
              (ped.group_base(ub, 2), r))

        # NEGATIVE CONTROL: a change the comparison must see
        make(other, key, ns1=40)
        oko, logo = run_steps(other, env)
        a = Path(os.path.join(units, "units/probe_0001/spk_group_0001/s.spk.standard.1")).read_bytes()
        b = Path(os.path.join(other, "units/probe_0001/spk_group_0001/s.spk.standard.1")).read_bytes() if oko else b""
        check(oko and a != b, "NEGATIVE CONTROL: group 1 with nSamples 40 gives another .spk", logo[-1500:])

        # ndm_lfp looks for spikes (to strip them from the .dat first) in every group's directory:
        # a stub ndm_stripdat says whether it was called (process_resample is a stub too)
        lenv = dict(env)
        lbin = os.path.join(td, "lfpbin")
        os.makedirs(lbin)
        for stub, body in (("ndm_stripdat", "echo STUB-STRIPDAT\nexit 1"), ("process_resample", "exit 0")):
            with open(os.path.join(lbin, stub), "w") as fh:
                fh.write("#!/bin/bash\n" + body + "\n")
            os.chmod(os.path.join(lbin, stub), 0o755)
        lenv["PATH"] = lbin + os.pathsep + env["PATH"]
        lfp = {}
        for name, key_, spikes in (("lfp_units", key, True), ("lfp_units_none", key, False), ("lfp_flat", "", True)):
            d = os.path.join(td, name)
            os.makedirs(os.path.join(d, "units", "probe_0001", "spk_group_0001"))
            with open(os.path.join(d, "s.yaml"), "w") as fh:
                fh.write(key_ + "acquisitionSystem: {nBits: 16, nChannels: 4, samplingRate: 20000}\n"
                         "spikeDetection:\n  channelGroups:\n    - channels: [0, 1, 2, 3]\n"
                         "programs:\n  - name: ndm_lfp\n    parameters:\n"
                         "      - {name: samplingRate, value: 1250, status: Mandatory}\n")
            Path(os.path.join(d, "s.dat")).write_bytes(bytes(8000))
            if spikes:
                open(os.path.join(d, "units/probe_0001/spk_group_0001/s.spk.1" if key_ else "s.spk.1"), "wb").close()
            r = subprocess.run(["bash", os.path.join(SCRIPTS, "ndm_lfp"), "s"], cwd=d, capture_output=True, text=True,
                               env=lenv, timeout=120)
            lfp[name] = "STUB-STRIPDAT" in r.stdout + r.stderr
        check(lfp == {"lfp_units": True, "lfp_units_none": False, "lfp_flat": True},
              "ndm_lfp: a group's .spk in its directory means the spikes are stripped first; none, not", lfp)

        # a layout version not known
        make(unknown, "databank: {layout: units, version: 9}\n")
        r = subprocess.run(["bash", os.path.join(SCRIPTS, "ndm_detectspikes"), "s"], cwd=unknown, capture_output=True,
                           text=True, env=env, timeout=120)
        check(r.returncode != 0 and "version 9 is not known" in r.stderr + r.stdout
              and sorted(files(unknown)) == ["s.dat", "s.fil", "s.yaml"],
              "a layout version not known: the step refuses and writes nothing", (r.stdout + r.stderr)[-800:])
    finally:
        shutil.rmtree(td, ignore_errors=True)
        print("FAILED" if fails else "PASSED", f"({fails} failure(s))" if fails else "")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
