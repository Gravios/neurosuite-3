#!/usr/bin/env python3
"""
process_edfconvert.py — convert an EDF / EDF+ recording to .lfp + .evt + metadata

Reads a European Data Format file (EDF, EDF+C, or EDF+D with gaps) and writes

  <base>.lfp        the data channels as int16 counts, interleaved,
                    sample-major, at the file's sampling rate; the timeline
                    is rebuilt from the EDF+ record onsets, so gaps of an
                    EDF+D file are zero-filled at their true place
  <base>.<id>.evt   every EDF+ annotation in ms from .lfp sample 0, plus
                    "gap start" / "gap end" around the zero-filled gaps
  --meta FILE       a sourceRecording block (header, per-channel table,
                    segments, gaps, events, findings) in the layout
                    process_sourceyaml.py merges into the session YAML

Counts are the file's own: no rescaling.  A channel whose physical range is
inverted (physical minimum > physical maximum, a negative gain) is negated
on export so a positive count is a positive physical value; -32768 has no
positive counterpart and becomes 32767 (counted in the findings).

The EDF+ patient field (name, sex, birth date) and the technician subfield of
the EDF+ recording id are not copied unless --keep-patient-id is given.

Usage:
    process_edfconvert.py [--channels SPEC] [--evt-id ID] [--keep-patient-id]
                          --meta META.yaml  recording.edf  BASE

Needs numpy and PyYAML.

copyright (C) 2026 neurosuite-3 contributors  GPL-3.0-or-later
"""

from __future__ import annotations

import argparse
import os
import re
import sys
from datetime import datetime
from pathlib import Path

import numpy as np
import yaml

ANNOT_LABEL = "EDF Annotations"
UNIT_TO_UV = {"uv": 1.0, "µv": 1.0, "μv": 1.0, "mv": 1e3, "v": 1e6, "nv": 1e-3}
MONTHS = {m: i + 1 for i, m in enumerate(
    ["JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"])}
# One TAL: +onset [\x15 duration] \x14 text \x14 [text \x14 …] \x00
TAL = re.compile(rb"([+-]\d+(?:\.\d*)?)(?:\x15(\d+(?:\.\d*)?))?\x14(.*?)\x00", re.S)
CHUNK_BYTES = 64 << 20


class EdfError(Exception):
    pass


# ── Header ────────────────────────────────────────────────────────────────────

def _txt(b: bytes) -> str:
    return b.decode("latin-1").strip()


def _num(b: bytes, what: str, conv=float):
    s = _txt(b)
    try:
        return conv(s)
    except ValueError:
        raise EdfError(f"header field {what} is not a number: {s!r}") from None


def read_header(path: Path) -> dict:
    with open(path, "rb") as fh:
        fixed = fh.read(256)
        if len(fixed) < 256:
            raise EdfError("file is shorter than an EDF header")
        if fixed[:1] == b"\xff":
            raise EdfError("this is a BDF (24-bit) file, not EDF")
        if fixed[:8].strip() != b"0":
            raise EdfError(f"not an EDF file (version field {fixed[:8]!r})")
        h = {
            "version": _txt(fixed[0:8]),
            "patientId": _txt(fixed[8:88]),
            "recordingId": _txt(fixed[88:168]),
            "startDate": _txt(fixed[168:176]),
            "startTime": _txt(fixed[176:184]),
            "headerBytes": _num(fixed[184:192], "header bytes", int),
            "reserved": _txt(fixed[192:236]),
            "nRecords": _num(fixed[236:244], "number of data records", int),
            "recordDuration": _num(fixed[244:252], "data record duration"),
            "nSignals": _num(fixed[252:256], "number of signals", int),
        }
        ns = h["nSignals"]
        if ns < 1:
            raise EdfError("header declares no signals")
        if h["headerBytes"] != 256 * (ns + 1):
            raise EdfError(f"header bytes {h['headerBytes']} != 256 x (nSignals + 1) = {256 * (ns + 1)}")
        var = fh.read(256 * ns)
        if len(var) < 256 * ns:
            raise EdfError("file ends inside the signal headers")

    pos = 0

    def field(width):
        nonlocal pos
        out = [var[pos + i * width: pos + (i + 1) * width] for i in range(ns)]
        pos += width * ns
        return out

    labels = [_txt(b) for b in field(16)]
    transducer = [_txt(b) for b in field(80)]
    units = [_txt(b) for b in field(8)]
    pmin = [_num(b, f"physical minimum of {labels[i]}") for i, b in enumerate(field(8))]
    pmax = [_num(b, f"physical maximum of {labels[i]}") for i, b in enumerate(field(8))]
    dmin = [_num(b, f"digital minimum of {labels[i]}", int) for i, b in enumerate(field(8))]
    dmax = [_num(b, f"digital maximum of {labels[i]}", int) for i, b in enumerate(field(8))]
    prefilter = [_txt(b) for b in field(80)]
    nsamp = [_num(b, f"samples per record of {labels[i]}", int) for i, b in enumerate(field(8))]
    h["signals"] = [
        {"label": labels[i], "transducer": transducer[i], "units": units[i],
         "physicalMin": pmin[i], "physicalMax": pmax[i],
         "digitalMin": dmin[i], "digitalMax": dmax[i],
         "prefilter": prefilter[i], "samplesPerRecord": nsamp[i]}
        for i in range(ns)]
    return h


