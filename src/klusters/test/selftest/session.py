#!/usr/bin/env python3
"""A synthetic session for the Klusters self-test harness (klusters_selftest.cpp).

make_session(dir, name) writes <base>.yaml, .fil (int16, NTOT channels), and for group 1
under the `standard` token: .res (int64), .clu (int32 header + ids), .spk (int16, sample-major
[s * nChan + ch]), .pca (PCAE v2, fitted here) and .fet (int32 nDims + int64 rows: PCs + time).

Two units (clusters 2 and 3) of distinct shapes on 4 channels, each spike placed with a
SUB-SAMPLE offset (the template is rendered at 16x and decimated at a random phase), and the
recorded .res DELIBERATELY JITTERED by -2..+2 samples around the true peak, so a realign has
whole-sample work to do and a super-sampled realign sub-sample work.

Binary formats mirror neurofileio (neurosuite-3 core): no byte order games, little-endian host.
"""
import os
import numpy as np
from pathlib import Path

SR = 20000
NTOT = 8                 # channels in the .fil
CHANS = [0, 1, 2, 3]     # the group's channels
NSAMP = 32
PEAK = 16                # 1-based peakSampleIndex
NCOMP = 3
PCAE_MAGIC = 0x50434145
PCAE_VERSION = 2


def template(kind, n, up):
    """A unit's waveform at `up` x the sampling, n * up ticks long, 4 channels, channel-major."""
    t = (np.arange(n * up) - (PEAK - 1) * up) / up      # samples relative to the peak
    if kind == 0:
        w = -500 * np.exp(-0.5 * (t / 1.6) ** 2) + 150 * np.exp(-0.5 * ((t - 4) / 3.0) ** 2)
        gains = np.array([1.0, 0.7, 0.3, 0.1])
    else:
        w = -350 * np.exp(-0.5 * (t / 2.4) ** 2) + 90 * np.exp(-0.5 * ((t - 7) / 4.0) ** 2)
        gains = np.array([0.2, 0.5, 1.0, 0.6])
    return gains[:, None] * w[None, :]


def write_pca(path, spk, nch, nsamp, ncomp):
    """Fit a PCAE basis (per channel: mean, leading eigenvectors of the window covariance)."""
    X = spk.reshape(len(spk), nsamp, nch)
    means = []
    evecs = []
    for ch in range(nch):
        x = X[:, :, ch].astype(np.float64)
        mu = x.mean(0)
        c = np.cov(x - mu, rowvar=False)
        w, v = np.linalg.eigh(c)
        order = np.argsort(w)[::-1][:ncomp]
        ev = v[:, order].T.copy()                        # [k][u]
        for k in range(ncomp):                            # sign: largest entry positive (fitPca)
            big = np.argmax(np.abs(ev[k]))
            if ev[k][big] < 0:
                ev[k] *= -1
        means.append(mu)
        evecs.append(ev.reshape(-1))                      # col-major [k * data2use + u]
    with open(path, "wb") as fh:
        np.array([PCAE_MAGIC, PCAE_VERSION, nch, nsamp, ncomp, 0, 1, 0, nch], np.int32).tofile(fh)
        for mu in means:
            mu.astype(np.float64).tofile(fh)
        for ev in evecs:
            ev.astype(np.float64).tofile(fh)
    return means, evecs


def project(spk, means, evecs, nch, nsamp, ncomp):
    X = spk.reshape(len(spk), nsamp, nch).astype(np.float64)
    out = np.zeros((len(spk), nch * ncomp), np.int64)
    for ch in range(nch):
        x = X[:, :, ch] - means[ch]
        ev = evecs[ch].reshape(ncomp, nsamp)
        out[:, ch * ncomp:(ch + 1) * ncomp] = np.rint(x @ ev.T).astype(np.int64)
    return out


