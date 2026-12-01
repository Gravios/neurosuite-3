#!/usr/bin/env python3
"""A write that fails is an error: the steps exit non-zero and say which file.

Each step below wrote its output with unchecked fwrite/fclose, so a full disk left a short
file and an exit status of 0 for the next step to misread.  Its output is pointed at /dev/full
(every write fails with ENOSPC):

  - process_pca          the .fet (-f)
  - process_medianfilter the filtered output
  - process_mergefeatures the merged .fet

and each must exit non-zero with "error: writing <file> failed" -- NEGATIVE CONTROL: the same
run to a real file exits 0 and writes it.  Skipped where /dev/full or a binary is missing.
"""
import os
import shutil
import subprocess
import sys
import tempfile

import numpy as np

fails = 0


def check(ok, what, extra=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what + (("\n        " + str(extra)) if (not ok and extra) else ""))
    fails += not ok


def tool(env, name):
    return os.environ.get(env) or shutil.which(name)


def run(cmd, d):
    return subprocess.run(cmd, cwd=d, capture_output=True, text=True, timeout=300)


def both(name, d, out, cmd):
    """The run with `out` on /dev/full, then on a real file."""
    p = os.path.join(d, out)
    if os.path.lexists(p):
        os.remove(p)
    os.symlink("/dev/full", p)
    r = run(cmd, d)
    check(r.returncode != 0 and f"error: writing" in r.stderr and out in r.stderr,
          f"{name}: the output on a full device -> exit {r.returncode}, and the file named", (r.stderr or r.stdout)[-300:])
    os.remove(p)
    r = run(cmd, d)
    check(r.returncode == 0 and os.path.getsize(p) > 0,
          f"NEGATIVE CONTROL: {name} to a real file exits 0 and writes it", (r.stderr or r.stdout)[-300:])


def main():
    if not os.path.exists("/dev/full"):
        print("SKIPPED: no /dev/full")
        return 0
    pca, med, merge = tool("PROCESS_PCA_BIN", "process_pca"), tool("PROCESS_MEDIANFILTER_BIN", "process_medianfilter"), \
        tool("PROCESS_MERGEFEATURES_BIN", "process_mergefeatures")
    if not (pca or med or merge):
        print("SKIPPED: none of process_pca, process_medianfilter, process_mergefeatures found")
        return 0
    rng = np.random.default_rng(3)
    with tempfile.TemporaryDirectory() as d:
        rng.normal(0, 50, (400, 32, 4)).astype("<i2").tofile(os.path.join(d, "s.spk.1"))
        rng.normal(0, 200, (20000, 4)).astype("<i2").tofile(os.path.join(d, "s.dat"))
        np.arange(400, dtype="<i8").tofile(os.path.join(d, "s.res.1"))
        with open(os.path.join(d, "s.features.tmp"), "wb") as fh:          # int32 columns, then int64 rows
            np.array([3], "<i4").tofile(fh)
            (np.arange(1200, dtype="<i8") % 7).tofile(fh)
        if pca:
            both("process_pca", d, "s.fet.1", [pca, "-n", "4", "-w", "32", "-p", "16", "-b", "8", "-a", "15", "-d", "3",
                                              "-f", "s.fet.1", "s.spk.1"])
        else:
            print("  skip: process_pca not found")
        if med:
            both("process_medianfilter", d, "s.fil", [med, "-n", "4", "-w", "10", "s.dat", "s.fil"])
        else:
            print("  skip: process_medianfilter not found")
        if merge:
            both("process_mergefeatures", d, "s.fet.2", [merge, "s.features.tmp", "s.res.1", "s.fet.2"])
        else:
            print("  skip: process_mergefeatures not found")
    print("PASSED" if not fails else f"FAILED ({fails})")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
