#!/usr/bin/env python3
"""
process_subtractspikes --sub-record: the record of what was subtracted (formats/sub.md).

Synthetic recordings (test_subtractspikes_pairfit's: 4 channels, three units, 1,800 spikes; every ninth spike
is relabelled cluster 1, which is not stripped by default).  For each run the test asks ndm_subrecord whether
the input less the records is the output, in every value of the recording.

  1. One group, in model mode, raw mode, botm mode, and model mode with --pair-fit and --strip-rest windows:
     the input less the record is the output; the record's samples are the samples that changed, no more and
     no fewer; the output is, byte for byte, the output of the same run without the option.
     NEGATIVE CONTROL: raw mode's record does not account for model mode's output.
  2. Two groups: one record each, named for the output (also for an output called .fil) and beside the
     group's own .res; each holds its group's channels only.  NEGATIVE CONTROL: one record left out.
  3. Two groups that share a channel: the two records add up to the input less the output, and both hold
     that channel.  NEGATIVE CONTROL: neither record alone accounts for it.
  4. The chunk length does not show in the record: with --chunk-frames 777 it is the same file.
  5. --in-place: the record has its name, the recording too, and nothing is left called .partial.
  6. A difference an int16 does not hold (a flat-topped artifact near the rail, sorted into a unit: the fit
     subtracts more than the rail): the record takes further runs and still accounts for the output.
     NEGATIVE CONTROL: the same record with its values cut to an int16 does not.
  7. Refused before anything is written: -b 32, a group that lists a channel twice, two specs that would
     write one record, a record that cannot be opened (--in-place: the input is still there).  A record that
     cannot get its name ends the run with no output and no record, finished or not, of any group.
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
ENGINE = os.path.join(SCRIPTS, "process_subtractspikes")
sys.path.insert(0, HERE)
sys.path.insert(0, SCRIPTS)
import ndm_subrecord as R  # noqa: E402
import test_subtractspikes_pairfit as PF  # noqa: E402

NS, PEAK = PF.NS, PF.PEAK
fails = 0


def check(ok, what, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    if not ok and detail:
        print("        " + str(detail).replace("\n", "\n        ")[-1500:])
    fails += not ok


def group_files(d, name, g, x, times, lab, channels):
    """The .res, .spk and .clu of group g in directory d, cut from recording x; returns the engine's spec."""
    os.makedirs(d, exist_ok=True)
    res, spk, clu = (f"{d}/{name}.{t}.{g}" for t in ("res", "spk", "clu"))
    times.astype(np.int64).tofile(res)
    np.stack([x[r - PEAK:r - PEAK + NS][:, channels] for r in times]).tofile(spk)
    np.concatenate([[lab.max() + 1], lab]).astype(np.int32).tofile(clu)
    return f"{res}:{spk}:{clu}:{','.join(map(str, channels))}:{NS}:{PEAK + 1}"


def engine(nch, inp, out, specs, *flags):
    p = subprocess.run([sys.executable, ENGINE, "-n", str(nch), "-s", str(PF.SR), *flags, inp, out, *specs],
                       capture_output=True, text=True)
    return p.returncode, p.stderr


def load(path, nch):
    return np.fromfile(path, np.int16).reshape(-1, nch)


def held(rec, n):
    """(n,) bool: the samples the record's runs hold."""
    m = np.zeros(n, bool)
    for s, c in zip(rec.starts.tolist(), rec.counts.tolist()):
        m[s:s + c] = True
    return m


def partials(d):
    return sorted(os.path.join(r, f) for r, _, fs in os.walk(d) for f in fs if f.endswith(".partial"))


