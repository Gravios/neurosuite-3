#!/usr/bin/env python3
"""
process_subtractspikes: option edge cases (model mode).

  - --pair-fit with --pair-max-lag 1 runs (its self control has no lag of 2
    or more) and claims partners within 1 sample; NEGATIVE CONTROL: with no
    partners added it claims (almost) none.
"""
import os
import subprocess
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import test_subtractspikes_pairfit as PF  # noqa: E402  (its synthetic recording)

SCRIPT = PF.SCRIPT
fails = 0


def check(ok, what):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    fails += not ok


def write_group(d, x, times, lab, tag="1"):
    times.astype(np.int64).tofile(f"{d}/s.res.{tag}")
    np.stack([x[r - PF.PEAK:r - PF.PEAK + PF.NS] for r in times]).tofile(f"{d}/s.spk.{tag}")
    np.concatenate([[lab.max() + 1], lab]).astype(np.int32).tofile(f"{d}/s.clu.{tag}")
    return f"{d}/s.res.{tag}:{d}/s.spk.{tag}:{d}/s.clu.{tag}:0,1,2,3:{PF.NS}:{PF.PEAK}"


def run(d, out, specs, *flags):
    p = subprocess.run([sys.executable, SCRIPT, "-n", str(PF.NCH), "-s", str(PF.SR), *flags,
                        f"{d}/s.dat", f"{d}/{out}", *specs], capture_output=True, text=True)
    return p.returncode, p.stderr


def pairs_rows(path):
    if not os.path.exists(path):
        return None
    return [ln.rstrip("\n").split("\t") for ln in open(path) if not ln.startswith(("#", "group"))]


def main():
    import importlib.util
    if importlib.util.find_spec("scipy") is None:
        print("test_subtractspikes_options: SKIP (scipy not installed)")
        return 0
    with tempfile.TemporaryDirectory() as d:
        x, times, lab, host, plag, pcl = PF.recording(7, partner_lags=(-1, 2))
        x.tofile(f"{d}/s.dat")
        spec = write_group(d, x, times, lab)

        print("--pair-max-lag 1")
        rc, err = run(d, "l1.dat", [spec], "--pair-fit", "--pair-max-lag", "1")
        check(rc == 0, f"runs (exit {rc}{': ' + err.strip().splitlines()[-1] if rc else ''})")
        p1 = pairs_rows(f"{d}/l1.dat.pairs") or []
        check(len(p1) > 0 and all(abs(int(r[5])) <= 1 for r in p1),
              f"{len(p1)} partners claimed, all within 1 sample")
    with tempfile.TemporaryDirectory() as d:
        x, times, lab, *_ = PF.recording(8, partners=False)
        x.tofile(f"{d}/s.dat")
        spec = write_group(d, x, times, lab)
        rc, _ = run(d, "n1.dat", [spec], "--pair-fit", "--pair-max-lag", "1")
        n1 = pairs_rows(f"{d}/n1.dat.pairs") or []
        nu = int(np.sum(lab >= 2))
        check(rc == 0 and len(n1) <= 0.01 * nu,
              f"NEGATIVE CONTROL: no partners added -> {len(n1)} claims of {nu} unit spikes")

    print("test_subtractspikes_options: " + ("PASS" if fails == 0 else f"FAIL ({fails})"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
