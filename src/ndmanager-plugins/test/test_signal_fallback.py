#!/usr/bin/env python3
"""The spike steps on a session whose .fil is gone: the programs filter the .dat while they read it.

One session: 8 channels in two groups, 20 s of wide-band noise with a slow wave and spikes.  Its .fil
is made by ndm_hipass at 420 Hz.  The same steps run twice, in a copy with the .fil and in one without
it: ndm_detectspikes (standard, sdiff, stderiv with the second, raw arm), ndm_extractspikes (standard,
sdiff, stderiv, and super-sampled), ndm_alignspikes (the bounded shift and the correlation).

  1. every .res, .spk and .nst is the same file, byte for byte, and no .fil is written;
  2. a .fil that is there is used, whatever its .fil.params say;
  3. a .fil.params from before the channels and the rate were in it is completed, and used;
  4. process_medianthreshold -f -o -s is the threshold of that window: the same as the bytes piped in;
     process_spikegrouper reads the same window either way;
  5. after a strip (process_subtractspikes --sub-record), settings that name the recording before it
     and the strip's records give the spikes of the stripped recording, with neither its .dat nor its
     .fil.  CONTROL: with one group's record left out, that group's waveforms differ.
  NEGATIVE CONTROLS: settings of 800 Hz give other waveforms; no .fil.params: the step is skipped, with
  the way out named; no .dat: skipped; flatRunMax, which needs the raw windows, is refused before
  anything is written.

Runs the real scripts and engines (PROCESS_*_BIN from ctest, else PATH); SKIPPED without them.
"""
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.abspath(os.path.join(HERE, "..", "scripts"))
NAMES = ("process_butterworth", "process_medianthreshold", "process_extractspikes", "process_extractspikes_sdiff",
         "process_extractspikes_stderiv", "process_alignspikes", "process_spikegrouper")
BINS = {n: os.environ.get(n.upper() + "_BIN") or shutil.which(n) for n in NAMES}
if not all(b and os.path.isfile(b) for b in BINS.values()):
    print(f"SKIPPED: engine binaries not found ({BINS})")
    sys.exit(0)
if os.name == "nt":
    print("SKIPPED: no filtering while reading on Windows")
    sys.exit(0)
SR, NCH, NS, PEAK = 20000, 8, 32, 11
fails = 0


def check(ok, what, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what + ("" if ok else f"\n        {str(detail)[-900:]}"))
    fails += not ok


def params(name, **kv):
    return f"  - name: {name}\n    parameters:\n" + "".join(
        f"      - {{name: {k}, value: '{v}', status: Optional}}\n" for k, v in kv.items())


YAML = (f"acquisitionSystem: {{nBits: 16, nChannels: {NCH}, samplingRate: {SR}}}\n"
        "anatomicalDescription:\n  channelGroups:\n    - channels:\n" + "".join(f"        - id: {c}\n          skip: 0\n" for c in range(NCH))
        + "spikeDetection:\n  channelGroups:\n"
        + "".join("    - channels:\n" + "".join(f"      - {c}\n" for c in g)
                  + f"      nSamples: {NS}\n      peakSampleIndex: {PEAK}\n      nFeatures: 3\n" for g in (range(4), range(4, 8)))
        + "programs:\n"
        + params("ndm_hipass", highPassHz=420, precision="double")
        + params("ndm_detectspikes", thresholdFactor=1.5, refractoryPeriod=25, peakSearchLength=50, start=3, duration=6,
                 hybridRawDetection="yes")
        + params("ndm_extractspikes", noiseWindows=100, dedupSamples=0)
        + params("ndm_alignspikes", maxShift=3, minScore="0.0", topChannels=0, alignSigma="0.0"))


