#!/usr/bin/env python3
"""
ndm_subrecord.py: the record of what a strip subtracted, <base>.sub.<group> (formats/sub.md).

  1. The layout: a record written stretch by stretch is, byte for byte, the header, the channels, the values
     and the index that formats/sub.md gives.  Samples without a difference are left out, and a run that
     goes on into the next stretch is one run.
  2. Read back: the fields; taken out of a recording it gives the stripped one, put back it gives the first
     again, whatever the size of the pieces the recording is handed over in; no other channel changes.
  3. Two records on one channel add up.  NEGATIVE CONTROL: with one of them left out the check fails.
  4. A difference an int16 does not hold: the rest is in further runs over the same samples and the sum is the
     difference, also in an int16 array.  NEGATIVE CONTROL: the difference cut to an int16 is not.
  5. A file that is not a record is refused: another magic or version, a byte short or long, a writer that
     did not close, runs out of order, an empty run, a run beyond the recording, a channel the recording does
     not have or that is listed twice, counts that do not add up.  CONTROL: the file they were made from reads.
  6. The writer refuses stretches out of order, samples that do not ascend, a wrong shape, differences that
     are not integers, a channel listed twice.  abort() leaves no file, close() no .partial.
  7. The name: <the recording's name without .dat / .fil>.sub.<group>, in the directory of the group's .res.
  8. The program: info, and check (0 when BEFORE less the records is AFTER).  NEGATIVE CONTROLS: one value of
     AFTER changed inside a run, one outside every run, a record left out, another channel count -> 1.
"""
import os
import shutil
import struct
import subprocess
import sys
import tempfile

import numpy as np
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.abspath(os.path.join(HERE, "..", "scripts"))
sys.path.insert(0, SCRIPTS)
import ndm_subrecord as S  # noqa: E402

PROGRAM = os.path.join(SCRIPTS, "ndm_subrecord.py")
fails = 0


