#!/usr/bin/env python3
"""Round-trip test for ndm_edf2lfp (EDF / EDF+ → .lfp + .evt + YAML).

Writes synthetic EDF files with its own encoder, runs the step end to end
(ndm_edf2lfp → process_edfconvert.py → process_sourceyaml.py) and compares the
.lfp, the .evt and the session YAML with expectations computed here:

  - EDF+D with a gap: samples at their true place, the gap zero-filled,
    "gap start" / "gap end" markers, segments and gaps in the YAML;
  - an inverted physical range (negative gain) is negated, -32768 becomes
    32767 and is counted; a normal channel is left as stored;
  - annotations: plain, with a duration ("… end" line), inside the
    time-keeping TAL, two in one TAL, before the first record (negative);
  - records placed at their onsets when the first is not the earliest, and
    after the record before when one lacks its time-keeping annotation;
  - the slower channel is left out by default and named in the findings;
    `channels` picks by label and range;
  - acquisitionSystem (voltageRange / amplification = µV per count),
    fieldPotentials.lfpSamplingRate and the files: lfp entry are set;
  - the patient field and the technician's name are not copied (no birth
    date or name in any output) unless keepPatientId is true;
  - plain EDF without annotations is contiguous with an empty .evt;
  - a rerun whose outputs exist completes a merge an earlier run did not
    make, giving the same YAML as a complete run.

NEGATIVE CONTROLS: a truncated file (finding), metadata that cannot be
written after the .lfp is (fails, leaves no output), an evtId with a path
separator (refused), a non-EDF file and an EDF+D
file without an annotation signal (step fails, no .lfp left), a chosen set
of channels with mixed rates (fails), existing outputs (step skipped, exit 10).

Needs numpy and PyYAML.  Exits nonzero on failure (repo test convention).
"""
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

try:
    import numpy as np
    import yaml
except ImportError as e:
    print(f"SKIPPED: {e}")
    sys.exit(0)

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.abspath(os.path.join(HERE, "..", "scripts"))
STEP = os.path.join(SCRIPTS, "ndm_edf2lfp")
PATIENT = "X M 15-JUN-1991 Doe_John"

fails = 0


def check(name, cond, detail=""):
    global fails
    print(f"  [{'PASS' if cond else 'FAIL'}] {name}{'' if cond or not detail else ': ' + detail}")
    if not cond:
        fails += 1


# ── Independent EDF encoder ───────────────────────────────────────────────────

def f(s, w):
    b = str(s).encode("latin-1")
    assert len(b) <= w, (s, w)
    return b.ljust(w)


def write_edf(path, signals, records, subtype="EDF+D", n_records_hdr=None, rec_dur=1, truncate=0):
    """signals: dicts label/units/pmin/pmax/dmin/dmax/n; the annotation signal
    has label 'EDF Annotations'.  records: list of dicts label -> int array
    (data) or bytes (annotation TALs)."""
    ns = len(signals)
    hdr = f("0", 8) + f(PATIENT, 80) + f("Startdate 14-JUL-2026 754/26 Mueller amp", 80)
    hdr += f("14.07.26", 8) + f("12.22.18", 8) + f(256 * (ns + 1), 8)
    hdr += f(subtype if subtype != "EDF" else "", 44)
    hdr += f(len(records) if n_records_hdr is None else n_records_hdr, 8) + f(rec_dur, 8) + f(ns, 4)
    for key, w in [("label", 16), ("transducer", 80), ("units", 8), ("pmin", 8), ("pmax", 8),
                   ("dmin", 8), ("dmax", 8), ("prefilter", 80), ("n", 8), ("res", 32)]:
        hdr += b"".join(f(s.get(key, ""), w) for s in signals)
    body = b""
    for rec in records:
        for s in signals:
            v = rec[s["label"]]
            if isinstance(v, bytes):
                body += v.ljust(2 * s["n"], b"\x00")
            else:
                body += np.asarray(v, "<i2").tobytes()
    data = hdr + body
    Path(path).write_bytes(data[:len(data) - truncate] if truncate else data)


def tal(onset, texts=(), duration=None, keeping=False):
    s = f"{onset:+g}".encode()
    if duration is not None:
        s += b"\x15" + f"{duration:g}".encode()
    s += b"\x14"
    if keeping:
        s += b"\x14"
    for t in texts:
        s += t.encode() + b"\x14"
    return s + b"\x00"


ANN = {"label": "EDF Annotations", "pmin": -1, "pmax": 1, "dmin": -32768, "dmax": 32767, "n": 40}
INV = dict(units="uV", pmin=8711, pmax=-8711, dmin=-32768, dmax=32767, n=8)   # as the clinic file
NORM = dict(units="mV", pmin=-5, pmax=5, dmin=-32768, dmax=32767, n=8)