def recorded_at(h: dict) -> datetime | None:
    """Start of the recording; the 4-digit year of an EDF+ 'Startdate' wins."""
    try:
        dd, mm, yy = (int(x) for x in h["startDate"].split("."))
        hh, mi, ss = (int(x) for x in h["startTime"].split("."))
    except ValueError:
        return None
    m = re.match(r"Startdate (\d{2})-([A-Z]{3})-(\d{4})", h["recordingId"])
    if m and m.group(2) in MONTHS:
        dd, mm, year = int(m.group(1)), MONTHS[m.group(2)], int(m.group(3))
    else:
        year = yy + (1900 if yy >= 85 else 2000)   # EDF clipping date 1985
    try:
        return datetime(year, mm, dd, hh, mi, ss)
    except ValueError:
        return None


# ── Annotations ──────────────────────────────────────────────────────────────

def parse_tals(raw: bytes):
    """[(onset_s, duration_s | None, [texts])] of one record's annotation bytes."""
    out = []
    for m in TAL.finditer(raw):
        texts = [t.decode("utf-8", "replace") for t in m.group(3).split(b"\x14")]
        if texts and texts[-1] == "":
            texts.pop()                      # the TAL's closing \x14
        out.append((float(m.group(1)), float(m.group(2)) if m.group(2) else None, texts))
    return out


# ── Values ────────────────────────────────────────────────────────────────────

def rate_value(hz: float):
    """A rate as the session YAML writes it: 512, not 512.0 (scripts read it as text)."""
    return int(hz) if float(hz).is_integer() else hz


# ── Channel selection ────────────────────────────────────────────────────────

def select_channels(spec: str | None, data_idx: list[int], signals: list[dict], findings: list[str]):
    if spec:
        chosen = []
        for tok in (t.strip() for t in spec.split(",")):
            if not tok:
                continue
            m = re.fullmatch(r"(\d+)(?:-(\d+))?", tok)
            if m:
                a, b = int(m.group(1)), int(m.group(2) or m.group(1))
                if a < 1 or b > len(data_idx) or a > b:
                    raise EdfError(f"channels: {tok} is outside 1-{len(data_idx)}")
                chosen += data_idx[a - 1:b]
            else:
                hits = [i for i in data_idx if signals[i]["label"] == tok]
                if not hits:
                    raise EdfError(f"channels: no data channel labelled {tok!r}")
                chosen += hits
        rates = {signals[i]["samplesPerRecord"] for i in chosen}
        if len(rates) > 1:
            raise EdfError("channels: the chosen channels have different sampling rates")
        return chosen
    rate = max(signals[i]["samplesPerRecord"] for i in data_idx)
    chosen = [i for i in data_idx if signals[i]["samplesPerRecord"] == rate]
    left = [signals[i]["label"] for i in data_idx if i not in chosen]
    if left:
        findings.append(f"not exported (sampled slower than the other channels): {', '.join(left)}")
    return chosen


# ── Data records ──────────────────────────────────────────────────────────────

