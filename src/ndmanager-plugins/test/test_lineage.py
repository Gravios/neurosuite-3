#!/usr/bin/env python3
"""
Signal bases and the lineage record (ndm_lineage), and ndm_stripdat over two
rounds with them.

  - grammar: rat01-e, rat01-es1, rat01-es1s2 parse to the root and their
    codes; a session name with '-' and digits is a root; strip-target adds the
    next round; NEGATIVE CONTROL: a name ending in '-e' with no session root
    before it is a root itself.
  - record / show / current / ensure-yaml.
  - ndm_stripdat on s-e (EMG-cleaned stand-in): writes s-es1.dat in place
    (s-e.dat is gone), byte for byte process_subtractspikes' copying output;
    round 2 on s-es1 writes s-es1s2.dat from the round-2 sort under s-es1.*;
    at most the raw and one cleaned recording are on disk after each step;
    the steps are in s.lineage.  NEGATIVE CONTROL: on the raw session it
    copies (s.dat stays) and writes s-s1.dat.
  - current refuses while an interrupted in-place step's .partial exists.
  - replay: with only s.dat left, ndm_lineage replay s-es1s2 rebuilds it byte
    for byte.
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

LINEAGE = os.path.join(SCRIPTS, "ndm_lineage")
ENV = dict(os.environ, PATH=SCRIPTS + os.pathsep + os.environ.get("PATH", ""))
fails = 0


def check(ok, what, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    if not ok and detail:
        print("        " + detail.replace("\n", "\n        ")[-1500:])
    fails += not ok


def lin(*a, cwd=None):
    r = subprocess.run([sys.executable, LINEAGE, *a], capture_output=True, text=True, cwd=cwd, env=ENV)
    return r.returncode, r.stdout.strip(), r.stderr.strip()


YAML = """acquisitionSystem: {nChannels: 4, samplingRate: 32552, nBits: 16}
spikeDetection:
  channelGroups:
    - channels: [0, 1, 2, 3]
      nSamples: 42
      peakSampleIndex: 20
programs:
  - name: ndm_stripdat
    parameters:
      - {name: subtractionMode, value: model, status: Optional}
      - {name: autoStrip, value: 'false', status: Optional}
