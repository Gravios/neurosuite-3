#!/usr/bin/env python3
"""process_mergespikes (ndm_redetectspikes): the .clu is the binary one of formats/clu.md.

It read and wrote plain text: a .clu of Klusters, KiloKlustaKwik or fiber-kit stopped the merge, and
the one it made for a group without one could not be read by the next program.

  1. a binary .clu: the old spikes keep their ids, the new ones get 0, the file is int32 with the
     number of distinct ids first; .res and .spk hold the same rows.
  2. the plain-text form is read, and written back as binary.
  3. no .clu: every id is 0.
  4. NEGATIVE CONTROL: a .clu of a torn length stops the merge and nothing is changed.
"""
import os
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np

SCRIPT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "scripts", "process_mergespikes")
fails = 0


def check(ok, what, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what + ("" if ok else f"\n        {str(detail)[-600:]}"))
    fails += not ok


OLD, NEW = np.array([100, 300, 500]), np.array([200, 300, 600])
IDS = np.array([7, 2, 16777215])


def merge(d, clu):
    for stem, t, v in (("s", OLD, 1), ("c", NEW, 5)):
        t.astype("<i8").tofile(f"{d}/{stem}.res.1")
        (np.arange(t.size)[:, None] + np.full((1, 8), v)).astype("<i2").tofile(f"{d}/{stem}.spk.1")
    Path(f"{d}/s.clu.1").unlink(missing_ok=True)
    if clu is not None:
        Path(f"{d}/s.clu.1").write_bytes(clu)
    r = subprocess.run([sys.executable, SCRIPT, "s:c:1:4:2"], cwd=d, capture_output=True, text=True)
    return r, np.fromfile(f"{d}/s.res.1", "<i8"), np.fromfile(f"{d}/s.spk.1", "<i2").reshape(-1, 8), Path(f"{d}/s.clu.1")


def main():
    binary = np.concatenate([[3], IDS]).astype("<i4").tobytes()
    with tempfile.TemporaryDirectory() as d:
        for what, clu, want in (("a binary .clu: ids kept, new spikes 0, written as binary", binary, [7, 0, 2, 16777215, 0]),
                                ("a plain-text .clu is read, and written as binary", b"3\n7\n2\n16777215\n", [7, 0, 2, 16777215, 0]),
                                ("no .clu: all 0", None, [0, 0, 0, 0, 0])):
            r, res, spk, p = merge(d, clu)
            got = np.fromfile(p, "<i4") if p.exists() else None
            check(r.returncode == 0 and got is not None and got.tolist() == [len(set(want)), *want], what, (r.stderr, got))
            check(res.tolist() == [100, 200, 300, 500, 600] and spk[:, 0].tolist() == [1, 5, 2, 3, 7], "  the .res and .spk rows", (res, spk[:, 0]))
        r, res, _, p = merge(d, binary[:-1])
        check(r.returncode != 0 and res.tolist() == OLD.tolist() and p.read_bytes() == binary[:-1],
              "NEGATIVE CONTROL: a torn .clu stops the merge, nothing changed", r.stderr)
    print("FAILED" if fails else "all passed")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
