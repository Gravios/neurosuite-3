#!/usr/bin/env python3
"""process_subtractspikes: the collided spikes are held out of every template in knn mode.

Two units of 400 spikes; some of the first one's spikes hold a second spike, of the other unit, that
the detector gave no row (1.-3.: 120 in a row, 4.: every sixth).

  1. KnnTemplates: the neighbors are the k clean spikes nearest in time, in each direction; a collided
     one is never among them, also where the k nearest in time are all collided; an atom without
     enough clean spikes takes its cluster's; a cluster without gives none.
  2. The stage's .eap: a row with two classes is held out, the group's own table serves a stage
     without one, and a table of another number of rows is not used, and said.
  3. The template where the collisions are is the unit's own shape with the .eap; NEGATIVE CONTROL:
     without the record it holds the partner.
  4. --pair-fit: second spikes within 4 samples are found, listed in the .pairs and held out of the
     local templates without any record.
"""
import importlib.machinery
import importlib.util
import os
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPT = os.path.join(HERE, "..", "scripts", "process_subtractspikes")
SR, NCH, NS, PEAK = 32552, 4, 42, 20
fails = 0


def check(ok, what, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what + ("" if ok else f"\n        {str(detail)[-900:]}"))
    fails += not ok


def module():
    loader = importlib.machinery.SourceFileLoader("pss", SCRIPT)
    m = importlib.util.module_from_spec(importlib.util.spec_from_loader("pss", loader))
    sys.modules["pss"] = m
    loader.exec_module(m)
    return m


def wave(t, gains):
    return np.outer(-np.exp(-(t / 1.8) ** 2) + 0.3 * np.exp(-((t - 6.0) / 3.0) ** 2), gains)


OWN, OTHER = np.array([700, 420, 150, 60.0]), np.array([60, 200, 520, 640.0])


def make(d, lags, hidden):
    """400 spikes of cluster 2 and 400 of cluster 3; the rows `hidden` hold a second one of cluster 3."""
    rng = np.random.default_rng(2)
    n = 6 * SR
    x = rng.normal(0, 10, (n, NCH))
    t2 = 800 + 450 * np.arange(400)
    t3 = t2 + 225
    k = np.arange(-30, 40)
    for t in t2:
        x[t - 30:t + 40] += rng.normal(1, 0.04) * wave(k, OWN)
    for t in t3:
        x[t - 30:t + 40] += rng.normal(1, 0.04) * wave(k, OTHER)
    lag = rng.choice(lags, hidden.size)
    for i, dt in zip(hidden, lag, strict=True):
        x[t2[i] - 30:t2[i] + 40] += wave(k - dt, OTHER)
    x = np.round(x).astype("<i2")
    times = np.concatenate([t2, t3])
    clu = np.repeat([2, 3], 400)
    x.tofile(f"{d}/s.dat")
    times.astype("<i8").tofile(f"{d}/s.res.stderiv.1")
    np.stack([x[t - PEAK:t - PEAK + NS] for t in times]).tofile(f"{d}/s.spk.1")
    np.concatenate([[2], clu]).astype("<i4").tofile(f"{d}/s.clu.stderiv.1.fin")
    return times


def eap(path, rows, two):
    cell = np.full((rows, 6), -128, np.int8)
    cell[:, 1] = 0
    cell[two, 4] = 3
    with open(path, "wb") as fh:
        fh.write(b"EAP\x01" + np.array([rows, 6, 1, 0, 0, 0, 0], "<u4").tobytes() + cell.tobytes())


def run(d, *flags):
    r = subprocess.run([sys.executable, SCRIPT, "-n", str(NCH), "-s", str(SR), "--subtraction-mode", "knn", *flags,
                        f"{d}/s.dat", f"{d}/o.dat", f"{d}/s.res.stderiv.1:{d}/s.spk.1:{d}/s.clu.stderiv.1.fin:0,1,2,3:{NS}:{PEAK + 1}"],
                       capture_output=True, text=True)
    return r, np.fromfile(f"{d}/o.dat", "<i2").reshape(-1, NCH).astype(float) if r.returncode == 0 else None