def count_records(h: dict, file_size: int, record_bytes: int, findings: list[str]) -> int:
    """Number of complete data records to read; disagreements with the header are findings."""
    n_rec, partial = divmod(file_size - h["headerBytes"], record_bytes)
    if partial:
        findings.append(f"{partial} bytes after the last complete data record are ignored")
    if h["nRecords"] == -1:
        findings.append(f"number of data records is -1 (unfinished recording): {n_rec} taken from the file size")
    elif n_rec < h["nRecords"]:
        findings.append(f"file holds {n_rec} complete data records, header says {h['nRecords']}: the rest is missing")
    elif n_rec > h["nRecords"]:
        findings.append(f"file holds {n_rec} data records, header says {h['nRecords']}: the extra ones are ignored")
        n_rec = h["nRecords"]
    if n_rec < 1:
        raise EdfError("the file holds no complete data record")
    return n_rec


def read_timeline(raw: np.ndarray, starts: np.ndarray, annot_idx: list[int], subtype: str,
                  dur: float, findings: list[str]):
    """Each record's onset (s) and every annotation as (onset_s, duration_s | None, text).

    The first TAL of a record is its time-keeping TAL: its onset is the
    record's, its first (empty) text is not an annotation.  Without
    annotation signals the records are contiguous.
    """
    n_rec = raw.shape[0]
    if not annot_idx:
        return np.arange(n_rec) * dur, []
    onsets = np.full(n_rec, np.nan)
    events, missing = [], 0
    for r in range(n_rec):
        tals = []
        for a in annot_idx:
            tals += parse_tals(raw[r, starts[a]:starts[a + 1]].tobytes())
        if tals and tals[0][2][:1] == [""]:
            onsets[r] = tals[0][0]
            tals[0] = (tals[0][0], tals[0][1], tals[0][2][1:])
        elif subtype != "EDF":
            missing += 1
        for on, du, texts in tals:
            for t in texts:
                t = " ".join(t.split())
                if t:
                    events.append((on, du, t))
    # A record without its time-keeping annotation follows the one before it.
    for r in range(n_rec):
        if np.isnan(onsets[r]):
            onsets[r] = onsets[r - 1] + dur if r else 0.0
    if missing:
        findings.append(f"{missing} data records have no time-keeping annotation: each placed right after the record before it")
    return onsets, events


def place_records(onsets: np.ndarray, fs: float, n: int, subtype: str, findings: list[str]):
    """Sample position of each record, and the contiguous segments and gaps between them.

    Returns (t0, pos, total, segments, gaps): t0 is the time of .lfp sample 0
    (the earliest onset, which need not be the first record's), segments and
    gaps are (start, end) sample pairs.
    """
    t0 = float(onsets.min())
    exact = (onsets - t0) * fs
    pos = np.rint(exact).astype(np.int64)
    off = np.abs(exact - pos)
    if off.max() > 1e-3:
        findings.append(f"{int((off > 1e-3).sum())} record onsets are off the sample grid "
                        f"(up to {off.max():.3f} samples): rounded to the nearest sample")
    if np.any(np.diff(pos) < 0):
        findings.append("record onsets are not in time order: each record is placed at its own onset")
    order = np.argsort(pos, kind="stable")
    overlap = int(np.sum(np.diff(pos[order]) < n))
    if overlap:
        findings.append(f"{overlap} data records overlap the one before: the later record wins")
    if subtype == "EDF+C" and (np.any(np.diff(pos) != n)):
        findings.append("EDF+C (continuous) file whose record onsets are not contiguous: placed by their onsets")
    total = int(pos.max()) + n

    segments, gaps = [], []
    seg_start, seg_end = int(pos[order[0]]), int(pos[order[0]]) + n
    for r in order[1:]:
        p = int(pos[r])
        if p > seg_end:
            segments.append((seg_start, seg_end))
            gaps.append((seg_end, p))
            seg_start = p
        seg_end = max(seg_end, p + n)
    segments.append((seg_start, seg_end))
    return t0, pos, total, segments, gaps


# ── Scales ────────────────────────────────────────────────────────────────────

