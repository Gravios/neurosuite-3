#!/usr/bin/env python3
"""process_medianthreshold reads whole records and checks its reads and its write.

It did not look at how much it read: a standard input shorter than -s left the rest of the buffer
as it was, and the thresholds came from it.  It closed its -d output unchecked.
  - Standard input shorter than -s: an error naming the bytes read, not thresholds.
  - The -d output on a full device: an error naming the file.
  - A file of odd size is refused, as before (the check that keeps the read within the buffer).
  - NEGATIVE CONTROL: the same records from a file and from standard input give the same thresholds.
Skipped where process_medianthreshold is not found.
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


def main():
    mt = os.environ.get("PROCESS_MEDIANTHRESHOLD_BIN") or shutil.which("process_medianthreshold")
    if not mt:
        print("SKIPPED: process_medianthreshold not found")
        return 0
    rng = np.random.default_rng(1)
    with tempfile.TemporaryDirectory() as d:
        data = rng.normal(0, 100, (5000, 4)).astype("<i2").tobytes()
        dat = os.path.join(d, "s.dat")
        with open(dat, "wb") as fh:
            fh.write(data)
        args = [mt, "-n", "4", "-c", "0,1,2,3"]
        r = subprocess.run(args + ["-f", dat], capture_output=True, text=True)
        whole = r.stdout.strip()
        check(r.returncode == 0 and whole, "a file of whole records gives thresholds", r.stderr[-300:])
        r = subprocess.run(args + ["-s", str(len(data))], input=data, capture_output=True)
        check(r.returncode == 0 and r.stdout.decode().strip() == whole,
              "NEGATIVE CONTROL: the same records on standard input give the same thresholds", r.stderr[-300:])
        r = subprocess.run(args + ["-s", str(10 * len(data))], input=data, capture_output=True, text=False)
        err = r.stderr.decode()
        check(r.returncode != 0 and f"read {len(data)} of {10 * len(data)} bytes" in err,
              "standard input shorter than -s is an error", (err or r.stdout.decode())[-300:])
        odd = os.path.join(d, "odd.dat")
        with open(odd, "wb") as fh:
            fh.write(data + b"\x07")
        r = subprocess.run(args + ["-f", odd], capture_output=True, text=True)
        check(r.returncode != 0 and "not a multiple of record base size" in r.stderr, "a file of odd size is refused",
              r.stderr[-300:])
        if os.path.exists("/dev/full"):
            out = os.path.join(d, "values.txt")
            os.symlink("/dev/full", out)
            r = subprocess.run(args + ["-f", dat, "-d", out], capture_output=True, text=True)
            check(r.returncode != 0 and "error: writing" in r.stderr and out in r.stderr,
                  "the -d output on a full device is an error naming it", r.stderr[-300:])
    print("PASSED" if not fails else f"FAILED ({fails})")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