def make(d):
    os.makedirs(d)
    rng = np.random.default_rng(5)
    n = 20 * SR + 137                                  # not a whole number of blocks
    slow = 1500 * np.sin(2 * np.pi * 8 * np.arange(n) / SR)
    x = rng.normal(0, 25, (n, NCH)) + slow[:, None] * np.linspace(0.6, 1.0, NCH)
    t = np.arange(-10, 22)
    w = -2500 * np.exp(-0.5 * (t / 2.0) ** 2) + 700 * np.exp(-0.5 * ((t - 7) / 3.0) ** 2)
    for first in (0, 4):
        for c in np.concatenate([[65536 - 4, 131072 + 9], rng.choice(np.arange(2000, n - 2000, 50), 500, replace=False)]):
            x[c - 10:c + 22, first:first + 4] += w[:, None] * np.roll([1.0, 0.7, 0.45, 0.25], rng.integers(0, 4)) * rng.uniform(0.2, 1.0)
    x.round().clip(-32768, 32767).astype("<i2").tofile(os.path.join(d, "s.dat"))
    with open(os.path.join(d, "s.yaml"), "w") as fh:
        fh.write(YAML)


def step(d, name, *args):
    r = subprocess.run(["bash", os.path.join(SCRIPTS, name), "s", *args], cwd=d, env=ENV, capture_output=True, text=True, timeout=600)
    return r.returncode, r.stdout + r.stderr


STEPS = [("ndm_detectspikes", "--method", "standard"), ("ndm_detectspikes", "--method", "sdiff"),
         ("ndm_detectspikes", "--method", "stderiv_S3"),
         ("ndm_extractspikes", "--method", "standard"), ("ndm_extractspikes", "--method", "sdiff"),
         ("ndm_extractspikes", "--method", "stderiv_S3"),
         ("ndm_extractspikes", "--method", "standard", "--supersample", "2", "--group", "1"),
         ("ndm_alignspikes", "--method", "standard"), ("ndm_alignspikes", "--method", "stderiv_S3")]


def run(d, steps=STEPS):
    log = ""
    for s in steps:
        rc, out = step(d, *s)
        log += f"== {' '.join(s)}: {rc}\n{out[-1200:]}\n"
        if rc:
            return False, log
    return True, log


def spikes(d):
    """{name: bytes} of the per-spike files."""
    return {f: Path(os.path.join(d, f)).read_bytes() for f in sorted(os.listdir(d))
            if f.startswith(("s.res", "s.spk", "s.nst"))}