def channel_scales(sig: list[dict], chosen: list[int], findings: list[str]):
    """Per exported channel: its metadata (µV per count, offset, polarity) and
    its export sign (-1 for an inverted physical range, else 1)."""
    chan_meta, sign = [], []
    for k, i in enumerate(chosen):
        s = sig[i]
        drange = s["digitalMax"] - s["digitalMin"]
        if drange <= 0:
            raise EdfError(f"channel {s['label']}: digital maximum is not above the digital minimum")
        gain = (s["physicalMax"] - s["physicalMin"]) / drange
        if gain == 0:
            raise EdfError(f"channel {s['label']}: physical minimum equals physical maximum")
        unit = UNIT_TO_UV.get(s["units"].lower())
        if unit is None:
            findings.append(f"channel {s['label']}: unit {s['units']!r} is not a voltage; uvPerCount is in {s['units'] or 'its unit'} per count")
            unit = 1.0
        sign.append(-1 if gain < 0 else 1)
        chan_meta.append({
            "lfpChannel": k, "label": s["label"], "edfSignal": i + 1,
            "uvPerCount": float(abs(gain) * unit),
            "offset_uV": float((s["physicalMin"] - gain * s["digitalMin"]) * unit),
            "polarity": "inverted in the file, negated on export" if gain < 0 else "as stored",
        })
    inverted = [c["label"] for c, sg in zip(chan_meta, sign) if sg < 0]
    if inverted:
        findings.append(f"physical range inverted (negative gain) on {len(inverted)} channels: counts negated so positive = positive physical value")
    uvpc = chan_meta[0]["uvPerCount"]
    if any(abs(c["uvPerCount"] - uvpc) > 1e-9 * uvpc for c in chan_meta):
        findings.append("channels have different µV per count: acquisitionSystem uses the first channel's; "
                        "each channel's own is in export.channels")
    big = [c["label"] for c in chan_meta if abs(c["offset_uV"]) > c["uvPerCount"]]
    if big:
        findings.append(f"offset above one count on {', '.join(big)}: not applied, see export.channels[].offset_uV")
    return chan_meta, sign


# ── Outputs ───────────────────────────────────────────────────────────────────

def partial_path(p: Path) -> Path:
    return p.with_name(p.name + ".partial")