def lag_basis(spk, nch, nsamp, lag):
    """The lag space's basis (formats/naming.md, _D<lag>4): per channel PC1 and PC2 fitted on the
    window [lag, nsamp - lag), laid out as process_pca --lag does on the window widened by the lag
    each side (here the whole waveform): PC1 at offsets 0, lag, 2 lag, PC2 at lag.  [ch][4][nsamp]."""
    X = spk.reshape(len(spk), nsamp, nch)
    d2u = nsamp - 2 * lag
    out = np.zeros((nch, 4, nsamp))
    for ch in range(nch):
        x = X[:, lag:lag + d2u, ch].astype(np.float64)
        w, v = np.linalg.eigh(np.cov(x - x.mean(0), rowvar=False))
        pc = v[:, np.argsort(w)[::-1][:2]].T
        for c, (comp, off) in enumerate(((0, 0), (0, lag), (0, 2 * lag), (1, lag))):
            out[ch, c, off:off + d2u] = pc[comp]
    return out


def lag_project(spk, basis, nch, nsamp):
    """The lag features: the waveforms as they are (not centred) through lag_basis."""
    X = spk.reshape(len(spk), nsamp, nch).astype(np.float64)
    out = np.zeros((len(spk), nch * 4), np.int64)
    for ch in range(nch):
        out[:, ch * 4:(ch + 1) * 4] = np.rint(X[:, :, ch] @ basis[ch].T).astype(np.int64)
    return out


def add_lag_space(base, made, group=1, method="standard", lag=3):
    """Add the lag space <method>_D<lag>4 to a session of make_session: its .fet and .pca (a PCAE
    basis that is not centred, with zero means), over the .spk of <method>.  Returns its token
    and its basis (lag_project gives the features of any waveforms)."""
    nch = len(CHANS)
    token = f"{method}_D{lag}4"
    basis = lag_basis(made["spk"], nch, NSAMP, lag)
    with open(f"{base}.pca.{token}.{group}", "wb") as fh:
        np.array([PCAE_MAGIC, PCAE_VERSION, nch, NSAMP, 4, 0, 0, 0, nch], np.int32).tofile(fh)
        for _ch in range(nch):
            np.zeros(NSAMP, np.float64).tofile(fh)
        for ch in range(nch):
            basis[ch].reshape(-1).astype(np.float64).tofile(fh)
    fet = np.concatenate([lag_project(made["spk"], basis, nch, NSAMP), made["res"][:, None]], axis=1).astype(np.int64)
    with open(f"{base}.fet.{token}.{group}", "wb") as fh:
        np.array([fet.shape[1]], np.int32).tofile(fh)
        fet.tofile(fh)
    return token, basis


def cut(fil, res, chans, nsamp, peak):
    """Windows [res - (peak - 1), + nsamp) of the group's channels, sample-major."""
    n = len(res)
    out = np.zeros((n, nsamp, len(chans)), np.int16)
    for i, r in enumerate(res):
        s = int(r) - (peak - 1)
        out[i] = fil[s:s + nsamp][:, chans]
    return out.reshape(n, -1)