def main():
    m = module()
    print("1. the neighbors")
    times = np.arange(300) * 100
    clean = np.ones(300, bool)
    clean[100:200] = False
    spk = np.zeros((300, 2, 1), np.int16)
    unit = np.zeros(300, int)
    unit[290:] = 1                                         # an atom of 10: too few others
    k = m.KnnTemplates(spk, times, unit, np.zeros(300, int), clean, 20)
    check(set(k.neighbours(50)) == set(range(40, 61)) - {50}, "20 nearest in time, the spike itself left out", k.neighbours(50))
    nb = k.neighbours(150)
    check(nb.size == 20 and clean[nb].all() and set(nb) == set(range(90, 100)) | set(range(200, 210)),
          "amid 100 collided spikes: the nearest clean ones on both sides", sorted(nb))
    check(set(k.neighbours(295)) >= set(range(285, 295)), "an atom with too few takes its cluster's", k.neighbours(295))
    only = np.zeros(300, bool)
    only[:8] = True
    k.set_clean(only)
    check(k.neighbours(4) is None and k.neighbours(200) is None, "a cluster with too few clean spikes has none")

    with tempfile.TemporaryDirectory() as d:
        print("2. and 3. the sort's collision record")
        hidden = np.arange(140, 260)
        times = make(d, [9, 10, 11], hidden)
        at = times[hidden[30:90]]                          # their 100 nearest in time hold many collided ones

        rows = times.size
        r0, y0 = run(d)
        check(r0.returncode == 0 and "0 collided spikes held out" in r0.stderr, "(no record: nothing held out)", r0.stderr)
        eap(f"{d}/s.eap.1.fin", rows, hidden)
        r1, y1 = run(d)
        check(r1.returncode == 0 and "120 recorded as collisions in s.eap.1.fin" in r1.stderr
              and "120 collided spikes held out" in r1.stderr, "the 120 rows with two classes are held out", r1.stderr)
        os.replace(f"{d}/s.eap.1.fin", f"{d}/s.eap.1")
        r, y = run(d)
        check(r.returncode == 0 and "in s.eap.1" in r.stderr and np.array_equal(y, y1), "a stage without its own takes the group's", r.stderr)
        os.remove(f"{d}/s.eap.1")
        eap(f"{d}/s.eap.1.fin", rows - 1, hidden)
        r, y = run(d)
        check(r.returncode == 0 and f"{rows - 1} rows for {rows} spikes: not used" in r.stderr and np.array_equal(y, y0),
              "a record of another number of rows is not used, and said", r.stderr)
        os.replace(f"{d}/s.eap.1.fin", f"{d}/bad")
        eap(f"{d}/s.eap.1.other", rows, hidden)
        r, y = run(d)
        check(r.returncode == 0 and "in s.eap.1.other" in r.stderr and np.array_equal(y, y1),
              "with neither, another stage's of the same rows", r.stderr)
        os.remove(f"{d}/s.eap.1.other")
        # what the recording should hold there afterwards: the hidden partner
        partner = lambda y: np.median(np.stack([y[t + np.arange(4, 17), 3].min() for t in at])) / -OTHER[3]  # noqa: E731
        p0, p1 = partner(y0), partner(y1)
        check(p1 > 0.75, "the second spike stays in the recording for the next round", f"{p1:.2f} of its peak")
        check(p0 < p1 - 0.1, "CONTROL: without the record the templates take part of it out", f"{p0:.2f} against {p1:.2f}")

        print("4. second spikes within 4 samples")
        hidden = np.arange(5, 400, 6)
        make(d, [-3, 2, 4], hidden)
        r, y = run(d, "--pair-fit", "--pair-max-lag", "4")
        got = [ln.split("\t") for ln in Path(f"{d}/o.dat.pairs").read_text(encoding="utf-8").splitlines() if ln[:1].isdigit()] if y is not None else []
        rows_ = {int(g[1]) for g in got}
        check(len(rows_ & set(hidden.tolist())) == hidden.size and len(rows_ - set(hidden.tolist())) <= 1,
              "found and listed", (len(rows_ & set(hidden.tolist())), len(rows_ - set(hidden.tolist())), r.stderr[-500:]))
        check(f"{len(rows_)} held out of the local templates" in r.stderr, "and held out of the templates", r.stderr[-600:])
    print("FAILED" if fails else "all passed")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