def edfd_case(path):
    sigs = [dict(label="C3", **INV), dict(label="C4", **INV), dict(label="EKGl", **NORM),
            dict(label="SpO2", units="%", pmin=0, pmax=100, dmin=0, dmax=1000, n=4), ANN]
    rng = np.random.default_rng(7)
    onsets = [0, 1, 4]                         # gap of 2 s after record 1
    recs, truth = [], []
    for r, on in enumerate(onsets):
        c3 = rng.integers(-32768, 32768, 8)
        c3[0] = -32768                          # no positive counterpart
        c4 = rng.integers(-1000, 1000, 8)
        ek = rng.integers(-32768, 32768, 8)
        ann = tal(on, keeping=True)
        if r == 0:
            ann = tal(on, ["Recording starts"], keeping=True) + tal(0.25, ["Eyes closed"]) + tal(-0.5, ["Before"])
        if r == 2:
            ann += tal(4.5, ["Spike", "Sharp"], duration=0.25)
        recs.append({"C3": c3, "C4": c4, "EKGl": ek, "SpO2": np.full(4, 970), "EDF Annotations": ann})
        truth.append((on, np.stack([c3, c4, ek], 1)))
    write_edf(path, sigs, recs)
    fs = 8
    exp = np.zeros((5 * fs, 3), np.int64)
    for on, blk in truth:
        exp[on * fs:on * fs + fs] = blk
    exp[:, :2] *= -1
    nclip = int((exp[:, :2] == 32768).sum())
    exp = np.clip(exp, -32768, 32767).astype(np.int16)
    evt = [(-500.0, "Before"), (0.0, "Recording starts"), (250.0, "Eyes closed"),
           (2000.0, "gap start"), (4000.0, "gap end"), (4500.0, "Spike"), (4500.0, "Sharp"),
           (4750.0, "Spike end"), (4750.0, "Sharp end")]
    return exp, evt, nclip


SESSION = """\
generalInfo: {date: ~, description: ~}
acquisitionSystem: {nBits: 16, nChannels: ~, samplingRate: ~, voltageRange: 20, amplification: 1000, offset: 0}
fieldPotentials: {lfpSamplingRate: 1250}
files:
  - {samplingRate: 1250, extension: lfp}
programs:
  - name: ndm_edf2lfp
    parameters:
"""


def run_step(d, params, fresh_yaml=True):
    yml = Path(d, "s.yaml")
    if fresh_yaml:
        yml.write_text(SESSION + "".join(
            f"      - {{name: {k}, value: '{v}', status: Optional}}\n" for k, v in params.items()))
    p = subprocess.run(["bash", STEP, "s"], cwd=d, capture_output=True, text=True,
                       env={**os.environ, "PATH": f"{SCRIPTS}:{os.environ['PATH']}"})
    return p.returncode, p.stdout + p.stderr, yml


def read_evt(path):
    out = []
    for line in Path(path).read_text().splitlines():
        t, label = line.split("\t", 1)
        out.append((float(t), label))
    return out


def outputs_text(d):
    return b"".join(p.read_bytes() for p in Path(d).iterdir() if p.is_file() and p.suffix != ".edf")