def main():
    d = tempfile.mkdtemp(prefix="subtract_record_")
    try:
        xa, ta, la = PF.recording(3)[:3]
        la = la.copy()
        la[::9] = 1                                    # not a unit: stays in the recording by default
        n = xa.shape[0]
        xa.tofile(f"{d}/s.dat")
        spec = group_files(d, "s", 1, xa, ta, la, [0, 1, 2, 3])

        # ── 1. one group, four ways of subtracting ───────────────────────────────────────────────────────
        print("1. one group")
        runs = {"model": ["--subtraction-mode", "model"], "raw": ["--subtraction-mode", "raw"],
                "botm": ["--subtraction-mode", "botm"],
                "pairs+rest": ["--subtraction-mode", "model", "--pair-fit", "--strip-rest", "windows"]}
        recs = {}
        for tag, flags in runs.items():
            out, plain = f"{d}/o-{tag}.dat", f"{d}/p-{tag}.dat"
            rc, err = engine(4, f"{d}/s.dat", out, [spec], *flags, "--sub-record")
            rc0, err0 = engine(4, f"{d}/s.dat", plain, [spec], *flags)
            path = f"{d}/o-{tag}.sub.1"
            ok = rc == 0 and rc0 == 0 and os.path.exists(path)
            check(ok and "record of group 1" in err, f"{tag}: runs, writes o-{tag}.sub.1 and says what it holds", err + err0)
            if not ok:
                continue
            rec = recs[tag] = R.SubRecord(path)
            wrong, first = R.check_files(f"{d}/s.dat", out, [rec], 4)
            y = load(out, 4)
            changed = (xa != y).any(axis=1)
            check(wrong == 0, f"{tag}: the input less the record is the output, in all {xa.size:,} values", first)
            check(np.array_equal(held(rec, n), changed) and changed.any(),
                  f"{tag}: the record holds the {int(changed.sum()):,} samples that changed, no more and no fewer "
                  f"({rec.n_runs:,} runs)", (int(held(rec, n).sum()), int(changed.sum())))
            check(np.array_equal(y, load(plain, 4)), f"{tag}: the output is the output of the run without the option")
        if "raw" in recs and "model" in recs:
            wrong = R.check_files(f"{d}/s.dat", f"{d}/o-model.dat", [recs["raw"]], 4)[0]
            check(wrong > 0, f"NEGATIVE CONTROL: raw mode's record does not account for model mode's output ({wrong:,} values off)")

        # ── 2. two groups ────────────────────────────────────────────────────────────────────────────────
        print("2. two groups")
        xb, tb, lb = PF.recording(4)[:3]
        x8 = np.hstack([xa, xb])
        x8.tofile(f"{d}/t.dat")
        s1 = group_files(d, "t", 1, x8, ta, la, [0, 1, 2, 3])
        s2 = group_files(f"{d}/units/g2", "t", 2, x8, tb, lb, [4, 5, 6, 7])
        rc, err = engine(8, f"{d}/t.dat", f"{d}/t-es1.fil", [s1, s2], "--sub-record")
        p1, p2 = f"{d}/t-es1.sub.1", f"{d}/units/g2/t-es1.sub.2"
        ok = rc == 0 and os.path.exists(p1) and os.path.exists(p2)
        check(ok, "one record per group: t-es1.sub.1 beside group 1's .res, t-es1.sub.2 beside group 2's "
                  "(the output is called t-es1.fil)", err)
        if ok:
            r1, r2 = R.SubRecord(p1), R.SubRecord(p2)
            check(r1.channels.tolist() == [0, 1, 2, 3] and r2.channels.tolist() == [4, 5, 6, 7]
                  and (r1.group, r2.group) == (1, 2) and r1.rec_channels == 8 and r1.rec_samples == n,
                  "each names its group, its channels and the recording's shape")
            check(R.check_files(f"{d}/t.dat", f"{d}/t-es1.fil", [r1, r2], 8)[0] == 0,
                  "the input less the two records is the output")
            wrong = R.check_files(f"{d}/t.dat", f"{d}/t-es1.fil", [r1], 8)[0]
            check(wrong > 0, f"NEGATIVE CONTROL: with group 2's record left out {wrong:,} values are off")

        # ── 3. two groups that share a channel ───────────────────────────────────────────────────────────
        print("3. two groups that share channel 3")
        s2 = group_files(f"{d}/shared", "t", 2, x8, tb, lb, [3, 4, 5, 6])
        rc, err = engine(8, f"{d}/t.dat", f"{d}/sh.dat", [s1, s2], "--sub-record")
        rc0, err0 = engine(8, f"{d}/t.dat", f"{d}/sh-plain.dat", [s1, s2])
        p1, p2 = f"{d}/sh.sub.1", f"{d}/shared/sh.sub.2"
        ok = rc == 0 and rc0 == 0 and os.path.exists(p1) and os.path.exists(p2)
        check(ok, "runs and writes both records", err + err0)
        if ok:
            r1, r2 = R.SubRecord(p1), R.SubRecord(p2)
            y = load(f"{d}/sh.dat", 8)
            check(R.check_files(f"{d}/t.dat", f"{d}/sh.dat", [r1, r2], 8)[0] == 0,
                  "the input less the two records is the output, also on the channel both groups subtract from")
            d1, d2 = r1.dense(0, n)[:, 3], r2.dense(0, n)[:, 0]
            both = int(((d1 != 0) & (d2 != 0)).sum())
            check(both > 0 and np.array_equal(x8[:, 3].astype(np.int32) - d1 - d2, y[:, 3]),
                  f"both records hold channel 3 ({both:,} samples in both) and add up to what left it")
            w1 = int((x8[:, 3].astype(np.int32) - d1 != y[:, 3]).sum())
            w2 = int((x8[:, 3].astype(np.int32) - d2 != y[:, 3]).sum())
            check(w1 > 0 and w2 > 0, f"NEGATIVE CONTROL: neither record alone accounts for channel 3 ({w1:,} and {w2:,} values off)")
            check(np.array_equal(y, load(f"{d}/sh-plain.dat", 8)), "the output is the output of the run without the option")

        # ── 4. the chunk length does not show ────────────────────────────────────────────────────────────
        print("4. the chunk length")
        rc, err = engine(4, f"{d}/s.dat", f"{d}/c.dat", [spec], "--subtraction-mode", "model", "--sub-record",
                         "--chunk-frames", "777")
        same = rc == 0 and os.path.exists(f"{d}/c.sub.1") and "model" in recs \
            and Path(f"{d}/c.sub.1").read_bytes() == Path(f"{d}/o-model.sub.1").read_bytes()
        check(same, f"with chunks of 777 samples ({-(-n // 777):,} chunks) the record is the same file", err)

        # ── 5. in place ──────────────────────────────────────────────────────────────────────────────────
        print("5. --in-place")
        shutil.copyfile(f"{d}/s.dat", f"{d}/ip.dat")
        rc, err = engine(4, f"{d}/ip.dat", f"{d}/ip-es1.dat", [spec], "--in-place", "--sub-record")
        ok = rc == 0 and not os.path.exists(f"{d}/ip.dat") and os.path.exists(f"{d}/ip-es1.dat") \
            and os.path.exists(f"{d}/ip-es1.sub.1")
        check(ok and not partials(d), "the input becomes the output, the record has its name, nothing is called .partial",
              err + str(partials(d)))
        if ok:
            check(R.check_files(f"{d}/s.dat", f"{d}/ip-es1.dat", [R.SubRecord(f"{d}/ip-es1.sub.1")], 4)[0] == 0,
                  "a copy of the input less the record is the output")

        # ── 6. a difference an int16 does not hold ───────────────────────────────────────────────────────
        print("6. a difference an int16 does not hold")
        rng = np.random.default_rng(11)
        m = PF.SR * 6
        x = rng.normal(0, 12, (m, 4))
        tu = np.arange(2000, m - 2000, 1500)
        for t0 in tu:
            idx = np.arange(t0 - 40, t0 + 50)
            x[idx] += PF.wave(idx - t0, np.array([20000, 9000, 3000, 800.])) * rng.uniform(0.97, 1.03)
        t0 = int(tu[tu.size // 2])                     # this row of the unit is a flat-topped artifact
        x[t0 - 60:t0 + 60] = rng.normal(0, 12, (120, 4))
        x[t0 - 15:t0 + 15, 0] = -30000
        x[t0 - 15:t0 + 15, 1] = -13000
        xu = np.clip(np.round(x), -32768, 32767).astype(np.int16)
        xu.tofile(f"{d}/u.dat")
        su = group_files(d, "u", 1, xu, tu, np.full(tu.size, 2, np.int32), [0, 1, 2, 3])
        rc, err = engine(4, f"{d}/u.dat", f"{d}/u-out.dat", [su], "--sub-record")
        ok = rc == 0 and os.path.exists(f"{d}/u-out.sub.1")
        check(ok, "runs", err)
        if ok:
            ru = R.SubRecord(f"{d}/u-out.sub.1")
            big = int(np.abs(xu.astype(np.int32) - load(f"{d}/u-out.dat", 4)).max())
            check(big > 32767 and "more for differences an int16 does not hold" in err,
                  f"the fit takes {big:,} off a sample, and the run says that the record took further runs", err)
            check(R.check_files(f"{d}/u.dat", f"{d}/u-out.dat", [ru], 4)[0] == 0,
                  "the input less the record is the output")
            w = R.Writer(f"{d}/u-cut.sub.1", 1, [0, 1, 2, 3], 4, m)
            w.add_block(0, np.clip(ru.dense(0, m), -32768, 32767))
            w.close()
            wrong = R.check_files(f"{d}/u.dat", f"{d}/u-out.dat", [R.SubRecord(f"{d}/u-cut.sub.1")], 4)[0]
            check(wrong > 0, f"NEGATIVE CONTROL: the record with its values cut to an int16 leaves {wrong} value(s) off")

        # ── 7. refusals ──────────────────────────────────────────────────────────────────────────────────
        print("7. refused before anything is written")
        before = sorted(os.listdir(d))

        def nothing_new(what, rc, err, word):
            new = [f for f in sorted(os.listdir(d)) if f not in before]
            check(rc == 1 and word in err and not new and np.array_equal(load(f"{d}/s.dat", 4), xa),
                  f"{what}: exit 1, no file made, the input as it was", f"rc {rc}, new files {new}\n{err}")

        rc, err = engine(4, f"{d}/s.dat", f"{d}/r1.dat", [spec], "--sub-record", "-b", "32")
        nothing_new("-b 32", rc, err, "16-bit")
        twice = spec.replace(":0,1,2,3:", ":0,1,1,3:")
        rc, err = engine(4, f"{d}/s.dat", f"{d}/r2.dat", [twice], "--sub-record")
        nothing_new("a group that lists a channel twice", rc, err, "channel 1 twice")
        rc, err = engine(4, f"{d}/s.dat", f"{d}/r3.dat", [spec, spec], "--sub-record")
        nothing_new("two specs that would write one record", rc, err, "would both write")
        shutil.copyfile(f"{d}/s.dat", f"{d}/r4.dat")
        os.mkdir(f"{d}/r4-es1.sub.1.partial")           # the record cannot be opened
        before = sorted(os.listdir(d))
        rc, err = engine(4, f"{d}/r4.dat", f"{d}/r4-es1.dat", [spec], "--in-place", "--sub-record")
        nothing_new("--in-place, a record that cannot be opened", rc, err, "--sub-record")
        check(np.array_equal(load(f"{d}/r4.dat", 4), xa), "... and the recording that was to be changed in place is still there, as it was")
        os.mkdir(f"{d}/r5.sub.1")                       # the record cannot get its name
        before = sorted(os.listdir(d))
        rc, err = engine(4, f"{d}/s.dat", f"{d}/r5.dat", [spec], "--sub-record")
        nothing_new("a record that cannot get its name", rc, err, "--sub-record")
        os.mkdir(f"{d}/units/g2/r6.sub.2")              # of two groups, the second record cannot get its name
        before = sorted(os.listdir(d))
        s2 = group_files(f"{d}/units/g2", "t", 2, x8, tb, lb, [4, 5, 6, 7])
        rc, err = engine(8, f"{d}/t.dat", f"{d}/r6.dat", [s1, s2], "--sub-record")
        new = [f for f in sorted(os.listdir(d)) if f not in before]
        check(rc == 1 and "record of group 1" in err and not new and not partials(d),
              "of two groups, the second record cannot get its name: exit 1, and the first group's record, which "
              "had its name, is not left either", f"rc {rc}, new files {new}, {partials(d)}\n{err}")
    finally:
        shutil.rmtree(d, ignore_errors=True)
    print("FAILED" if fails else "PASSED")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