def check(ok, what, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    if not ok and detail:
        print("        " + str(detail)[-800:])
    fails += not ok


def refused(make, what):
    """True when make() raises SubRecordError / ValueError / TypeError; prints the message it gave."""
    try:
        make()
    except (S.SubRecordError, ValueError, TypeError) as exc:
        print(f"        ({what}: {str(exc)[-150:]})")
        return True
    return False


def patched(src, dst, offset, data):
    shutil.copyfile(src, dst)
    with open(dst, "r+b") as fh:
        fh.seek(offset)
        fh.write(data)
    return dst


def program(*args):
    p = subprocess.run([sys.executable, PROGRAM, *map(str, args)], capture_output=True, text=True)
    return p.returncode, p.stdout + p.stderr


def main():
    d = tempfile.mkdtemp(prefix="subrecord_")
    try:
        # ── 1. the layout ────────────────────────────────────────────────────────────────────────────────
        print("1. the layout")
        REC_CH, REC_N, CH = 8, 1000, [5, 2]
        delta = np.zeros((REC_N, 2), np.int32)
        delta[10] = (7, -3); delta[11] = (0, 4); delta[12] = (-9, 0)          # a run of three; 13 has none
        delta[14] = (1, 1)                                                     # a run of one
        delta[398] = (100, -100); delta[399] = (5, 6)                          # goes on into the next stretch
        delta[400] = (-32768, 32767); delta[401] = (2, 0)
        good = f"{d}/a.sub.3"
        w = S.Writer(good, 3, CH, REC_CH, REC_N)
        for a, b in ((0, 400), (400, 800), (800, 1000)):
            w.add_block(a, delta[a:b])
        st = w.close()
        rows = [10, 11, 12, 14, 398, 399, 400, 401]
        want = (b"SUB\x01" + struct.pack("<IIIII", 64 + 4 * 2, 3, 2, REC_CH, 0) + struct.pack("<qqq", REC_N, 3, 8)
                + bytes(16) + struct.pack("<II", 5, 2) + delta[rows].astype("<i2").tobytes()
                + struct.pack("<qqq", 10, 14, 398) + struct.pack("<qqq", 3, 1, 4))
        got = Path(good).read_bytes()
        check(got == want, f"the file is the header, the channels, the values and the index, byte for byte ({len(got)} bytes)",
              f"{len(got)} bytes, expected {len(want)}")
        check(st["runs"] == 3 and st["samples"] == 8 and st["extra_runs"] == 0 and st["max_abs"] == 32768,
              f"3 runs of 3, 1 and 4 samples: the sample without a difference is left out, the run across two stretches is one ({st})")

        # ── 2. read back ─────────────────────────────────────────────────────────────────────────────────
        print("2. read back")
        r = S.SubRecord(good)
        check((r.group, r.rec_channels, r.rec_samples, r.n_runs, r.n_samples) == (3, REC_CH, REC_N, 3, 8)
              and r.channels.tolist() == CH and r.starts.tolist() == [10, 14, 398] and r.counts.tolist() == [3, 1, 4],
              "the group, the recording's shape, the channels and the runs are the ones written")
        check(np.array_equal(r.dense(0, REC_N), delta) and np.array_equal(r.dense(399, 401), delta[399:401])
              and not r.dense(500, 600).any(), "dense() gives the differences back, zero where no run is")
        rng = np.random.default_rng(5)
        before = rng.integers(-2000, 2000, (REC_N, REC_CH)).astype(np.int32)
        before[400, CH] = (-1, 1000)                                          # so that sample 400 stays an int16
        after = before.copy()
        after[:, CH] -= delta
        ok_sub = ok_add = True
        for piece in (1, 3, 64, 397, 1000):
            y = before.copy()
            for a in range(0, REC_N, piece):
                r.subtract_from(y[a:a + piece], a)
            ok_sub &= np.array_equal(y, after)
            for a in range(0, REC_N, piece):
                r.add_to(y[a:a + piece], a)
            ok_add &= np.array_equal(y, before)
        check(ok_sub, "taken out of the recording it gives the stripped one, in pieces of 1, 3, 64, 397 and 1,000 samples")
        check(ok_add, "put back it gives the first recording again")
        other = [c for c in range(REC_CH) if c not in CH]
        check(np.array_equal(after[:, other], before[:, other]) and (after[:, CH] != before[:, CH]).any(),
              "only the record's channels change")
        check(refused(lambda: r.subtract_from(np.zeros((10, REC_CH - 1), np.int32), 0), "seven channels"),
              "an array of another channel count is refused")

        # ── 3. two records on one channel add up ─────────────────────────────────────────────────────────
        print("3. two records on one channel")
        delta2 = np.zeros((REC_N, 2), np.int32)
        delta2[395:405] = rng.integers(-50, 50, (10, 2))
        delta2[395:405, 0] |= 1                                               # no row of zeros
        w = S.Writer(f"{d}/a.sub.4", 4, [2, 7], REC_CH, REC_N)
        w.add_block(0, delta2)
        w.close()
        r2 = S.SubRecord(f"{d}/a.sub.4")
        both = after.copy()
        both[:, [2, 7]] -= delta2
        before.astype("<i2").tofile(f"{d}/before.dat")
        both.astype("<i2").tofile(f"{d}/both.dat")
        check(S.check_files(f"{d}/before.dat", f"{d}/both.dat", [r, r2], REC_CH)[0] == 0,
              "a recording less two records that share channel 2 is checked as such")
        wrong, first = S.check_files(f"{d}/before.dat", f"{d}/both.dat", [r], REC_CH)
        check(wrong == int((delta2 != 0).sum()) and first[0] == 395,
              f"NEGATIVE CONTROL: with the second record left out {wrong} values are wrong, the first at sample {first[0]}")

        # ── 4. a difference an int16 does not hold ───────────────────────────────────────────────────────
        print("4. a difference an int16 does not hold")
        big = np.zeros((REC_N, 2), np.int64)
        big[100] = (65535, -65535)
        big[101] = (40000, 12)
        big[102] = (32767, -32768)                                            # these two fit
        big[103] = (-40000, 0)
        big[300] = (5, 5)
        w = S.Writer(f"{d}/big.sub.1", 1, [0, 1], 2, REC_N)
        w.add_block(0, big[:200])
        w.add_block(200, big[200:])
        st = w.close()
        rb = S.SubRecord(f"{d}/big.sub.1")
        check(st["extra_runs"] >= 1 and st["max_abs"] == 65535 and (np.diff(rb.starts) >= 0).all(),
              f"the rest is in {st['extra_runs']} further run(s), in order of start (starts {rb.starts.tolist()}, counts {rb.counts.tolist()})")
        check(np.array_equal(rb.dense(0, REC_N), big), "the runs add up to the difference")
        hi = np.zeros((REC_N, 2), np.int16)
        hi[100] = (32767, -32768)
        lo = (hi.astype(np.int64) - big)
        lo16 = hi.copy()
        ok16 = True
        for piece in (1, 50, 1000):
            lo16 = hi.copy()
            for a in range(0, REC_N, piece):
                rb.subtract_from(lo16[a:a + piece], a)
            ok16 &= np.array_equal(lo16[[100, 300]], lo[[100, 300]]) and lo16.dtype == np.int16
        check(ok16, "in an int16 array too: 32767 less 65535 is -32768")
        w = S.Writer(f"{d}/cut.sub.1", 1, [0, 1], 2, REC_N)
        w.add_block(0, np.clip(big, -32768, 32767))
        w.close()
        check(not np.array_equal(S.SubRecord(f"{d}/cut.sub.1").dense(0, REC_N), big),
              "NEGATIVE CONTROL: the difference cut to an int16, without the further runs, is not the difference")

        # ── 5. files that are not a record ───────────────────────────────────────────────────────────────
        print("5. files that are not a record")
        check(not refused(lambda: S.SubRecord(good), "the good file"), "CONTROL: the file the next ones are made from reads")
        INDEX = 72 + 32                                                       # after the header, the channels and 8 x 2 values
        cases = [
            ("another magic", patched(good, f"{d}/x1", 0, b"SUX")),
            ("version 2", patched(good, f"{d}/x2", 3, b"\x02")),
            ("a body offset that is not the header's and the channels'", patched(good, f"{d}/x3", 4, struct.pack("<I", 64))),
            ("runs out of order", patched(good, f"{d}/x4", INDEX, struct.pack("<qq", 14, 10))),
            ("an empty run", patched(good, f"{d}/x5", INDEX + 24, struct.pack("<qqq", 4, 0, 4))),
            ("a run beyond the recording's end", patched(good, f"{d}/x6", 24, struct.pack("<q", 400))),
            ("a channel the recording does not have", patched(good, f"{d}/x7", 64, struct.pack("<I", 8))),
            ("a channel listed twice", patched(good, f"{d}/x8", 64, struct.pack("<II", 5, 5))),
            ("counts that do not add up to the header's", patched(good, f"{d}/x9", INDEX + 24 + 8, struct.pack("<q", 2))),
            ("no runs said, runs there", patched(good, f"{d}/x10", 32, struct.pack("<q", 0))),
        ]
        with open(f"{d}/x11", "wb") as fh:
            fh.write(got[:-1])
        cases.append(("a byte short", f"{d}/x11"))
        with open(f"{d}/x12", "wb") as fh:
            fh.write(got + b"\0")
        cases.append(("a byte long", f"{d}/x12"))
        with open(f"{d}/x13", "wb") as fh:
            fh.write(got[:40])
        cases.append(("shorter than the header", f"{d}/x13"))
        open_w = S.Writer(f"{d}/open.sub.1", 1, [0], 1, 100)
        open_w.add_block(0, np.ones((5, 1), np.int32))
        cases.append(("a writer that did not close", open_w.partial))
        for what, path in cases:
            check(refused(lambda p=path: S.SubRecord(p), what), f"refused: {what}")
        check(not os.path.exists(open_w.path), "an unfinished record is not under the record's name")

        # ── 6. the writer ────────────────────────────────────────────────────────────────────────────────
        print("6. the writer")
        open_w.abort()
        check(not os.path.exists(open_w.partial) and not os.path.exists(open_w.path), "abort() leaves no file")
        check(os.path.exists(good) and not os.path.exists(good + ".partial"), "close() leaves the record and no .partial")
        one = np.ones((3, 2), np.int32)

        def writer(channels=(0, 1), rec_channels=4):
            return S.Writer(f"{d}/w.sub.1", 1, list(channels), rec_channels, 100)

        w = writer()
        w.add_block(50, one)
        check(refused(lambda: w.add_block(40, one), "a stretch before the newest run"), "refused: a stretch before the newest run")
        check(refused(lambda: w.add_sparse([60, 62, 61], one), "samples that do not ascend"), "refused: samples that do not ascend")
        check(refused(lambda: w.add_block(60, np.ones((3, 3), np.int32)), "three columns for two channels"),
              "refused: differences of another channel count")
        check(refused(lambda: w.add_block(60, one * 0.5), "floats"), "refused: differences that are not integers")
        check(refused(lambda: w.add_block(98, one), "samples 98 to 100 of 100"), "refused: a sample beyond the recording")
        w.add_block(53, one)                                                  # still usable: goes on from 50..52
        st = w.close()
        check(st["runs"] == 1 and st["samples"] == 6, "after the refusals the writer goes on, and the stretch that follows joins the run")
        check(refused(lambda: writer(channels=(1, 1)), "channel 1 twice"), "refused: a channel listed twice")
        check(refused(lambda: writer(channels=(0, 4)), "channel 4 of 4"), "refused: a channel the recording does not have")
        for stale in (f"{d}/w.sub.1.partial",):
            if os.path.exists(stale):
                os.remove(stale)

        # ── 7. the name ──────────────────────────────────────────────────────────────────────────────────
        print("7. the name")
        group_dir = os.path.join("s", "units", "probe_0001", "spk_group_0006")
        names = [
            (("s/rat01-es1.dat", os.path.join(group_dir, "rat01-e.res.cmstd.6"), 6), os.path.join(group_dir, "rat01-es1.sub.6")),
            (("s/rat01-es1.fil", "s/rat01-e.res.cmstd.6", 6), os.path.join("s", "rat01-es1.sub.6")),
            (("jg.05-es1.dat", "jg.05-e.res.1", 1), "jg.05-es1.sub.1"),
            (("jg.05-es1", "jg.05-e.res.1", 2), "jg.05-es1.sub.2"),
        ]
        check(all(S.record_path(*a) == b for a, b in names),
              "the recording's name without .dat / .fil, then .sub.<group>, beside the group's .res",
              [(S.record_path(*a), b) for a, b in names])

        # ── 8. the program ───────────────────────────────────────────────────────────────────────────────
        print("8. the program")
        rc, out = program("info", good, f"{d}/a.sub.4")
        check(rc == 0 and "group 3, channels 5,2, 3 runs, 8 samples" in out and "group 4, channels 2,7" in out,
              "info names each record's group, channels, runs and samples", out)
        rc, out = program("check", "-n", REC_CH, f"{d}/before.dat", f"{d}/both.dat", good, f"{d}/a.sub.4")
        check(rc == 0 and "in every value" in out, "check: 0 when BEFORE less the records is AFTER", out)
        x = both.astype("<i2").copy()
        x[399, 5] += 1
        x.tofile(f"{d}/in_run.dat")
        rc, out = program("check", "-n", REC_CH, f"{d}/before.dat", f"{d}/in_run.dat", good, f"{d}/a.sub.4")
        check(rc == 1 and "1 value(s)" in out and "sample 399, channel 5" in out,
              "NEGATIVE CONTROL: one value of AFTER changed inside a run -> 1, and it is named", out)
        x = both.astype("<i2").copy()
        x[700, 0] -= 1
        x.tofile(f"{d}/outside.dat")
        rc, out = program("check", "-n", REC_CH, f"{d}/before.dat", f"{d}/outside.dat", good, f"{d}/a.sub.4")
        check(rc == 1 and "sample 700, channel 0" in out, "NEGATIVE CONTROL: one value changed outside every run -> 1", out)
        rc, out = program("check", "-n", REC_CH, f"{d}/before.dat", f"{d}/both.dat", good)
        check(rc == 1 and "sample 395" in out, "NEGATIVE CONTROL: a record left out -> 1", out)
        rc, out = program("check", "-n", REC_CH // 2, f"{d}/before.dat", f"{d}/both.dat", good, f"{d}/a.sub.4")
        check(rc == 1 and "made for a recording of 8 channels" in out, "NEGATIVE CONTROL: another channel count -> 1", out)
        rc, out = program("info", f"{d}/x11")
        check(rc == 1 and "x11" in out, "info on a file that is not a record -> 1, and the file is named", out)
    finally:
        shutil.rmtree(d, ignore_errors=True)
    print("FAILED" if fails else "PASSED")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
