#!/usr/bin/env python3
"""process_subtractspikes leaves the reserved clusters in the recording by default.

A sort keeps the spikes it did not sort under a reserved id (16777116-16777215, formats/clu.md): a chunk
fiber-kit left out, the collided spikes that fit no unit (16777215).  Such a cluster is a mixture, not a
unit; stripped with the others, its mean template was subtracted from spikes it does not fit.

The recording of test_subtractspikes_pairfit (three units, every spike alone in its window), with 15 % of
every unit's spikes moved into cluster 16777215.

  1. The default strip set is the units: the reserved cluster's spikes are left as they are, sample for
     sample, and the log says so; the units are subtracted.
     NEGATIVE CONTROLS: a list that names 16777215 subtracts it; so does `all`; and the same spikes under
     an ordinary id (77) are subtracted by default (the rule is the id, not the content).
  2. --pair-fit: a reserved cluster is neither a partner nor a host.
     NEGATIVE CONTROL: the partners' unit under an ordinary id (77) is named as the partner.
  3. The range is the one in libklustersshared's types.h.
"""
import os
import re
import subprocess
import sys
import tempfile

import numpy as np
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import test_subtractspikes_pairfit as PF  # noqa: E402

SCRIPT = PF.SCRIPT
TYPES_H = os.path.join(HERE, "..", "..", "libklustersshared", "src", "klustersshared", "types.h")
RESERVED = 16777215
fails = 0


def check(ok, what, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    if not ok and detail:
        print("        " + str(detail).replace("\n", "\n        ")[-1200:])
    fails += not ok


def run(d, xi, times, lab, out, strip="-", *flags):
    xi.tofile(f"{d}/s.dat")
    times.astype(np.int64).tofile(f"{d}/s.res.1")
    np.stack([xi[r - PF.PEAK:r - PF.PEAK + PF.NS] for r in times]).tofile(f"{d}/s.spk.1")
    np.concatenate([[4], lab]).astype(np.int32).tofile(f"{d}/s.clu.1")
    spec = f"{d}/s.res.1:{d}/s.spk.1:{d}/s.clu.1:0,1,2,3:{PF.NS}:{PF.PEAK + 1}:-:{strip}"
    p = subprocess.run([sys.executable, SCRIPT, "-n", str(PF.NCH), "-s", str(PF.SR), "--subtraction-mode", "model",
                        *flags, f"{d}/s.dat", f"{d}/{out}", spec], capture_output=True, text=True)
    y = np.fromfile(f"{d}/{out}", np.int16).reshape(-1, PF.NCH).astype(np.float64) if p.returncode == 0 else None
    pairs = []
    if os.path.exists(f"{d}/{out}.pairs"):
        with open(f"{d}/{out}.pairs") as fh:
            pairs = [ln.rstrip("\n").split("\t") for ln in fh if not ln.startswith(("#", "group"))]
    return y, pairs, p.stdout + p.stderr


def main():
    import importlib.util
    if importlib.util.find_spec("scipy") is None:
        print("SKIPPED: scipy not installed")
        return 0
    with tempfile.TemporaryDirectory() as d:
        xi, times, lab, *_ = PF.recording(7, partners=False)
        x0 = xi.astype(np.float64)
        rsv = (np.random.default_rng(1).random(times.size) < 0.15)
        lab_r = lab.copy()
        lab_r[rsv] = RESERVED

        def at(rows):
            return np.concatenate([np.arange(t - PF.PEAK, t - PF.PEAK + PF.NS) for t in times[rows]])

        def rms(y, rows):
            return float(np.sqrt((y[at(rows)] ** 2).mean()))

        w_r = at(rsv)
        y, _, out = run(d, xi, times, lab_r, "default.dat")
        ok = y is not None
        check(ok and np.array_equal(y[w_r], x0[w_r]) and "reserved cluster(s) 16777215" in out and "left in the recording" in out,
              f"default set: the {int(rsv.sum())} spikes of cluster 16777215 are left as they are, and the log says so", out[-900:])
        check(ok and rms(y, ~rsv) < 0.5 * rms(x0, ~rsv) and "3 cluster(s): [2,3,4]" in out,
              f"... and the units are subtracted (RMS at their spikes {rms(x0, ~rsv):.0f} -> {rms(y, ~rsv) if ok else 0:.0f})", out[-900:])

        y2, _, out2 = run(d, xi, times, lab_r, "listed.dat", f"2,3,4,{RESERVED}")
        check(y2 is not None and not np.array_equal(y2[w_r], x0[w_r]) and rms(y2, rsv) < 0.6 * rms(x0, rsv),
              f"NEGATIVE CONTROL: a list that names 16777215 subtracts it ({rms(x0, rsv):.0f} -> {rms(y2, rsv) if y2 is not None else 0:.0f})", out2[-600:])
        y3, _, out3 = run(d, xi, times, lab_r, "all.dat", "all")
        check(y3 is not None and not np.array_equal(y3[w_r], x0[w_r]), "NEGATIVE CONTROL: `all` subtracts it too", out3[-600:])
        lab_o = lab.copy()
        lab_o[rsv] = 77
        y4, _, out4 = run(d, xi, times, lab_o, "ordinary.dat")
        check(y4 is not None and not np.array_equal(y4[w_r], x0[w_r]) and "reserved cluster" not in out4,
              "NEGATIVE CONTROL: the same spikes under an ordinary id (77) are subtracted by default", out4[-600:])

        # pair fit: the partners are spikes of units 3 and 4 added within 3 samples of unit 2's spikes
        xp, tp, lp, host, plag, pcl = PF.recording(11)
        lab_p = lp.copy()
        lab_p[lp == 3] = RESERVED
        _, pr, outp = run(d, xp, tp, lab_p, "pair_reserved.dat", "-", "--pair-fit")
        named = sum(1 for p in pr if int(p[4]) == RESERVED)
        hosts = sum(1 for p in pr if int(p[3]) == RESERVED)
        check(named == 0 and hosts == 0, f"--pair-fit: cluster 16777215 is no partner ({named}) and no host ({hosts})", outp[-600:])
        lab_q = lp.copy()
        lab_q[lp == 3] = 77
        _, pq, outq = run(d, xp, tp, lab_q, "pair_ordinary.dat", "-", "--pair-fit")
        named_q = sum(1 for p in pq if int(p[4]) == 77)
        check(named_q >= 20, f"NEGATIVE CONTROL: the same unit under an ordinary id (77) is named as the partner ({named_q} times)", outq[-600:])

    src = Path(SCRIPT).read_text()
    mine = tuple(int(re.search(rf"^RESERVED_CLUSTER_{k}\s*=\s*(\d+)", src, re.M).group(1)) for k in ("LO", "HI"))
    if os.path.exists(TYPES_H):
        h = Path(TYPES_H).read_text()
        theirs = tuple(int(re.search(rf"kReservedCluster{k}\s*=\s*(\d+)", h).group(1)) for k in ("Lo", "Hi"))
        check(mine == theirs == (2 ** 24 - 100, 2 ** 24 - 1), f"the reserved range is types.h's ({mine[0]}-{mine[1]})", (mine, theirs))
    else:
        check(mine == (2 ** 24 - 100, 2 ** 24 - 1), f"the reserved range is 2^24-100 to 2^24-1 ({mine[0]}-{mine[1]}); types.h not beside the tests")
    print(f"test_subtractspikes_reserved: {'PASS' if not fails else f'{fails} FAILED'}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
