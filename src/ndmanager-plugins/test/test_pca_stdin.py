#!/usr/bin/env python3
"""process_pca reads its waveforms from standard input when the input is "-".

The help names the form (`process_pca [options] -`, with -s giving the size), but the test that
chose it could never be true, so "-" was opened as a file named "-" and the run failed.
  - The same .spk given as a file and on standard input ("-", -s bytes) gives the same .fet.
  - NEGATIVE CONTROL: "-" without -s is refused ("missing size for standard input").
Skipped where process_pca is not found.
"""
import os
import shutil
import subprocess
import sys
import tempfile

import numpy as np
from pathlib import Path

fails = 0


def check(ok, what, extra=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what + (("\n        " + str(extra)) if (not ok and extra) else ""))
    fails += not ok


def main():
    pca = os.environ.get("PROCESS_PCA_BIN") or shutil.which("process_pca")
    if not pca:
        print("SKIPPED: process_pca not found")
        return 0
    rng = np.random.default_rng(5)
    with tempfile.TemporaryDirectory() as d:
        spk = os.path.join(d, "s.spk.1")
        rng.normal(0, 50, (300, 32, 4)).astype("<i2").tofile(spk)
        common = ["-n", "4", "-w", "32", "-p", "16", "-b", "8", "-a", "15", "-d", "3"]
        r = subprocess.run([pca] + common + ["-f", "file.fet", "s.spk.1"], cwd=d, capture_output=True, text=True)
        check(r.returncode == 0, "the .spk as a file", r.stderr[-300:])
        with open(spk, "rb") as fh:
            r = subprocess.run([pca] + common + ["-s", str(os.path.getsize(spk)), "-f", "stdin.fet", "-"], cwd=d,
                               stdin=fh, capture_output=True, text=True)
        check(r.returncode == 0, "the .spk on standard input (\"-\", -s bytes)", r.stderr[-300:])
        a, b = os.path.join(d, "file.fet"), os.path.join(d, "stdin.fet")
        check(os.path.exists(b) and Path(a).read_bytes() == Path(b).read_bytes(), "the two .fet files are the same")
        with open(spk, "rb") as fh:
            r = subprocess.run([pca] + common + ["-f", "nosize.fet", "-"], cwd=d, stdin=fh, capture_output=True, text=True)
        check(r.returncode != 0 and "missing size for standard input" in r.stderr,
              "NEGATIVE CONTROL: \"-\" without -s is refused", r.stderr[-300:])
    print("PASSED" if not fails else f"FAILED ({fails})")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
