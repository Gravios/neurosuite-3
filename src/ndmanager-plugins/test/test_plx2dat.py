#!/usr/bin/env python3
"""Round-trip test for ndm_plx2dat (Plexon .plx / .pl2 → .dat + YAML).

Builds synthetic PLX and PL2 files with an independent writer (this file
re-encodes both layouts from the format notes, so it is a second witness,
separate from the reader), converts them with process_plxconvert, merges the
metadata with process_sourceyaml.py, and checks:

  1. the .dat holds exactly the written int16 samples, interleaved, with the
     recording pause zero-filled at its true position;
  2. the same recording in PLX and PL2 gives byte-identical .dat files;
  3. channel selection, empty-channel handling and pad-to-zero;
  4. metadata: header fields, per-channel scale, spike/event counts, device
     settings, gaps — in the session YAML and the sidecar;
  5. negative controls: truncated file, bad header record type, mixed rates,
     an off-grid block, and a non-Plexon file are all reported, not silently
     converted.

The binary is taken from $PROCESS_PLXCONVERT_BIN, else PATH; when absent (a
source-only checkout) the test says SKIPPED and exits 0.

Exits nonzero on failure (repo test convention).
"""
import os
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
import yaml

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.normpath(os.path.join(HERE, "..", "scripts"))
MERGE = os.path.join(SCRIPTS, "process_sourceyaml.py")
BIN = os.environ.get("PROCESS_PLXCONVERT_BIN") or shutil.which("process_plxconvert")

fails = 0


def check(name, cond):
    global fails
    print(f"  [{'PASS' if cond else 'FAIL'}] {name}")
    if not cond:
        fails += 1


# ── synthetic recording ────────────────────────────────────────────────────
CLOCK = 40000
WB_RATE = 40000
FP_RATE = 1000
N_WB = 4                       # WB03 is enabled but never records (no data)
SEG = [(120, 6000), (9000, 4000)]   # (first tick, n samples) — a pause between
BLOCK = 997                    # odd block size: blocks do not align to anything
rng = np.random.default_rng(7)
WB = {i: [rng.integers(-30000, 30000, n, dtype=np.int16) for _, n in SEG]
      for i in range(N_WB) if i != 2}