def main():
    global ENV
    with tempfile.TemporaryDirectory() as tmp:
        bindir = os.path.join(tmp, "bin")
        os.makedirs(bindir)
        for n, b in BINS.items():
            os.symlink(os.path.abspath(b), os.path.join(bindir, n))
        ENV = {k: v for k, v in os.environ.items() if not k.startswith("NDM_")}
        ENV["PATH"] = os.pathsep.join([bindir, SCRIPTS, ENV.get("PATH", "")])

        def session(name):
            d = os.path.join(tmp, name)
            shutil.copytree(base, d)
            return d
        base = os.path.join(tmp, "base")
        make(base)
        rc, out = step(base, "ndm_hipass")
        check(rc == 0 and os.path.getsize(os.path.join(base, "s.fil")) == os.path.getsize(os.path.join(base, "s.dat")), "ndm_hipass made the .fil", out)

        print("1. with the .fil, and without it")
        a, b = session("with"), session("without")
        os.remove(os.path.join(b, "s.fil"))
        (oka, la), (okb, lb) = run(a), run(b)
        check(oka, "the steps ran with it", la)
        check(okb, "the steps ran without it", lb)
        fa, fb = spikes(a), spikes(b)
        n = {f: len(v) // 8 for f, v in fa.items() if ".res." in f}
        check(len(fa) >= 18 and min(n.values()) > 300, "they detected spikes in both groups, in every space", n)
        check(fa == fb, f"all {len(fa)} .res, .spk and .nst files are the same, byte for byte",
              [f for f in sorted(set(fa) | set(fb)) if fa.get(f) != fb.get(f)])
        check(not os.path.exists(os.path.join(b, "s.fil")) and not [f for f in os.listdir(b) if "-tmp" in f], "no .fil was written, no temporary file is left", os.listdir(b))
        check("filtering" not in la and "while reading" in lb, "the run says that it filters, only without the .fil")

        e = session("early")                            # detection and extraction alone: the alignment moves times
        oke, le = run(e, STEPS[:1] + STEPS[3:4])
        fe = spikes(e)
        check(oke and len(fe) == 6, "(detection and extraction with it, for the comparisons below)", (sorted(fe), le))

        print("2. a .fil that is there is used")
        c = session("stays")
        with open(os.path.join(c, "s.fil.params"), "w") as fh:
            fh.write("program: ndm_hipass\nhighPassHz\t800\n")
        ok, log = run(c, STEPS[:1] + STEPS[3:4])
        check(ok and spikes(c) == fe and "filtering" not in log, "whatever its .fil.params say", log)

        print("3. settings from before the channels and the rate were in them")
        o = session("old")
        os.remove(os.path.join(o, "s.fil"))
        p = os.path.join(o, "s.fil.params")
        lines = [ln for ln in Path(p).read_text().splitlines(keepends=True) if not ln.startswith(("nChannels", "samplingRate"))]
        Path(p).write_text("".join(lines))
        ok, log = run(o, STEPS[:1])
        fo = spikes(o)
        check(ok and len(fo) == 2 and fo == {f: fe[f] for f in fo} and f"nChannels\t{NCH}\n" in Path(p).read_text(), "are completed, and give the same spikes", log)

        print("4. the threshold and the grouping programs")
        size, start = 2 * NCH * SR * 6, 2 * NCH * SR * 3
        with open(os.path.join(a, "s.fil"), "rb") as fh:
            fh.seek(start)
            piped = subprocess.run([BINS["process_medianthreshold"], "-s", str(size), "-n", str(NCH), "-c", "0,1,2,3:4,5,6,7"],
                                   input=fh.read(size), capture_output=True).stdout
        got = {d: subprocess.run([BINS["process_medianthreshold"], "-f", os.path.join(d, "s.fil"), "-o", str(start), "-s", str(size), "-n", str(NCH),
                                  "-c", "0,1,2,3:4,5,6,7"], capture_output=True) for d in (a, b)}
        check(len(piped) > 10 and got[a].stdout == piped and got[b].stdout == piped, "-f -o -s: the window's threshold, from the file and from the recording",
              (piped, got[a], got[b]))
        r = subprocess.run([BINS["process_medianthreshold"], "-f", os.path.join(a, "s.fil"), "-o", "10", "-n", str(NCH), "-c", "0"], capture_output=True, text=True)
        check(r.returncode != 0 and "-s" in r.stderr, "-o without -s is refused", r)
        for d in (a, b):
            shutil.copy(os.path.join(d, "s.yaml"), os.path.join(d, "g.yaml"))
        r = [subprocess.run([BINS["process_spikegrouper"], "--fil", os.path.join(d, "s.fil"), "--yaml", os.path.join(d, "g.yaml"), "--nchannels", str(NCH),
                             "--sampling-rate", str(SR), "--window-sec", "10"], capture_output=True, text=True) for d in (a, b)]
        y = [Path(os.path.join(d, "g.yaml")).read_text() for d in (a, b)]
        check(r[0].returncode == 0 and r[1].returncode == 0 and y[0] == y[1], "process_spikegrouper finds the same groups", r)

        print("5. after a strip, from the recording before it and the records")
        t = session("strip")                           # s-s1: s less the spikes of both groups
        specs = []
        for g, chans in ((1, "0,1,2,3"), (2, "4,5,6,7")):
            for typ in ("res", "spk"):
                shutil.copy(os.path.join(e, f"s.{typ}.standard.{g}"), os.path.join(t, f"x.{typ}.{g}"))
            n = os.path.getsize(os.path.join(t, f"x.res.{g}")) // 8
            np.concatenate([[3], np.full(n, 2)]).astype("<i4").tofile(os.path.join(t, f"x.clu.{g}"))
            specs.append(f"x.res.{g}:x.spk.{g}:x.clu.{g}:{chans}:{NS}:{PEAK}")
        r = subprocess.run([sys.executable, os.path.join(SCRIPTS, "process_subtractspikes"), "-n", str(NCH), "-s", str(SR), "--subtraction-mode", "raw", "--sub-record",
                            "s.dat", "s-s1.dat", *specs], cwd=t, env=ENV, capture_output=True, text=True)
        check(r.returncode == 0 and all(os.path.exists(os.path.join(t, f"s-s1.sub.{g}")) for g in (1, 2)), "a strip wrote the recording and its records", r.stderr)
        os.remove(os.path.join(t, "s.fil"))
        keep = os.path.join(tmp, "stripped")           # the reference: s-s1.dat as a session of its own, with its .fil
        os.makedirs(keep)
        shutil.copy(os.path.join(t, "s.yaml"), keep)
        os.replace(os.path.join(t, "s-s1.dat"), os.path.join(keep, "s.dat"))
        rc, out = step(keep, "ndm_hipass")
        few = STEPS[2:3] + STEPS[5:6]
        okk, lk = run(keep, few)
        fk = spikes(keep)
        check(rc == 0 and okk and len(fk) == 6 and fk != {f: fa.get(f) for f in fk}, "(the stripped recording's own .fil and spikes)", lk)
        p = os.path.join(t, "s.fil.params")
        with open(p, "a") as fh:
            fh.write("recording\ts.dat\nsubtract\ts-s1.sub.1\nsubtract\ts-s1.sub.2\n")
        ok, log = run(t, few)
        check(ok and spikes(t) == fk and "less 2 records" in log, "detection and extraction write the same files with neither its .dat nor its .fil", log)
        for f in spikes(t):
            os.remove(os.path.join(t, f))
        text = Path(p).read_text()
        Path(p).write_text(text.replace("subtract\ts-s1.sub.2\n", ""))
        ok, log = run(t, few)
        ft = spikes(t)
        check(ok and ft["s.spk.stderiv_S3.1"] == fk["s.spk.stderiv_S3.1"] and ft["s.spk.stderiv_S3.2"] != fk["s.spk.stderiv_S3.2"],
              "CONTROL: with group 2's record left out, group 2 differs and group 1 does not", log)
        for f in ft:
            os.remove(os.path.join(t, f))
        Path(p).write_text(text.replace("recording\ts.dat", "recording\tgone.dat"))
        rc, out = step(t, "ndm_detectspikes")
        check(rc != 0 and not spikes(t), "the recording it names is gone: skipped", (rc, out))

        print("NEGATIVE CONTROLS")
        c = session("other")
        os.remove(os.path.join(c, "s.fil"))
        p = os.path.join(c, "s.fil.params")
        text = Path(p).read_text()
        Path(p).write_text(text.replace("highPassHz\t420", "highPassHz\t800"))
        ok, log = run(c, STEPS[:1] + STEPS[3:4])
        fc = spikes(c)
        waves = [f for f in fc if ".spk" in f]
        check(ok and len(waves) == 2 and all(fc[f] != fe[f] for f in waves), "settings of 800 Hz give other waveforms: the comparison sees the filter", log)
        os.remove(p)
        for f in fc:
            os.remove(os.path.join(c, f))
        rc, out = step(c, "ndm_detectspikes")
        check(rc != 0 and not spikes(c) and "--settings-only" in out, "no .fil.params: skipped, and the way out is named", (rc, out))
        os.remove(os.path.join(c, "s.dat"))
        Path(p).write_text(text)
        rc, out = step(c, "ndm_detectspikes")
        check(rc != 0 and not spikes(c), "no .dat: skipped", (rc, out))
        c = session("flat")
        os.remove(os.path.join(c, "s.fil"))
        ok, log = run(c, STEPS[:1])
        with open(os.path.join(c, "s.yaml"), "w") as fh:
            fh.write(YAML.replace("name: noiseWindows, value: '100'", "name: flatRunMax, value: '8'"))
        rc, out = step(c, "ndm_extractspikes", "--method", "standard")
        check(ok and rc != 0 and "flatRunMax" in out and not [f for f in spikes(c) if ".spk" in f], "flatRunMax: refused before the extraction", (rc, out))

    print("test_signal_fallback: " + ("PASS" if not fails else f"{fails} FAILED"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