def make_session(d, name, n_per_unit=300, dur=20.0, seed=7, group=1, method="standard"):
    rng = np.random.default_rng(seed)
    T = int(dur * SR)
    up = 16
    fil = rng.normal(0, 12.0, (T, NTOT))
    # the units, at sub-sample offsets, their .res jittered by whole samples
    times, labels, truth, sub = [], [], [], []
    for kind, cid in ((0, 2), (1, 3)):
        tpl = template(kind, NSAMP + 8, up)              # a little longer than the window
        at = np.sort(rng.choice(np.arange(SR, T - SR, 40), n_per_unit, replace=False))
        for a in at:
            phase = rng.integers(0, up)                  # sub-sample offset: decimate at this phase
            w = tpl[:, phase::up][:, :NSAMP + 4]          # 4 channels x (NSAMP+4) samples
            s = int(a) - (PEAK - 1)                      # the template's peak lands at sample a (minus phase/up)
            fil[s:s + w.shape[1], CHANS] += w.T
            jitter = int(rng.integers(-2, 3))
            times.append(int(a) + jitter)
            labels.append(cid)
            truth.append(int(a))
            sub.append(-phase / up)                      # the peak's true sub-sample offset from `a`
    order = np.argsort(times, kind="stable")
    res = np.asarray(times, np.int64)[order]
    clu = np.asarray(labels, np.int32)[order]
    truth = np.asarray(truth, np.int64)[order]
    sub = np.asarray(sub, np.float64)[order]
    fil = np.clip(np.rint(fil), -32768, 32767).astype(np.int16)

    base = os.path.join(d, name)
    fil.tofile(base + ".fil")
    fil.tofile(base + ".dat")           # the trace view opens the .dat; the same bytes serve
    res.tofile(f"{base}.res.{method}.{group}")
    with open(f"{base}.clu.{method}.{group}", "wb") as fh:
        np.array([int(clu.max()) + 1], np.int32).tofile(fh)
        clu.tofile(fh)
    spk = cut(fil, res, CHANS, NSAMP, PEAK)
    spk.tofile(f"{base}.spk.{method}.{group}")
    means, evecs = write_pca(f"{base}.pca.{method}.{group}", spk, len(CHANS), NSAMP, NCOMP)
    pcs = project(spk, means, evecs, len(CHANS), NSAMP, NCOMP)
    fet = np.concatenate([pcs, res[:, None]], axis=1).astype(np.int64)
    with open(f"{base}.fet.{method}.{group}", "wb") as fh:
        np.array([fet.shape[1]], np.int32).tofile(fh)
        fet.tofile(fh)
    chans = ", ".join(str(c) for c in CHANS)
    with open(base + ".yaml", "w") as fh:
        fh.write(f"acquisitionSystem: {{nBits: 16, nChannels: {NTOT}, samplingRate: {SR}, voltageRange: 20, amplification: 1000, offset: 0}}\n"
                 "fieldPotentials: {lfpSamplingRate: 1250}\n"
                 "spikeDetection:\n  channelGroups:\n"
                 f"    - channels: [{chans}]\n      nSamples: {NSAMP}\n      peakSampleIndex: {PEAK}\n      nFeatures: {NCOMP}\n")
    return base, dict(res=res, clu=clu, truth=truth, sub=sub, spk=spk, fet=fet, fil=fil)


# ── readers for the checks ───────────────────────────────────────────────────

def read_res(path):
    return np.fromfile(path, np.int64)


def read_clu(path):
    return np.fromfile(path, np.int32)[1:]


def read_spk(path, nsamp, nch):
    return np.fromfile(path, np.int16).reshape(-1, nsamp * nch)


def read_fet(path):
    nd = int(np.fromfile(path, np.int32, 1)[0])
    return np.fromfile(path, np.int64, offset=4).reshape(-1, nd)


# ── a stage's rows (formats/addedrows.md) ─────────────────────────────────────
# A stage that adds rows (Add Residual Spikes) keeps only those: an index
# <base>.addrows.<g>.<stage> and, per shared file, <base>.<type>add[.<method>].<g>.<stage>.
# An older stage holds a full copy, <shared>.<stage>.  stage_file gives the stage's rows of a
# shared file either way, as a file (the merge written beside it as <shared>.<stage>.test).

def read_addrows(path):
    """(nShared, positions) of an added-rows index; None when it is not one."""
    with open(path, "rb") as fh:
        head = fh.read(24)
        if len(head) < 24 or head[:4] != b"NSAR":
            return None
        _version, = np.frombuffer(head[4:8], np.uint32)
        n_shared, n_added = np.frombuffer(head[8:24], np.int64)
        pos = np.fromfile(fh, np.int64, int(n_added))
    return int(n_shared), pos


def addrows_path(base, group, stage):
    return f"{base}.addrows.{group}.{stage}"


def keeps_added_rows(base, group, stage):
    return os.path.exists(addrows_path(base, group, stage))