# Extra streams.  AI starts 57 ticks after the .dat origin — off its own
# 40-tick grid — so the export must pad one sample and report the offset.
AI_SEG = [(177, 150), (9017, 100)]          # (first tick, n samples at 1 kHz)
N_AI, N_SPKC = 4, 2
AI = {i: [rng.integers(-500, 500, n, dtype=np.int16) for _, n in AI_SEG] for i in range(N_AI)}
SPKC = {i: [rng.integers(-900, 900, n, dtype=np.int16) for _, n in SEG] for i in range(N_SPKC)}
N_ANALOG = N_WB + 2 + N_AI + N_SPKC
FP = {i: [rng.integers(-2000, 2000, n // 40, dtype=np.int16) for _, n in SEG]
      for i in range(2)}
SPIKES = [(500 + 37 * k, k % 3, k % 2) for k in range(60)]   # (tick, channel, unit)
SPIKES += [(60, 2, 1), (13500, 2, 0)]     # SPK03: one before, one after the .dat
EVENTS = [(1000 + 400 * k, 0, 1) for k in range(10)] + [(2222, 1, 0x8001), (40, 1, 0x8002)]
WF = 8
# A distinct waveform per spike, so order and content are both checked.
WAVES = [(np.arange(WF) * 3 + 100 * k - 2000).astype(np.int16) for k in range(len(SPIKES))]
THRESH = -120
UPC_V = 1.52587890625e-07      # volts per count (PL2)


def expected_dat(pad_to_zero=False, chans=range(N_WB)):
    t0 = 0 if pad_to_zero else SEG[0][0]
    total = SEG[-1][0] + SEG[-1][1] - t0
    out = np.zeros((total, len(chans)), np.int16)
    for j, i in enumerate(chans):
        if i not in WB:
            continue
        for (t, n), d in zip(SEG, WB[i]):
            out[t - t0:t - t0 + n, j] = d
    return out


def blocks(seg_data, rate, segs=SEG):
    """[(tick, samples)] split into BLOCK-sized pieces."""
    tps = CLOCK // rate
    out = []
    for (t, _), d in zip(segs, seg_data):
        for a in range(0, len(d), BLOCK):
            out.append((t + a * tps, d[a:a + BLOCK]))
    return out


# ── PLX writer (Plexon 1 layout, version 107) ──────────────────────────────
def _name(s, n=32):
    return s.encode().ljust(n, b"\0")


def write_plx(path, *, truncate=0, bad_rate=False, two_waves=False):
    hdr = bytearray(7504)
    hdr[0:4] = b"PLEX"
    struct.pack_into("<i", hdr, 4, 107)
    hdr[8:8 + 11] = b"synthetic 1"
    struct.pack_into("<14i", hdr, 136, CLOCK, 3, 2, N_ANALOG, WF, 2,
                     2024, 9, 4, 15, 11, 11, 0, WB_RATE)
    struct.pack_into("<d", hdr, 192, 13000.0)
    struct.pack_into("<4B", hdr, 200, 1, 1, 16, 16)
    struct.pack_into("<3H", hdr, 204, 5000, 5000, 1000)
    hdr[210:210 + 8] = b"OmniPlex"
    out = bytearray(hdr)
    for c in range(3):
        b = bytearray(1020)
        b[0:32] = _name(f"SPK{c + 1:02d}")
        struct.pack_into("<9i", b, 64, c, WB_RATE, c, 0, 32, 0, THRESH, 1, 2)
        out += b
    for c in range(2):
        b = bytearray(296)
        b[0:32] = _name(["EVT01", "Strobed"][c])
        struct.pack_into("<i", b, 32, c)
        out += b
    for i in range(N_WB):
        b = bytearray(296)
        b[0:32] = _name(f"WB{i + 1:02d}")
        rate = 30000 if (bad_rate and i == 1) else WB_RATE
        struct.pack_into("<6i", b, 32, i, rate, 1, 1, 1000, -1)
        out += b
    for i in range(2):
        b = bytearray(296)
        b[0:32] = _name(f"FP{i + 1:02d}")
        struct.pack_into("<6i", b, 32, 100 + i, FP_RATE, 1, 1, 1000, -1)
        out += b
    for prefix, n, base, rate in (("AI", N_AI, 200, FP_RATE), ("SPKC", N_SPKC, 300, WB_RATE)):
        for i in range(n):
            b = bytearray(296)
            b[0:32] = _name(f"{prefix}{i + 1:02d}")
            struct.pack_into("<6i", b, 32, base + i, rate, 1, 1, 1000, -1)
            out += b

    def blk(btype, ts, ch, unit, data, nwf=1):
        n = len(data)
        return (struct.pack("<hHIhHhh", btype, ts >> 32, ts & 0xFFFFFFFF, ch, unit,
                            nwf if n else 0, n // nwf if n else 0) + np.asarray(data, "<i2").tobytes())

    recs = []
    for i, segs in WB.items():
        for t, d in blocks(segs, WB_RATE):
            recs.append((t, 0, blk(5, t, i, 0, d)))
    for i, segs in FP.items():
        for t, d in blocks(segs, FP_RATE):
            recs.append((t, 1, blk(5, t, 100 + i, 0, d)))
    for i, segs in AI.items():
        for t, d in blocks(segs, FP_RATE, AI_SEG):
            recs.append((t, 1, blk(5, t, 200 + i, 0, d)))
    for i, segs in SPKC.items():
        for t, d in blocks(segs, WB_RATE):
            recs.append((t, 1, blk(5, t, 300 + i, 0, d)))
    for k, (t, ch, u) in enumerate(SPIKES):
        if two_waves:     # stereotrode-style: two waveforms per spike, stored one after the other
            recs.append((t, 2, blk(1, t, ch, u, np.concatenate([WAVES[k], -WAVES[k]]), nwf=2)))
        else:
            recs.append((t, 2, blk(1, t, ch, u, WAVES[k])))
    for t, ch, v in EVENTS:
        recs.append((t, 3, blk(4, t, ch, v, [])))
    recs.sort(key=lambda r: (r[0], r[1]))
    for _, _, b in recs:
        out += b
    if truncate:
        out = out[:-truncate]
    Path(path).write_bytes(bytes(out))


# ── PL2 writer (layout of OpenReadout docs/formats/plexon.md) ──────────────
def _rec(kind, src, words, body_head, body):
    head = struct.pack("<BBH", kind, src, words & 0xFFFF) + body_head
    head = head.ljust(16, b"\0")
    pad = (-len(body)) % 16
    return head + body + b"\0" * pad


SETTINGS_XML = (b"range=2.500000 rate=1000\0\x01\x02Spike Separator\0"
                b"<Settings>\r\n\t<m_highpassFreq>300</m_highpassFreq>\r\n"
                b"\t<m_inputSamplingRate>40000</m_inputSamplingRate>\r\n</Settings>\r\n"
                b"<Settings CompactMode=\"1\"><CommandBars Schema=\"34\"/></Settings>")


def write_pl2(path, *, bad_header=False, off_grid=False, truncate=0, bad_counts=False,
              reverse=False):
    n_spk, n_ana, n_dig = 3, N_ANALOG, 2
    hdr = bytearray(0x480)
    hdr[0] = 0xFE
    hdr[10:16] = b"PLEXON"
    hdr[0xE0:0xE0 + 11] = b"synthetic 2"
    hdr[0x1E0:0x1E0 + 8] = b"OmniPlex"
    hdr[0x220:0x220 + 6] = b"1.11.0"
    struct.pack_into("<9I", hdr, 0x230, 11, 11, 15, 4, 8, 124, 3, 247, 1)
    struct.pack_into("<d", hdr, 0x258, float(CLOCK))
    struct.pack_into("<2I", hdr, 0x260, n_spk + n_ana + n_dig, n_spk)
    struct.pack_into("<I", hdr, 0x26C, n_ana)
    struct.pack_into("<I", hdr, 0x274, n_dig)
    heads = bytearray()
    for c in range(n_spk):
        b = bytearray(2592)
        b[0], b[1] = (0xD4 if (bad_header and c == 1) else 0xD5), 6
        b[16:80] = _name(f"SPK{c + 1:02d}", 64)
        struct.pack_into("<4I", b, 0x50, 6, c + 1, 1, 1)
        b[0x60:0x65] = b"Volts"
        struct.pack_into("<2d", b, 0x70, float(WB_RATE), UPC_V)
        struct.pack_into("<IiI", b, 0x80, WF, THRESH, 2)
        units = np.bincount([u for _, ch, u in SPIKES if ch == c], minlength=2)
        for u, n in enumerate(units):
            struct.pack_into("<Q", b, 0xA0 + 8 * u, int(n) + (1 if bad_counts and c == 0 else 0))
        heads += b
    analog = [(f"WB{i + 1:02d}", 3, i + 1, WB_RATE) for i in range(N_WB)] + \
             [(f"FP{i + 1:02d}", 7, i + 1, FP_RATE) for i in range(2)] + \
             [(f"AI{i + 1:02d}", 8, i + 1, FP_RATE) for i in range(N_AI)] + \
             [(f"SPKC{i + 1:02d}", 4, i + 1, WB_RATE) for i in range(N_SPKC)]
    for name, src, ch, rate in analog:
        b = bytearray(512)
        b[0], b[1] = 0xD4, src
        b[16:80] = _name(name, 64)
        struct.pack_into("<4I", b, 0x50, src, ch, 1, 1)
        b[0x60:0x65] = b"Volts"
        struct.pack_into("<2d", b, 0x70, float(rate), UPC_V)
        b[0xD8:0xD8 + 19] = b"Plexon Mini DigiAmp"
        b[0x118:0x118 + 28] = b"Generic N-channel Electrodes"
        heads += b
    for c in range(n_dig):
        b = bytearray(368)
        b[0], b[1] = 0xD6, 9
        b[16:80] = _name(["EVT01", "Strobed"][c], 64)
        struct.pack_into("<4I", b, 0x50, 9, c + 1, 1, 1)
        b[0x80:0x80 + 17] = b"Single-bit events"
        b[0xC0:0xC0 + 20] = b"Plexon Digital Input"
        heads += b
    headers_end = 0x480 + len(heads)
    settings = SETTINGS_XML + b"\0" * ((-len(SETTINGS_XML)) % 16)
    data_start = headers_end + len(settings)

    recs = []
    for i, segs in WB.items():
        for t, d in blocks(segs, WB_RATE):
            n = len(d)
            recs.append((t, 0, _rec(0x42, 3, n, struct.pack("<HHQ", i + 1, n, t),
                                    d.astype("<i2").tobytes())))
    for i, segs in FP.items():
        for t, d in blocks(segs, FP_RATE):
            if off_grid and i == 0 and t > SEG[0][0]:
                t += 13              # 13 ticks = 0.325 samples at 1 kHz: off the grid
            n = len(d)
            recs.append((t, 1, _rec(0x42, 7, n, struct.pack("<HHQ", i + 1, n, t),
                                    d.astype("<i2").tobytes())))
    for src, segs_by_ch, rate, segs in ((8, AI, FP_RATE, AI_SEG), (4, SPKC, WB_RATE, SEG)):
        for i, data in segs_by_ch.items():
            for t, d in blocks(data, rate, segs):
                n = len(d)
                recs.append((t, 1, _rec(0x42, src, n, struct.pack("<HHQ", i + 1, n, t),
                                        d.astype("<i2").tobytes())))
    for c in range(n_spk):
        sp = sorted((t, u, k) for k, (t, ch, u) in enumerate(SPIKES) if ch == c)
        # two records per channel, so a reversed file holds them out of order
        for part in (sp[:len(sp) // 2], sp[len(sp) // 2:]):
            if not part:
                continue
            ts = np.array([t for t, _, _ in part], "<u8")
            us = np.array([u for _, u, _ in part], "<u2")
            wf = np.concatenate([WAVES[k] for _, _, k in part]).astype("<i2")
            body = ts.tobytes() + us.tobytes() + wf.tobytes()
            recs.append((int(ts[0]), 2, _rec(0x31, 6, 0xBEEF,
                                             struct.pack("<HHI", c + 1, WF, len(part)), body)))
    for c in range(n_dig):
        ev = [(t, v) for t, ch, v in EVENTS if ch == c]
        ts = np.array([t for t, _ in ev], "<u8")
        vs = np.array([v for _, v in ev], "<u2")
        recs.append((int(ts[0]), 3, _rec(0x5A, 9, 0, struct.pack("<HH", c + 1, len(ev)),
                                         ts.tobytes() + vs.tobytes())))
    recs.sort(key=lambda r: (r[0], r[1]), reverse=reverse)
    data = b"".join(r for _, _, r in recs)
    duration = SEG[-1][0] + SEG[-1][1]
    end = _rec(0x59, 0, 10, b"", struct.pack("<QQ", 0, duration) + b"\0" * 4)   # 48 bytes
    footer_start = data_start + len(data) + len(end)
    footer = _rec(0xDE, 0, 8, b"", b"\0" * 16)
    struct.pack_into("<6Q", hdr, 0x20, headers_end, data_start, footer_start,
                     footer_start, 0, duration)
    out = bytes(hdr) + bytes(heads) + settings + data + bytes(end) + footer
    if truncate:
        out = out[:footer_start - truncate]
    Path(path).write_bytes(out)


def expected_stream(data, segs, nch, tps, origin):
    """Independent model of an aligned extra-stream file: sample 0 is the last
    point of the stream's own grid at or before the .dat origin."""
    first = segs[0][0]
    t0 = first - ((first - origin) // tps) * tps if first >= origin else first
    total = (segs[-1][0] - t0) // tps + segs[-1][1]
    out = np.zeros((total, nch), np.int16)
    for i in range(nch):
        for (t, n), d in zip(segs, data[i]):
            a = (t - t0) // tps
            out[a:a + n, i] = d
    return t0, out


def expected_spikes(group, t0=None):
    """Independent model of .pxres/.pxclu/.pxspk for spike channel group-1."""
    t0 = SEG[0][0] if t0 is None else t0
    end = SEG[-1][0] + SEG[-1][1] - SEG[0][0]          # .dat length (no padding)
    if t0 == 0:
        end = SEG[-1][0] + SEG[-1][1]
    rows = sorted((t - t0, u, k) for k, (t, ch, u) in enumerate(SPIKES)
                  if ch == group - 1 and 0 <= t - t0 < end)
    res = "".join(f"{x}\n" for x, _, _ in rows)
    ids = [u + 1 for _, u, _ in rows]
    clu = f"{max(max(ids), 1) + 1}\n" + "".join(f"{i}\n" for i in ids)
    spk = np.concatenate([WAVES[k] for _, _, k in rows]).astype("<i2").tobytes()
    return res, clu, spk


def spike_files(d, base, group):
    return (Path(d, f"{base}.pxres.{group}").read_text(), Path(d, f"{base}.pxclu.{group}").read_text(),
            Path(d, f"{base}.pxspk.{group}").read_bytes())


def read_px(path, nch):
    return np.fromfile(path, "<i2").reshape(-1, nch)


def expected_evt(pad_to_zero=False):
    t0 = 0 if pad_to_zero else SEG[0][0]
    name = {0: "EVT01", 1: "Strobed"}
    lines = [((t - t0) / CLOCK * 1000.0, i,
              name[ch] + (f" {v}" if ch == 1 else "")) for i, (t, ch, v) in enumerate(EVENTS)]
    k = len(lines)
    for (a, n), (b, _) in zip(SEG[:-1], SEG[1:]):
        lines.append(((a + n - t0) / CLOCK * 1000.0, k, "gap start"))
        lines.append(((b - t0) / CLOCK * 1000.0, k + 1, "gap end"))
        k += 2
    lines.sort(key=lambda x: (x[0], x[1]))
    return "".join(f"{ms:.6f}\t{lab}\n" for ms, _, lab in lines)


# ── harness ─────────────────────────────────────────────────────────────────
SESSION_YAML = """\
# session file — this comment must survive (ruamel) the update
parameters:
  version: '1.0'
generalInfo:
  date: ~
  description: ~
acquisitionSystem:
  nBits: 16
  nChannels: ~
  samplingRate: ~
  voltageRange: 20
  amplification: 1000
  offset: 0
files:
  - samplingRate: 1250
    extension: lfp
programs:
  - name: ndm_plx2dat
    parameters:
      - {name: plexonFile, value: rec.pl2, status: Mandatory}
"""


def run(args):
    p = subprocess.run([BIN] + args, capture_output=True, text=True)
    return p.returncode, p.stdout + p.stderr


def convert(d, src, base="sess", extra=()):
    yml = Path(d, f"{base}.yaml")
    yml.write_text(SESSION_YAML)
    meta = Path(d, f"{base}.plexon.yaml")
    rc, out = run([*extra, "--chunk", "1500", "--meta", str(meta), str(src), str(Path(d, base))])
    if rc == 0:
        p = subprocess.run([sys.executable, "-I", MERGE, "--param-file", str(yml), "--meta", str(meta)],
                           capture_output=True, text=True)
        rc, out = p.returncode, out + p.stdout + p.stderr
    dat = Path(d, f"{base}.dat")
    arr = None
    if dat.exists():
        raw = np.fromfile(dat, "<i2")
        nch = yaml.safe_load(yml.read_text())["acquisitionSystem"]["nChannels"]
        arr = raw.reshape(-1, nch)
    return rc, out, arr, yml


def main():
    if not BIN or not os.path.isfile(BIN):
        print("SKIPPED: process_plxconvert not found (set PROCESS_PLXCONVERT_BIN)")
        return 0
    with tempfile.TemporaryDirectory() as d:
        plx, pl2 = Path(d, "rec.plx"), Path(d, "rec.pl2")
        write_plx(plx)
        write_pl2(pl2)

        print("PLX → .dat")
        rc, out, arr, yml = convert(d, plx, "a")
        check("exit 0", rc == 0)
        exp = expected_dat()
        check("samples, interleave and gap position", arr is not None and arr.shape == exp.shape
              and np.array_equal(arr, exp))
        doc = yaml.safe_load(yml.read_text())
        acq = doc["acquisitionSystem"]
        check("acquisitionSystem nChannels/samplingRate",
              acq["nChannels"] == N_WB and acq["samplingRate"] == WB_RATE)
        # PLX v107: µV/count = maxMV / (0.5·2^bits·gain·preamp) · 1e3
        uv = 5000 / (0.5 * 2 ** 16 * 1 * 1000) * 1e3
        check("bitResolution_uV from PLX gain formula",
              abs(acq["bitResolution_uV"] - uv) < 1e-9)
        check("amplification consistent with resolution",
              abs(20e6 / (65536 * acq["amplification"]) - uv) / uv < 0.01)
        sr = doc["sourceRecording"]
        check("PLX header version/clock/date", sr["header"]["version"] == 107
              and sr["header"]["timestampClock_hz"] == CLOCK
              and sr["header"]["recordedAt"] == "2024-09-04T15:11:11")
        check("generalInfo.date filled", str(doc["generalInfo"]["date"]) == "2024-09-04")
        ex = sr["export"]
        check("t0 and gap listed", ex["firstSampleTimestamp_ticks"] == SEG[0][0]
              and ex["nSegments"] == 2 and ex["gaps"][0]["afterSample"] == SEG[0][1]
              and ex["gaps"][0]["nSamples"] == SEG[1][0] - SEG[0][0] - SEG[0][1])
        check("empty channel kept and flagged", ex["channels"][2]["hasData"] is False
              and not arr[:, 2].any())
        spk = {c["name"]: c for c in sr["spikeChannels"]}
        check("spike counts per unit", spk["SPK01"]["nSpikes"] == 20
              and sum(spk["SPK02"]["unitCounts"].values()) == 20)
        check("event counts", {c["name"]: c["nEvents"] for c in sr["eventChannels"]}
              == {"EVT01": 10, "Strobed": 2})
        evt_a = Path(d, "a.plx.evt").read_text()
        check(".evt: exact lines (ms from .dat start, sorted, labels, gap markers)",
              evt_a == expected_evt())
        check(".evt: event before the .dat start reported",
              sr["eventFile"]["beforeDatStart"] == 1
              and any("precede .dat sample 0" in f for f in sr.get("findings", [])))
        check("comment preserved (ruamel) or noted",
              "this comment must survive" in yml.read_text() or "ruamel" in out)
        check("programs block kept", doc["programs"][0]["name"] == "ndm_plx2dat")
        check("sidecar written", Path(d, "a.plexon.yaml").exists())

        print("extra streams (PLX, auto)")
        t0_ai, exp_ai = expected_stream(AI, AI_SEG, N_AI, 40, SEG[0][0])
        check("auto exports AI and FP, skips SPKC",
              Path(d, "a.pxai").exists() and Path(d, "a.pxfp").exists()
              and not Path(d, "a.pxspkc").exists())
        check(".pxai samples, aligned to the .dat origin on its own grid",
              np.array_equal(read_px(Path(d, "a.pxai"), N_AI), exp_ai))
        _, exp_fpx = expected_stream(FP, [(t, n // 40) for t, n in SEG], 2, 40, SEG[0][0])
        check(".pxfp samples", np.array_equal(read_px(Path(d, "a.pxfp"), 2), exp_fpx))
        xs = {x["stream"]: x for x in sr["extraStreams"]}
        check("AI offset and origin recorded",
              xs["AI"]["firstSampleTimestamp_ticks"] == t0_ai == 137
              and abs(xs["AI"]["offsetFromDat_s"] - 17 / CLOCK) < 1e-12
              and xs["AI"]["nSegments"] == 2 and xs["AI"]["channels"][0]["name"] == "AI01")
        files = doc["files"]
        check("files: keeps lfp, adds pxai (same channel count as the .dat)",
              {"samplingRate": 1250, "extension": "lfp"} in files
              and {"samplingRate": 1000, "extension": "pxai"} in files)
        check("files: omits pxfp (2 channels ≠ 4) and says why",
              not any(f.get("extension") == "pxfp" for f in files)
              and xs["FP"]["listedInSessionFiles"] is False
              and any(f.startswith("FP: 2 channels") for f in sr.get("findings", [])))

        print("online spikes (PLX)")
        check("PLX spike groups 1-3 written (header channels 0-2 → header order)",
              all(Path(d, f"a.{t}.{g}").exists() for t in ("pxres", "pxclu", "pxspk") for g in (1, 2, 3)))
        check("spikes: times, cluster ids (unit + 1) and waveforms exact, per group",
              all(spike_files(d, "a", g) == expected_spikes(g) for g in (1, 2, 3)))
        osp = {g["group"]: g for g in sr["onlineSpikes"]["groups"]}
        g3 = osp.get(3, {})
        check("spikes outside the .dat counted, not written",
              g3.get("skippedBeforeDat") == 1 and g3.get("skippedAfterDat") == 1
              and g3.get("nSpikes") == 20
              and any(f.startswith("SPK03: 1 spikes before") for f in sr.get("findings", [])))
        res1 = Path(d, "a.pxres.1").read_bytes()
        check("pxres is text a .res reader detects as text (first byte a digit)",
              res1[:1].isdigit() and Path(d, "a.pxspk.1").stat().st_size == 20 * WF * 2)

        two = Path(d, "two.plx")
        write_plx(two, two_waves=True)
        rc, _, _, ymt = convert(d, two, "w2")
        g1 = [k for k, (t, ch, u) in enumerate(SPIKES) if ch == 0]
        exp_two = np.stack([np.stack([WAVES[k], -WAVES[k]], axis=1) for k in g1]).astype("<i2").tobytes()
        grp = {g["group"]: g for g in yaml.safe_load(ymt.read_text())["sourceRecording"]["onlineSpikes"]["groups"]}
        check("two waveforms per spike → .pxspk sample-major, channel fastest",
              rc == 0 and Path(d, "w2.pxspk.1").read_bytes() == exp_two
              and grp.get(1, {}).get("nChannels") == 2)

        print("PL2 → .dat")
        rc, out, arr2, yml2 = convert(d, pl2, "b")
        check("exit 0", rc == 0)
        check("PL2 .dat byte-identical to PLX .dat",
              Path(d, "a.dat").read_bytes() == Path(d, "b.dat").read_bytes())
        sr2 = yaml.safe_load(yml2.read_text())["sourceRecording"]
        check("PL2 application/version/date", sr2["header"]["application"] == "OmniPlex"
              and sr2["header"]["applicationVersion"] == "1.11.0"
              and sr2["header"]["recordedAt"] == "2024-09-04T15:11:11")
        check("PL2 scale from units_per_count",
              abs(sr2["export"]["channels"][0]["uvPerCount"] - UPC_V * 1e6) < 1e-9)
        check("PL2 device/electrode text", sr2["export"]["channels"][0]["device"]
              == "Plexon Mini DigiAmp")
        check("PL2 spike counts match header (no count finding)",
              not any("header counts" in f for f in sr2.get("findings", [])))
        check("PL2 spike threshold in µV",
              abs(sr2["spikeChannels"][0]["threshold_uV"] - THRESH * UPC_V * 1e6) < 1e-3)
        check("PL2 device settings scraped, GUI layout ignored",
              sr2.get("deviceSettings") == [{"m_highpassFreq": 300, "m_inputSamplingRate": 40000}])
        check("PL2 event counts", {c["name"]: c["nEvents"] for c in sr2["eventChannels"]}
              == {"EVT01": 10, "Strobed": 2})
        check("PL2 .evt identical to PLX .evt", Path(d, "b.plx.evt").read_text() == evt_a)
        check("PL2 spike files identical to PLX (channels 1-3 → groups 1-3)",
              all(spike_files(d, "b", g) == spike_files(d, "a", g) for g in (1, 2, 3)))
        check("PL2 extra-stream files identical to PLX",
              Path(d, "b.pxai").read_bytes() == Path(d, "a.pxai").read_bytes()
              and Path(d, "b.pxfp").read_bytes() == Path(d, "a.pxfp").read_bytes())
        dig = {c["name"]: c for c in sr2["eventChannels"]}
        check("PL2 digital header text captured",
              dig["EVT01"].get("headerText") == ["Single-bit events", "Plexon Digital Input"])
        check("PL2 plain text outside <Settings> captured",
              sr2.get("deviceText") == ["range=2.500000 rate=1000", "Spike Separator"])

        rev = Path(d, "rev.pl2")
        write_pl2(rev, reverse=True)
        rc, _, _, _ = convert(d, rev, "r")
        check("records out of time order give the same .dat",
              rc == 0 and Path(d, "r.dat").read_bytes() == Path(d, "a.dat").read_bytes())
        srr = yaml.safe_load(Path(d, "r.yaml").read_text())["sourceRecording"]
        check("out-of-order spike records re-sorted to the same files",
              all(spike_files(d, "r", g) == spike_files(d, "a", g) for g in (1, 2, 3))
              and any("re-sorted" in f for f in srr.get("findings", [])))

        print("options")
        rc, _, arr, _ = convert(d, pl2, "c", ["--pad-to-zero", "true"])
        check("pad-to-zero aligns sample 0 with tick 0",
              rc == 0 and np.array_equal(arr, expected_dat(pad_to_zero=True)))
        check("pad-to-zero .evt times from tick 0",
              Path(d, "c.plx.evt").read_text() == expected_evt(pad_to_zero=True))
        check("pad-to-zero keeps the early spike",
              spike_files(d, "c", 3) == expected_spikes(3, t0=0))
        rc, _, _, _ = convert(d, pl2, "s1", ["--no-spikes"])
        check("--no-spikes writes no spike files",
              rc == 0 and not list(Path(d).glob("s1.pxres.*")))
        Path(d, "s2.pxclu.2").write_text("x")
        rc, out = run([str(pl2), str(Path(d, "s2"))])
        check("refuses to overwrite an existing .pxclu", rc == 3 and not Path(d, "s2.dat").exists())
        rc, _, _, _ = convert(d, pl2, "h", ["--evt-id", "ttl", "--no-evt"])
        check("--no-evt writes no event file",
              rc == 0 and not list(Path(d).glob("h.*.evt")))
        rc, _, _, _ = convert(d, pl2, "i", ["--evt-id", "ttl"])
        check("--evt-id names the file", rc == 0 and Path(d, "i.ttl.evt").exists())
        rc, out = run(["--evt-id", "123", str(pl2), str(Path(d, "j"))])
        check("all-digit event id refused (NeuroScope rule)", rc == 2)
        Path(d, "k.plx.evt").write_text("x")
        rc, out = run([str(pl2), str(Path(d, "k"))])
        check("refuses to overwrite an existing .evt", rc == 3)
        rc, _, arr, _ = convert(d, pl2, "e", ["--channels", "4,WB02"])
        check("channel spec (index + name, in given order)",
              rc == 0 and np.array_equal(arr, expected_dat(chans=[3, 1])))
        rc, _, arr, _ = convert(d, pl2, "f", ["--keep-empty", "false"])
        check("keep-empty false drops the empty channel",
              rc == 0 and np.array_equal(arr, expected_dat(chans=[0, 1, 3])))
        rc, _, arr, ymlf = convert(d, plx, "g", ["--stream", "FP"])
        exp_fp = np.zeros(((SEG[-1][0] + SEG[-1][1] - SEG[0][0]) // 40, 2), np.int16)
        for i in range(2):
            for (t, _), x in zip(SEG, FP[i]):
                a = (t - SEG[0][0]) // 40
                exp_fp[a:a + len(x), i] = x
        check("FP stream at 1 kHz", rc == 0 and np.array_equal(arr, exp_fp)
              and yaml.safe_load(ymlf.read_text())["acquisitionSystem"]["samplingRate"] == FP_RATE)
        rc, _, _, _ = convert(d, pl2, "x1", ["--extra-streams", "all"])
        check("extra-streams all includes SPKC", rc == 0 and Path(d, "x1.pxspkc").exists()
              and np.array_equal(read_px(Path(d, "x1.pxspkc"), N_SPKC),
                                 expected_stream(SPKC, SEG, N_SPKC, 1, SEG[0][0])[1]))
        rc, _, _, _ = convert(d, pl2, "x2", ["--extra-streams", "none"])
        check("extra-streams none writes no .px<stream> file",
              rc == 0 and not [q for q in Path(d).glob("x2.px*") if not q.suffix[1:].isdigit()])
        rc, _, _, _ = convert(d, pl2, "x3", ["--extra-streams", "ai"])
        check("extra-streams list (case-insensitive)", rc == 0 and Path(d, "x3.pxai").exists()
              and not Path(d, "x3.pxfp").exists())
        rc, out = run(["--extra-streams", "XYZ", str(pl2), str(Path(d, "x4"))])
        check("unknown extra stream is an error", rc == 1 and "XYZ" in out)
        Path(d, "x5.pxai").write_bytes(b"")
        rc, out = run([str(pl2), str(Path(d, "x5"))])
        check("refuses to overwrite an existing .pxai", rc == 3 and not Path(d, "x5.dat").exists())
        rc, out = run(["--dry-run", str(pl2)])
        check("dry-run summary", rc == 0 and "WB" in out and "FP" in out)
        check("dry-run lists the channels with data when some are empty",
              "with data: WB01-WB02, WB04" in out)
        rc, out = run(["--channels", "3", str(pl2), str(Path(d, "e1"))])
        check("empty selection names the channels that hold data",
              rc == 1 and "none of the selected WB channels (WB03) holds data; "
                          "channels with data: WB01-WB02, WB04" in out)
        for bad in ("~", "12abc", "0", "-5", ""):
            rc, out = run(["--chunk", bad, str(pl2), str(Path(d, "e2"))])
            check(f"--chunk '{bad}' refused with the option and value named",
                  rc == 2 and f"--chunk expects a positive integer (samples), got '{bad}'" in out
                  and "stoull" not in out)
        rc, out = run([str(pl2), str(Path(d, "a"))])
        check("refuses to overwrite an existing .dat", rc == 3)

        print("negative controls")
        bad = Path(d, "trunc.plx")
        write_plx(bad, truncate=500)
        rc, out, arr, ymlt = convert(d, bad, "t1")
        sr = yaml.safe_load(ymlt.read_text())["sourceRecording"]
        check("truncated PLX: converts whole blocks, reports truncation",
              rc == 0 and any("truncated" in f for f in sr.get("findings", [])))
        bad = Path(d, "trunc.pl2")
        write_pl2(bad, truncate=40)
        rc, out, arr, ymlt = convert(d, bad, "t2")
        sr = yaml.safe_load(ymlt.read_text())["sourceRecording"]
        check("truncated PL2: reports cut record / missing end record",
              rc == 0 and any("cut off" in f or "end-of-recording" in f
                              for f in sr.get("findings", [])))
        bad = Path(d, "badhdr.pl2")
        write_pl2(bad, bad_header=True)
        rc, out = run(["--dry-run", str(bad)])
        check("wrong channel-header record type is an error", rc != 0 and "0xd4" in out)
        bad = Path(d, "mixed.plx")
        write_plx(bad, bad_rate=True)
        rc, out, _, _ = convert(d, bad, "t3")
        check("mixed sampling rates in a stream refused", rc != 0 and "mix sampling rates" in out)
        bad = Path(d, "offgrid.pl2")
        write_pl2(bad, off_grid=True)
        rc, out, _, ymlo = convert(d, bad, "t4", ["--stream", "FP"])
        sr = yaml.safe_load(ymlo.read_text())["sourceRecording"]
        check("off-grid block timestamps reported",
              any("off the sample grid" in f for f in sr.get("findings", [])))
        bad = Path(d, "counts.pl2")
        write_pl2(bad, bad_counts=True)
        rc, out, _, ymlc = convert(d, bad, "t5")
        sr = yaml.safe_load(ymlc.read_text())["sourceRecording"]
        check("header vs record spike-count mismatch reported",
              any("SPK01: header counts" in f for f in sr.get("findings", [])))
        bad = Path(d, "noise.bin")
        bad.write_bytes(os.urandom(4096))
        rc, out = run(["--dry-run", str(bad)])
        check("non-Plexon file rejected", rc != 0 and "neither a PLX nor a PL2" in out)

    print(f"\n{'FAILED' if fails else 'OK'}: {fails} failure(s)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