def main():
    # ── EDF+D, default channels ──
    with tempfile.TemporaryDirectory() as d:
        exp, exp_evt, nclip = edfd_case(Path(d, "rec.edf"))
        rc, out, yml = run_step(d, {"edfFile": "rec.edf"})
        check("EDF+D: step exits 0", rc == 0, out[-800:])
        lfp = np.fromfile(Path(d, "s.lfp"), "<i2")
        check("EDF+D: .lfp size = 5 s x 8 Hz x 3 channels", lfp.size == exp.size, f"{lfp.size} vs {exp.size}")
        if lfp.size == exp.size:
            got = lfp.reshape(-1, 3)
            check("EDF+D: samples at their place, gap zero, inverted channels negated",
                  np.array_equal(got, exp), f"{np.argwhere(got != exp)[:5]}")
            check("EDF+D: gap is zero", not got[16:32].any())
        got_evt = read_evt(Path(d, "s.edf.evt"))
        check("EDF+D: .evt = expected events, sorted", got_evt == exp_evt, f"{got_evt}")
        doc = yaml.safe_load(yml.read_text())
        acq, sr = doc["acquisitionSystem"], doc["sourceRecording"]
        check("YAML: nChannels 3, samplingRate 8", acq["nChannels"] == 3 and acq["samplingRate"] == 8)
        text = yml.read_text()
        # Whatever the layout: ruamel keeps the session's flow style ({..., samplingRate: 8, ...}),
        # PyYAML alone rewrites it as a block (samplingRate: 8 on a line of its own).
        check("YAML: rates written as integers (scripts read them as text)",
              re.search(r"\bsamplingRate: 8(?![\d.])", text) is not None
              and re.search(r"\blfpSamplingRate: 8(?![\d.])", text) is not None and "8.0" not in text,
              str([ln for ln in text.splitlines() if "amplingRate" in ln][:4]))
        uvpc = 17422 / 65535
        check("YAML: voltageRange/amplification = µV per count",
              abs(acq["voltageRange"] * 1e6 / (65536 * acq["amplification"]) - uvpc) < 1e-9)
        check("YAML: fieldPotentials.lfpSamplingRate 8", doc["fieldPotentials"]["lfpSamplingRate"] == 8)
        check("YAML: files lfp at 8 Hz", [x for x in doc["files"] if x["extension"] == "lfp"][0]["samplingRate"] == 8)
        check("YAML: generalInfo.date from the 4-digit Startdate", str(doc["generalInfo"]["date"]) == "2026-07-14")
        ch = sr["export"]["channels"]
        check("YAML: EKGl µV/count from mV", abs(ch[2]["uvPerCount"] - 10e3 / 65535) < 1e-9 and ch[2]["polarity"] == "as stored")
        check("YAML: C3 marked inverted", ch[0]["polarity"].startswith("inverted"))
        check("YAML: one gap 2-4 s", sr["export"]["gaps"] == [{"start_s": 2.0, "end_s": 4.0}])
        check("YAML: two segments", [s["nSamples"] for s in sr["export"]["segments"]] == [16, 8])
        fnd = " | ".join(sr["findings"])
        check("findings: slower channel named", "SpO2" in fnd, fnd)
        check(f"findings: {nclip} clipped samples counted", f"{nclip} samples at -32768" in fnd, fnd)
        check("findings: annotation before first record", "1 annotations precede" in fnd, fnd)
        check("sidecar s.edf.yaml written", Path(d, "s.edf.yaml").is_file())
        check("patient field not copied anywhere", b"1991" not in outputs_text(d) and b"Doe_John" not in outputs_text(d))
        check("technician's name not copied anywhere", b"Mueller" not in outputs_text(d))
        check("YAML: recording id keeps admincode and equipment",
              sr["header"]["recordingId"] == "Startdate 14-JUL-2026 754/26 withheld amp", sr["header"]["recordingId"])
        check("YAML: generalInfo.description from admincode and equipment", doc["generalInfo"]["description"] == "754/26 amp",
              str(doc["generalInfo"]["description"]))

        merged_yaml = yml.read_bytes()
        rc, out, _ = run_step(d, {"edfFile": "rec.edf"}, fresh_yaml=False)   # NEGATIVE CONTROL: outputs exist
        check("existing outputs: step skipped (exit 10)", rc == 10, out[-300:])
        check("existing outputs, merged: YAML not rewritten", "completing" not in out and yml.read_bytes() == merged_yaml)
        rc, out, _ = run_step(d, {"edfFile": "rec.edf"})      # a fresh YAML: as if the merge had not happened
        doc2 = yaml.safe_load(yml.read_text())
        check("interrupted merge: rerun completes it",
              rc == 10 and "completing the metadata merge" in out and doc2["sourceRecording"] == sr
              and doc2["fieldPotentials"]["lfpSamplingRate"] == 8, out[-300:])
        check("interrupted merge: same YAML as a complete run", yml.read_bytes() == merged_yaml)

    # ── channels by label and range, keepPatientId ──
    with tempfile.TemporaryDirectory() as d:
        exp, _, _ = edfd_case(Path(d, "rec.edf"))
        rc, out, yml = run_step(d, {"edfFile": "rec.edf", "channels": "EKGl,1", "keepPatientId": "true", "evtId": "eeg"})
        check("channels EKGl,1: step exits 0", rc == 0, out[-800:])
        got = np.fromfile(Path(d, "s.lfp"), "<i2").reshape(-1, 2)
        check("channels EKGl,1: order kept", np.array_equal(got, exp[:, [2, 0]]))
        check("evtId eeg: s.eeg.evt written", Path(d, "s.eeg.evt").is_file())
        hdr = yaml.safe_load(yml.read_text())["sourceRecording"]["header"]
        check("keepPatientId: patient field copied", hdr["patientId"] == PATIENT)
        check("keepPatientId: technician's name copied", hdr["recordingId"] == "Startdate 14-JUL-2026 754/26 Mueller amp")

    # ── NEGATIVE CONTROL: mixed rates chosen ──
    with tempfile.TemporaryDirectory() as d:
        edfd_case(Path(d, "rec.edf"))
        rc, out, _ = run_step(d, {"edfFile": "rec.edf", "channels": "C3,SpO2"})
        check("mixed rates chosen: step fails", rc != 0)
        check("mixed rates chosen: no .lfp left", not Path(d, "s.lfp").exists())

    # ── plain EDF, contiguous, truncated ──
    with tempfile.TemporaryDirectory() as d:
        sigs = [dict(label="Fp1", **NORM), dict(label="Fp2", **NORM)]
        a = np.arange(48).reshape(3, 2, 8) - 20
        recs = [{"Fp1": a[r, 0], "Fp2": a[r, 1]} for r in range(3)]
        write_edf(Path(d, "rec.edf"), sigs, recs, subtype="EDF", truncate=6)   # last record cut
        rc, out, yml = run_step(d, {"edfFile": "rec.edf"})
        check("plain EDF: step exits 0", rc == 0, out[-800:])
        got = np.fromfile(Path(d, "s.lfp"), "<i2").reshape(-1, 2)
        check("plain EDF: two complete records, contiguous",
              np.array_equal(got, np.concatenate([a[0].T, a[1].T])))
        check("plain EDF: empty .evt", Path(d, "s.edf.evt").read_text() == "")
        fnd = " | ".join(yaml.safe_load(yml.read_text())["sourceRecording"]["findings"])
        check("truncated: finding names the missing record", "2 complete data records, header says 3" in fnd, fnd)

    # ── record placement: first record not the earliest; a missing time-keeping TAL ──
    with tempfile.TemporaryDirectory() as d:
        sigs = [dict(label="Fp1", **NORM), ANN]
        recs = [{"Fp1": np.full(8, r + 1), "EDF Annotations": tal(on, keeping=True)} for r, on in enumerate([1, 0, 2])]
        write_edf(Path(d, "rec.edf"), sigs, recs)
        rc, out, yml = run_step(d, {"edfFile": "rec.edf"})
        check("out of order: step exits 0", rc == 0, out[-400:])
        if rc == 0:
            got = np.fromfile(Path(d, "s.lfp"), "<i2")
            check("out of order: each record at its onset, sample 0 = earliest", list(got[::8]) == [2, 1, 3], str(got[::8]))
    with tempfile.TemporaryDirectory() as d:
        recs = [{"Fp1": np.full(8, r + 1), "EDF Annotations": tal(on, keeping=True) if r != 2 else b""}
                for r, on in enumerate([0, 5, 6])]
        write_edf(Path(d, "rec.edf"), sigs, recs)
        rc, out, yml = run_step(d, {"edfFile": "rec.edf"})
        got = np.fromfile(Path(d, "s.lfp"), "<i2")
        check("missing time-keeping TAL: record follows the one before it",
              rc == 0 and list(got[::8]) == [1, 0, 0, 0, 0, 2, 3], str(got[::8]))
        fnd = " | ".join(yaml.safe_load(yml.read_text())["sourceRecording"]["findings"])
        check("missing time-keeping TAL: finding", "1 data records have no time-keeping" in fnd, fnd)
        check("no .partial files after success", not list(Path(d).glob("*.partial")))

    # ── NEGATIVE CONTROL: a failure after the .lfp is written leaves no outputs ──
    with tempfile.TemporaryDirectory() as d:
        edfd_case(Path(d, "rec.edf"))
        p = subprocess.run([sys.executable, "-I", os.path.join(SCRIPTS, "process_edfconvert.py"),
                            "--meta", str(Path(d, "nodir", "m.yaml")), str(Path(d, "rec.edf")), str(Path(d, "s"))],
                           capture_output=True, text=True)
        check("metadata not writable: helper fails", p.returncode != 0)
        check("metadata not writable: no .lfp, .evt or .partial left (a rerun is not skipped)",
              not [q.name for q in Path(d).iterdir() if q.name != "rec.edf"],
              str([q.name for q in Path(d).iterdir()]))
        rc, out, _ = run_step(d, {"edfFile": "rec.edf", "evtId": "a/b"})
        check("evtId with a path separator: refused", rc != 0 and "evtId" in out, out[-300:])

    # ── NEGATIVE CONTROLS: not EDF; EDF+D without annotations ──
    with tempfile.TemporaryDirectory() as d:
        Path(d, "rec.edf").write_bytes(b"PK\x03\x04" + b"\x00" * 600)
        rc, out, _ = run_step(d, {"edfFile": "rec.edf"})
        check("non-EDF: step fails", rc != 0)
        check("non-EDF: no .lfp left", not Path(d, "s.lfp").exists())
    with tempfile.TemporaryDirectory() as d:
        write_edf(Path(d, "rec.edf"), [dict(label="Fp1", **NORM)], [{"Fp1": np.zeros(8)}], subtype="EDF+D")
        rc, out, _ = run_step(d, {"edfFile": "rec.edf"})
        check("EDF+D without annotations: step fails", rc != 0 and "Annotations" in out, out[-300:])

    print("OK (0 failures)" if not fails else f"FAILED ({fails} failures)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