def write_lfp(path: Path, raw: np.ndarray, starts: np.ndarray, chosen: list[int], n: int,
              pos: np.ndarray, total: int, sign: list[int]) -> int:
    """Write the chosen channels, each record at its position (gaps stay zero:
    the file is made sparse at full size first).  Returns the number of
    samples clipped (-32768 negated)."""
    nch = len(chosen)
    with open(path, "wb") as fh:
        fh.truncate(total * nch * 2)
    out = np.memmap(path, dtype="<i2", mode="r+", shape=(total, nch))
    sign_arr = np.array(sign, dtype=np.int32)
    flip = bool((sign_arr < 0).any())
    clipped = 0
    n_rec = raw.shape[0]
    step = max(1, CHUNK_BYTES // (2 * raw.shape[1]))
    for r0 in range(0, n_rec, step):
        r1 = min(n_rec, r0 + step)
        block = np.empty((r1 - r0, n, nch), dtype=np.int16)
        for k, i in enumerate(chosen):
            block[:, :, k] = raw[r0:r1, starts[i]:starts[i] + n]
        if flip:
            b32 = block.astype(np.int32) * sign_arr
            clipped += int((b32 > 32767).sum())
            block = np.clip(b32, -32768, 32767).astype(np.int16)
        for j, r in enumerate(range(r0, r1)):
            out[pos[r]:pos[r] + n] = block[j]
    out.flush()
    del out
    return clipped


def write_evt(path: Path, events: list, gaps: list, t0: float, fs: float) -> dict:
    """Annotations (and "<text> end" at the end of one with a duration) and
    gap markers, in ms from .lfp sample 0, time-sorted.  Returns the counts."""
    rows, before, with_dur = [], 0, 0
    for on, du, text in events:
        t = (on - t0) * 1000.0
        before += t < 0
        rows.append((t, text))
        if du:
            with_dur += 1
            rows.append((t + du * 1000.0, f"{text} end"))
    for a, b in gaps:
        rows.append((a / fs * 1000.0, "gap start"))
        rows.append((b / fs * 1000.0, "gap end"))
    rows.sort(key=lambda x: x[0])
    with open(path, "w", encoding="utf-8") as fh:
        for t, text in rows:
            fh.write(f"{t:.3f}\t{text}\n")
    return {"nAnnotations": len(events), "withDuration": with_dur,
            "gapMarkers": 2 * len(gaps), "beforeLfpStart": int(before)}


def recording_id(rid: str, keep_personal: bool) -> tuple[str, str]:
    """The recording id as copied, and the description made from it.

    EDF+: "Startdate dd-MMM-yyyy admincode technician equipment …" (X =
    unknown).  The technician is a person's name: it is replaced by
    "withheld" unless keep_personal, and never goes into the description.
    A plain-EDF recording id is free text, copied as it is, no description.
    """
    if not rid.startswith("Startdate "):
        return rid, ""
    parts = rid.split()
    if not keep_personal and len(parts) > 3 and parts[3] != "X":
        parts[3] = "withheld"
    fields = parts[2:3] + parts[4:]          # admincode, equipment, additional
    return " ".join(parts), " ".join(x for x in fields if x != "X")


def header_metadata(h: dict, edf: Path, subtype: str, n_rec: int, keep_patient_id: bool) -> dict:
    when = recorded_at(h)
    rid, comment = recording_id(h["recordingId"], keep_patient_id)
    return {
        "format": subtype, "version": h["version"], "sourceFile": edf.name, "fileSize": edf.stat().st_size,
        "recordedAt": when.isoformat() if when else None,
        "startDate": h["startDate"], "startTime": h["startTime"],
        "recordingId": rid, "comment": comment or None,
        "reserved": h["reserved"], "headerBytes": h["headerBytes"],
        "nRecordsHeader": h["nRecords"], "nRecordsRead": int(n_rec),
        "recordDuration_s": h["recordDuration"], "nSignals": h["nSignals"],
        "patientId": h["patientId"] if keep_patient_id else "not copied (keepPatientId: false)",
    }


# ── Conversion ───────────────────────────────────────────────────────────────

def convert(edf: Path, base: Path, meta_path: Path, channels_spec=None, evt_id="edf",
            keep_patient_id=False) -> dict:
    """Write BASE.lfp, BASE.<evt_id>.evt and the metadata; return sourceRecording."""
    if len(evt_id) != 3 or evt_id.isdigit() or not re.fullmatch(r"[A-Za-z0-9_-]{3}", evt_id):
        raise EdfError(f"evtId {evt_id!r}: NeuroScope needs exactly 3 characters (letters, digits, _ or -), not all digits")
    h = read_header(edf)
    sig = h["signals"]
    findings: list[str] = []
    dur = h["recordDuration"]
    if dur <= 0:
        raise EdfError("data record duration is 0: the file holds annotations only")

    # What the file holds
    rec_len = sum(s["samplesPerRecord"] for s in sig)          # int16 samples per data record
    n_rec = count_records(h, edf.stat().st_size, 2 * rec_len, findings)
    annot_idx = [i for i, s in enumerate(sig) if s["label"] == ANNOT_LABEL]
    data_idx = [i for i, s in enumerate(sig) if s["label"] != ANNOT_LABEL]
    if not data_idx:
        raise EdfError("the file has no data channels")
    subtype = h["reserved"][:5] if h["reserved"].startswith(("EDF+C", "EDF+D")) else "EDF"
    if subtype != "EDF" and not annot_idx:
        raise EdfError(f"{subtype} file without an '{ANNOT_LABEL}' signal")

    # What is exported
    chosen = select_channels(channels_spec, data_idx, sig, findings)
    n = sig[chosen[0]]["samplesPerRecord"]
    if n < 1:
        raise EdfError("the chosen channels have no samples in a data record")
    fs = n / dur
    fs_yaml = rate_value(fs)
    starts = np.concatenate([[0], np.cumsum([s["samplesPerRecord"] for s in sig])])  # signal offsets in a record
    raw = np.memmap(edf, dtype="<i2", mode="r", offset=h["headerBytes"], shape=(n_rec, rec_len))

    onsets, events = read_timeline(raw, starts, annot_idx, subtype, dur, findings)
    t0, pos, total, segments, gaps = place_records(onsets, fs, n, subtype, findings)
    chan_meta, sign = channel_scales(sig, chosen, findings)

    # Outputs, under .partial names until all three are complete
    lfp, evt = Path(f"{base}.lfp"), Path(f"{base}.{evt_id}.evt")
    clipped = write_lfp(partial_path(lfp), raw, starts, chosen, n, pos, total, sign)
    del raw
    if clipped:
        findings.append(f"{clipped} samples at -32768 on inverted channels have no positive counterpart: written as 32767")
    evt_counts = write_evt(partial_path(evt), events, gaps, t0, fs)
    if evt_counts["beforeLfpStart"]:
        findings.append(f"{evt_counts['beforeLfpStart']} annotations precede the first data record: negative times in the .evt")

    uvpc = chan_meta[0]["uvPerCount"]
    acq = {
        "nBits": 16, "nChannels": len(chosen), "samplingRate": fs_yaml,
        # NeuroScope: µV per count = voltageRange · 1e6 / (2^16 · amplification)
        "voltageRange": uvpc * 65536 * 1000 / 1e6, "amplification": 1000, "offset": 0,
        "bitResolution_uV": uvpc, "nSamples": total, "duration_s": total / fs,
    }
    meta = {"sourceRecording": {
        "converter": "process_edfconvert.py",
        "header": header_metadata(h, edf, subtype, n_rec, keep_patient_id),
        "signals": [{"edfSignal": i + 1, **s, "samplingRate": rate_value(s["samplesPerRecord"] / dur),
                     "exported": i in chosen} for i, s in enumerate(sig)],
        "export": {
            "file": lfp.name, "acquisitionSystem": acq,
            "fieldPotentials": {"lfpSamplingRate": fs_yaml},
            "sessionFiles": [{"extension": "lfp", "samplingRate": fs_yaml}],
            "firstRecordOnset_s": t0,
            "segments": [{"start_s": a / fs, "duration_s": (b - a) / fs, "startSample": a, "nSamples": b - a}
                         for a, b in segments],
            "gaps": [{"start_s": a / fs, "end_s": b / fs} for a, b in gaps],
            "channels": chan_meta,
        },
        "eventFile": {"file": evt.name, **evt_counts},
        "findings": findings,
    }}
    with open(partial_path(meta_path), "w", encoding="utf-8") as fh:
        yaml.safe_dump(meta, fh, sort_keys=False, allow_unicode=True, width=4096)
    # Only a complete conversion leaves outputs: a partial .lfp would make the
    # step skip itself next time ("outputs exist").
    for p in (lfp, evt, meta_path):
        os.replace(partial_path(p), p)
    return meta["sourceRecording"]


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0].strip())
    ap.add_argument("edf", type=Path)
    ap.add_argument("base", help="output base name (BASE.lfp, BASE.<id>.evt)")
    ap.add_argument("--meta", required=True, type=Path, help="sourceRecording YAML to write")
    ap.add_argument("--channels", help="1-based indices / ranges and/or labels of the data channels, e.g. 1-19,EKGl")
    ap.add_argument("--evt-id", default="edf")
    ap.add_argument("--keep-patient-id", action="store_true", help="copy the EDF patient field and the technician's name into the metadata")
    a = ap.parse_args(argv)
    if not a.edf.is_file():
        print(f"error: {a.edf} not found", file=sys.stderr)
        return 2
    base = Path(a.base)
    try:
        sr = convert(a.edf, base, a.meta, a.channels, a.evt_id, a.keep_patient_id)
    except EdfError as e:
        print(f"error: {a.edf}: {e}", file=sys.stderr)
        return 1
    except OSError as e:                     # an output that cannot be written
        print(f"error: {e}", file=sys.stderr)
        return 1
    finally:
        for p in (Path(f"{base}.lfp"), Path(f"{base}.{a.evt_id}.evt"), a.meta):
            partial_path(p).unlink(missing_ok=True)
    ex = sr["export"]
    acq = ex["acquisitionSystem"]
    print(f"  {sr['header']['format']}: {acq['nChannels']} channels @ {acq['samplingRate']:g} Hz, "
          f"{acq['duration_s']:.3f} s in {len(ex['segments'])} segment(s), {len(ex['gaps'])} gap(s), "
          f"{sr['eventFile']['nAnnotations']} annotations, {acq['bitResolution_uV']:.4g} uV/count")
    for f in sr["findings"]:
        print(f"  finding: {f}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
