"""process_extractspikes_stderiv -k N: re-centre on the N strongest channels.

A synthetic 4-channel group (spatial derivative off, -d 0, so the detection
signal is each channel's temporal difference).  Every spike has one large
deflection on channel 0 at its time T and smaller ones on channels 1-3 five
samples later.  Summed over all four channels, the later one wins (in |stderiv|
for -C stderiv; in the group-referenced raw deflection for -C raw, which gets
its own amplitudes); channel 0 alone is the strongest channel.

  -k 0 (historical, all channels): the re-centred time lands on the three
       weaker channels' deflection, T + 5;
  -k 1: on channel 0's, T;
  -k 4 and -k 9 (>= the group's size) give exactly the -k 0 .res, and so does
       leaving -k out (the historical default) -- NEGATIVE CONTROLS;
  -C raw: the same, -k 0 = -k 4 on T + 5 and -k 1 on T;
  -k -1, -k x, -k 1x are refused.

ctest passes the binary as PROCESS_EXTRACTSPIKES_STDERIV_BIN.
"""
import os
import subprocess
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
_ROOT = os.path.normpath(os.path.join(HERE, "..", "..", ".."))


def find(var, name):
    p = os.environ.get(var)
    if p:
        return os.path.abspath(p)
    for c in (os.path.join(_ROOT, "build", "ndmanager-plugins", "src", name, name),
              os.path.join(_ROOT, "build", "src", name, name)):
        if os.path.isfile(c):
            return c
    return None


BIN = find("PROCESS_EXTRACTSPIKES_STDERIV_BIN", "process_extractspikes_stderiv")
if not BIN or not os.path.isfile(BIN):
    print(f"SKIPPED: process_extractspikes_stderiv not found ({BIN})")
    raise SystemExit(0)

NCH, NS, P, LAG = 4, 32, 11, 5
fails = 0


def check(ok, what):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    fails += not ok


def make_fil(path, a, b):
    """Channel 0 falls by a at T (and half of a after it), channels 1-3 by b at
    T + LAG: one unique largest |temporal difference| per channel."""
    rng = np.random.default_rng(3)
    n = 120000
    x = rng.normal(0, 8, (n, NCH))
    t = np.arange(400, n - 400, 997)                       # well apart: one event each
    for s in t:
        x[s, 0] -= a; x[s + 1, 0] -= a / 2
        for c in (1, 2, 3):
            x[s + LAG, c] -= b; x[s + LAG + 1, c] -= b / 2
    np.clip(np.round(x), -32768, 32767).astype("<i2").tofile(path)
    return t


def run(args, d):
    r = subprocess.run([BIN, "-n", str(NCH), "-c", "0,1,2,3", "-w", str(NS), "-p", str(P),
                        "-r", "40", "-l", "32", "-f", "2", "-Z", str(20000 * NCH * 2),
                        "-d", "0", "-W", "8"] + args + ["s"],
                       cwd=d, capture_output=True, text=True)
    res = np.fromfile(os.path.join(d, "s.res.1"), "<i8") if r.returncode == 0 else None
    if r.returncode == 0:
        os.remove(os.path.join(d, "s.res.1"))
    return r.returncode, res, r.stdout + r.stderr


def near(res, t):
    j = np.clip(np.searchsorted(t, res), 1, len(t) - 1)
    a, b = res - t[j - 1], res - t[j]
    return np.where(np.abs(a) <= np.abs(b), a, b)


def main():
    with tempfile.TemporaryDirectory() as d:
        # |stderiv| at T: a on channel 0; at T + LAG: b on each of channels 1-3
        t = make_fil(os.path.join(d, "s.fil"), 1200, 600)
        print(f"{len(t)} planted spikes")
        out = {}
        for k in (None, "0", "1", "4", "9"):
            rc, res, log = run([] if k is None else ["-k", k], d)
            check(rc == 0 and res is not None and len(res) == len(t),
                  f"-k {k}: runs, one detection per spike ({None if res is None else len(res)})")
            out[k] = res
        off = {k: np.median(near(v, t)) for k, v in out.items() if v is not None}
        # the .res time is the re-centred sample; its offset from T is the same constant for
        # every spike, so compare runs by the difference of their offsets
        check(off["1"] - off["0"] == -LAG,
              f"-k 1 moves the re-centred time {LAG} samples earlier than -k 0 (onto channel 0): "
              f"{off['1'] - off['0']:+.0f}")
        check(np.all(near(out["1"], t) == off["1"]) and np.all(near(out["0"], t) == off["0"]),
              "each run places every spike at the same offset from its T")
        for k in (None, "4", "9"):
            check(out[k] is not None and np.array_equal(out[k], out["0"]),
                  f"-k {k}: the same .res as -k 0, byte for byte (negative control)")
        # -C raw: x - group mean, |.| summed: one channel falling by a gives 1.5 a over
        # the group (0.75 a on itself), three falling by b give 1.5 b (0.25 b each)
        t = make_fil(os.path.join(d, "s.fil"), 1200, 1400)
        rr = {}
        for k in ("0", "1", "4"):
            rc, rr[k], _ = run(["-C", "raw", "-k", k], d)
            check(rc == 0 and rr[k] is not None and len(rr[k]) == len(t), f"-C raw -k {k}: runs")
        if all(v is not None for v in rr.values()):
            o0, o1 = np.median(near(rr["0"], t)), np.median(near(rr["1"], t))
            check(np.array_equal(rr["4"], rr["0"]), "-C raw: -k 4 = -k 0 (negative control)")
            check(o1 - o0 == -LAG and np.all(near(rr["1"], t) == o1) and np.all(near(rr["0"], t) == o0),
                  f"-C raw: -k 1 re-centres every spike {LAG} samples earlier, onto channel 0: {o1 - o0:+.0f}")
        for bad in ("-1", "x", "1x"):
            rc, _, log = run(["-k", bad], d)
            check(rc != 0 and "-k must be" in log, f"-k {bad} refused")
        rc, _, log = run(["-k", "2", "-v"], d)
        check(rc == 0 and "topChannels 2" in log, "the run log names the setting")
    print("PASS" if not fails else f"{fails} FAIL")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