"""


def dats(d):
    return sorted(f for f in os.listdir(d) if f.endswith(".dat"))


def write_sort(d, base, x, times, lab):
    times.astype(np.int64).tofile(f"{d}/{base}.res.1")
    np.stack([x[r - PF.PEAK:r - PF.PEAK + PF.NS] for r in times]).tofile(f"{d}/{base}.spk.1")
    np.concatenate([[lab.max() + 1], lab]).astype(np.int32).tofile(f"{d}/{base}.clu.1")


def stripdat(d, base):
    return subprocess.run(["bash", os.path.join(SCRIPTS, "ndm_stripdat"), base], cwd=d,
                          capture_output=True, text=True, env=ENV)


def main():
    import importlib.util
    if importlib.util.find_spec("scipy") is None or importlib.util.find_spec("yaml") is None:
        print("test_lineage: SKIP (scipy or PyYAML not installed)")
        return 0

    print("grammar")
    with tempfile.TemporaryDirectory() as d:
        for n in ("rat01", "sirotaA-jg-000005-20120316"):
            Path(f"{d}/{n}.yaml").write_text("{}\n")
        cases = {"rat01": "rat01", "rat01-e": "rat01 e", "rat01-es1": "rat01 e s1",
                 "rat01-es1s2": "rat01 e s1 s2", "rat01-s1": "rat01 s1",
                 "sirotaA-jg-000005-20120316": "sirotaA-jg-000005-20120316",
                 "sirotaA-jg-000005-20120316-es1": "sirotaA-jg-000005-20120316 e s1"}
        got = {k: lin("parse", f"{d}/{k}")[1].replace(d + "/", "") for k in cases}
        check(got == cases, "rat01, rat01-e, -es1, -es1s2, -s1 and a dashed session name parse", str(got))
        check(lin("strip-target", f"{d}/rat01-e")[1].endswith("rat01-es1")
              and lin("strip-target", f"{d}/rat01-es1")[1].endswith("rat01-es1s2")
              and lin("strip-target", f"{d}/rat01")[1].endswith("rat01-s1"),
              "strip-target adds the next round")
        rc, _, err = lin("strip-target", f"{d}/rat01-es1", "1")
        check(rc == 1 and "already" in err, "strip-target refuses a round the base already has")
        check(lin("parse", f"{d}/other-e")[1].endswith("other-e"),
              "NEGATIVE CONTROL: other-e with no session 'other' is a root")
        check(lin("child", f"{d}/rat01-e", "q")[0] == 1, "NEGATIVE CONTROL: 'q' is not a code")
        rc, _, err = lin("record", f"{d}/rat01-e", "--parent", f"{d}/rat01", "--step", "x", "--code", "e",
                         "--param", "method")
        check(rc == 1 and "not name=value" in err and "Traceback" not in err,
              "record --param without '=': refused with a message", err)
        os.makedirs(f"{d}/sub")
        Path(f"{d}/rat01.clu.1").write_text("1\n")
        rc, _, err = lin("record", "../rat01-e", "--parent", "../rat01", "--step", "x", "--code", "e",
                         "--input", "../rat01.clu.1", "--param", "method=a", cwd=f"{d}/sub")
        import yaml
        ent = [e for e in yaml.safe_load(Path(f"{d}/rat01.lineage").read_text()) if e["base"] == "rat01-e"]
        check(rc == 0 and ent and list(ent[-1]["inputs"]) == ["rat01.clu.1"],
              "record from another directory: the input is named relative to the session",
              err + str(ent and ent[-1]["inputs"]))

    print("ndm_stripdat over two rounds")
    with tempfile.TemporaryDirectory() as d:
        x, times, lab, host, plag, pcl = PF.recording(11)
        Path(f"{d}/s.yaml").write_text(YAML)
        x.tofile(f"{d}/s.dat")
        # the EMG step, stood in for by a copy (recorded with the command that makes it)
        shutil.copyfile(f"{d}/s.dat", f"{d}/s-e.dat")
        rc, _, err = lin("record", "s-e", "--parent", "s", "--step", "ndm_extractemg", "--code", "e",
                         "--", "cp", "s.dat", "s-e.dat", cwd=d)
        check(rc == 0 and lin("ensure-yaml", "s-e", cwd=d)[1] == "s-e.yaml" and os.readlink(f"{d}/s-e.yaml") == "s.yaml",
              "record e; s-e.yaml links to s.yaml", err)
        write_sort(d, "s-e", x, times, lab)
        # what process_subtractspikes writes copying, for comparison
        ref = subprocess.run([sys.executable, os.path.join(SCRIPTS, "process_subtractspikes"), "-n", "4", "-b", "16",
                              "-s", "32552", "--subtraction-mode", "model", "--botm-ridge", "1e-3",
                              f"{d}/s-e.dat", f"{d}/ref.x", f"{d}/s-e.res.1:{d}/s-e.spk.1:{d}/s-e.clu.1:0,1,2,3:42:20:-:-"],
                             capture_output=True, text=True)
        ref1 = Path(f"{d}/ref.x").read_bytes()
        os.remove(f"{d}/ref.x")
        Path(f"{d}/s-e.fil").write_text("round 1's filtered signal")
        r = stripdat(d, "s-e")
        out1_ok = os.path.exists(f"{d}/s-es1.dat") and Path(f"{d}/s-es1.dat").read_bytes() == ref1
        check(r.returncode == 0 and ref.returncode == 0 and out1_ok and not os.path.exists(f"{d}/s-e.dat"),
              "round 1: s-e.dat became s-es1.dat in place, byte for byte the copying output",
              r.stdout[-800:] + r.stderr[-800:])
        check(dats(d) == ["s-es1.dat", "s.dat"], f"two recordings on disk: {dats(d)}")
        import yaml
        e1 = [e for e in yaml.safe_load(Path(f"{d}/s.lineage").read_text()) if e["base"] == "s-es1"][-1]
        check(not os.path.exists(f"{d}/s-e.fil") and e1["params"].get("retiredFil") == "s-e.fil",
              "in place: s-e.fil removed (retireFil) and recorded", str(e1["params"]))
        r = stripdat(d, "s-e")
        check(r.returncode != 0 and "subtracted in place" in r.stdout + r.stderr
              and "overwrite=true" not in r.stdout + r.stderr,
              "round 1 again on s-e: says it was subtracted in place (overwrite cannot apply)",
              r.stdout[-800:] + r.stderr[-800:])
        # redo round 1 as the message says: remove the newer recording, replay its input, strip again
        keep = Path(f"{d}/s-es1.dat").read_bytes()
        rc, out, err = lin("replay", "s-e", cwd=d)
        check(rc == 0 and "s-es1.dat is on disk too" in out and "more than two recordings" in out,
              "replay s-e with s-es1.dat still on disk: warns of more than two recordings", out[-400:] + err[-300:])
        os.remove(f"{d}/s-e.dat"); os.remove(f"{d}/s-es1.dat")
        rc, out, err = lin("replay", "s-e", cwd=d)
        check(rc == 0 and "more than two" not in out and dats(d) == ["s-e.dat", "s.dat"],
              "NEGATIVE CONTROL: with s-es1.dat removed first: no warning, two recordings", out[-400:] + err[-300:])
        r = stripdat(d, "s-e")
        ents = [e for e in yaml.safe_load(Path(f"{d}/s.lineage").read_text()) if e["base"] == "s-es1"]
        rc, shown, _ = lin("show", "s-es1", cwd=d)
        check(r.returncode == 0 and Path(f"{d}/s-es1.dat").read_bytes() == keep and len(ents) == 2
              and ents[-1].get("remade") == 1 and "remade" not in ents[0] and "made again (1 earlier record(s))" in shown,
              "round 1 redone: the same recording; the second record says it was made again, and show does",
              shown + r.stdout[-400:] + r.stderr[-400:])
        # round 2: the hidden partners, sorted under s-es1
        pt = times[host] + plag
        o = np.argsort(pt, kind="stable")
        y1 = np.fromfile(f"{d}/s-es1.dat", np.int16).reshape(-1, 4)
        write_sort(d, "s-es1", y1, pt[o], pcl[o].astype(np.int32))
        # round 2 curated as a stage (r1, as fiber-rounds writes it); the .clu itself holds only
        # cluster 1, which the default strips nothing of
        os.rename(f"{d}/s-es1.clu.1", f"{d}/s-es1.clu.1.r1")
        np.r_[1, np.ones(len(pt), np.int32)].astype(np.int32).tofile(f"{d}/s-es1.clu.1")
        Path(f"{d}/s.yaml").write_text(YAML + "      - {name: cluStage, value: rr, status: Optional}\n")
        r = stripdat(d, "s-es1")
        check(r.returncode != 0 and "cluStage rr" in r.stdout + r.stderr and os.path.exists(f"{d}/s-es1.dat"),
              "cluStage names a stage that is not there: stops, nothing subtracted", r.stdout[-600:] + r.stderr[-600:])
        Path(f"{d}/s.yaml").write_text(YAML + "      - {name: cluStage, value: r1, status: Optional}\n")
        r = stripdat(d, "s-es1")
        check("clusters from s-es1.clu.1.r1" in r.stdout + r.stderr, "cluStage r1: the stage's clusters are read",
              r.stdout[-600:] + r.stderr[-600:])
        check(r.returncode == 0 and dats(d) == ["s-es1s2.dat", "s.dat"],
              f"round 2: s-es1.dat became s-es1s2.dat ({dats(d)})", r.stdout[-800:] + r.stderr[-800:])
        y2 = np.fromfile(f"{d}/s-es1s2.dat", np.int16).reshape(-1, 4).astype(np.float64)
        w = np.concatenate([np.arange(t - 10, t + 10) for t in pt])
        rms1 = np.sqrt((y1[w].astype(np.float64) ** 2).mean())
        rms2 = np.sqrt((y2[w] ** 2).mean())
        check(rms2 < 0.5 * rms1, f"round 2 removed the partners (RMS at them {rms1:.0f} -> {rms2:.0f})")
        rc, shown, _ = lin("show", "s-es1s2", cwd=d)
        check("s-e.dat  [e] ndm_extractemg" in shown and "s-es1.dat  [s1] ndm_stripdat round 1 in place" in shown
              and "s-es1s2.dat  [s2] ndm_stripdat round 2 in place" in shown,
              "show: e, s1 and s2 in order, in place", shown)
        check(lin("current", "s", cwd=d)[1] == "s-es1s2", "current: s-es1s2")
        os.rename(f"{d}/s-es1s2.dat", f"{d}/s-es1s2.dat.partial")
        rc, out, err = lin("current", "s", cwd=d)
        check(rc == 1 and "s-es1s2.dat.partial" in err and out == "",
              "current refuses while a .partial is left (it would answer the raw s)", err)
        os.rename(f"{d}/s-es1s2.dat.partial", f"{d}/s-es1s2.dat")
        final = Path(f"{d}/s-es1s2.dat").read_bytes()

        # replay from the raw recording
        os.remove(f"{d}/s-es1s2.dat")
        recorded = Path(f"{d}/s.lineage").read_text()
        rc, out, err = lin("replay", "s-es1s2", cwd=d)
        check(rc == 0 and os.path.exists(f"{d}/s-es1s2.dat") and Path(f"{d}/s-es1s2.dat").read_bytes() == final
              and dats(d) == ["s-es1s2.dat", "s.dat"],
              "replay rebuilt s-es1s2.dat byte for byte (cp, then both rounds in place)", out[-800:] + err[-800:])
        check(Path(f"{d}/s.lineage").read_text() == recorded,
              "replay records nothing new (each base keeps its first record)")

    print("NEGATIVE CONTROL: the raw session")
    with tempfile.TemporaryDirectory() as d:
        x, times, lab, *_ = PF.recording(12, partners=False)
        Path(f"{d}/s.yaml").write_text(YAML)
        x.tofile(f"{d}/s.dat")
        write_sort(d, "s", x, times, lab)
        Path(f"{d}/s.fil").write_text("raw filtered")
        r = stripdat(d, "s")
        check(os.path.exists(f"{d}/s.fil"), "NEGATIVE CONTROL: not in place: s.fil kept")
        check(r.returncode == 0 and dats(d) == ["s-s1.dat", "s.dat"]
              and Path(f"{d}/s.dat").read_bytes() == x.tobytes(),
              "on s: s-s1.dat written, s.dat unchanged (the raw recording is never subtracted in place)",
              r.stdout[-800:] + r.stderr[-800:])

    print("test_lineage: " + ("PASS" if fails == 0 else f"FAIL ({fails})"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