def stage_file(base, type_, method, group, stage):
    """The stage's rows of <base>.<type_>[.<method>].<group>: its full copy when it has one,
    else the shared file with the added rows merged in (written to <shared>.<stage>.test),
    else the shared file itself.  None when the stage names rows it has no file for."""
    shared = f"{base}.{type_}.{method}.{group}" if method else f"{base}.{type_}.{group}"
    own = f"{shared}.{stage}"
    if os.path.exists(own):
        return own
    idx = addrows_path(base, group, stage)
    if not os.path.exists(idx):
        return shared
    n_shared, pos = read_addrows(idx)
    delta = f"{base}.{type_}add.{method}.{group}.{stage}" if method else f"{base}.{type_}add.{group}.{stage}"
    if not os.path.exists(delta) or not os.path.exists(shared):
        return None
    header = 4 if type_ == "fet" else 0
    sh, de = Path(shared).read_bytes(), Path(delta).read_bytes()
    rec = (len(sh) - header) // n_shared
    assert (len(sh) - header) == rec * n_shared and len(de) == header + rec * len(pos), (shared, delta)
    out = bytearray(sh[:header])
    s = k = 0
    for row in range(n_shared + len(pos)):
        if k < len(pos) and pos[k] == row:
            out += de[header + k * rec: header + (k + 1) * rec]
            k += 1
        else:
            out += sh[header + s * rec: header + (s + 1) * rec]
            s += 1
    path = f"{shared}.{stage}.test"
    with open(path, "wb") as fh:
        fh.write(bytes(out))
    return path


def expand_stage(base, group, stage):
    """Make a stage that keeps only its added rows a full copy, as a stage written before
    2026-11-30 is: each delta's merged rows written as <shared>.<stage>, the deltas and the
    index removed.  Returns the full copies written."""
    import glob
    import re
    idx = addrows_path(base, group, stage)
    written = []
    pat = re.compile(re.escape(base) + r"\.(res|spk|fet)add(?:\.(.+))?\." + re.escape(f"{group}.{stage}") + "$")
    for delta in sorted(glob.glob(f"{base}.*add*.{group}.{stage}")):
        m = pat.match(delta)
        if not m:
            continue
        type_, method = m.group(1), m.group(2)
        merged = stage_file(base, type_, method, group, stage)
        shared = f"{base}.{type_}.{method}.{group}" if method else f"{base}.{type_}.{group}"
        os.replace(merged, f"{shared}.{stage}")
        os.remove(delta)
        written.append(f"{shared}.{stage}")
    os.remove(idx)
    return written


# ── the tree of local PCA spaces (formats/pct.md) ─────────────────────────────

def members_hash(rows):
    """pcatree::membersHash: an order-free hash of a cluster's rows (0-based)."""
    M = (1 << 64) - 1
    h = 0
    for r in rows:
        z = (int(r) + 0x9E3779B97F4A7C15) & M
        z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & M
        z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & M
        h = (h + (z ^ (z >> 31))) & M
    return h ^ ((len(rows) * 0xD6E8FEB86659FD93) & M)


def read_pct(path):
    """A .pct as a dict: method, group, nChannels, nSamples, nodes (each a dict; bases as numpy)."""
    import struct
    b = Path(path).read_bytes()
    at = 0

    def take(fmt):
        nonlocal at
        v = struct.unpack_from("<" + fmt, b, at)
        at += struct.calcsize("<" + fmt)
        return v if len(v) > 1 else v[0]

    def text():
        n = take("I")
        nonlocal at
        s = b[at:at + n].decode()
        at += n
        return s

    assert b[:4] == b"PCTR", "not a PCA tree"
    at = 4
    version = take("I")
    assert version == 1, version
    t = {"method": text()}
    t["group"], t["nChannels"], t["nSamples"] = take("iii")
    nodes = []
    for _ in range(take("Q")):
        n = {"id": take("q")}
        n["parents"] = [take("q") for _ in range(take("I"))]
        n["source"], n["session"], n["action"] = text(), text(), text()
        n["step"], n["cluster"], n["layer"], n["status"], _pad = take("qiBBH")
        n["nSpikes"], n["members"], n["nFit"], n["tFirst"], n["tLast"], n["maxShift"], n["meanAbsShift"] = take("qQiqqif")
        if n["nFit"] > 0:
            nch, d, rs, nc, meth, nin = take("iiiiii")
            n.update(nCh=nch, data2use=d, recShift=rs, nComp=nc)
            n["means"], n["evec"], n["evalAligned"], n["evalStored"] = [], [], [], []
            for _ch in range(nch):
                for key, count in (("means", d), ("evec", d * nc), ("evalAligned", d), ("evalStored", d)):
                    n[key].append(np.frombuffer(b, np.float32, count, at).copy())
                    at += 4 * count
        nodes.append(n)
    assert at == len(b), "bytes after the last node"
    t["nodes"] = nodes
    return t
