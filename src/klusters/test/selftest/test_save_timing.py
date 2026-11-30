#!/usr/bin/env python3
"""A save says how long each part of it took.

Klusters writes one line per save to its log, and the same text to the status bar:

    [save] Save: write 3 file(s) 17 ms, install 1 ms, working copies renewed 12 ms;
           then collision rows rebuilt 0 ms, templates of 2 unit(s) 812 ms

-- the save itself (on the save thread: the re-extract when the preference asks for it, the files
written, their install, the working copies) and the work after it on the GUI thread (the
collision rows, the .spkc, the residual records, the .fetr; then the application's: template
generation, a working stage's install and reopen), which keeps Klusters busy after
"Save file done".

  - a merge-free edit (T on a cluster), then Save: one [save] line, with the files written and
    installed and the collision rows rebuilt, each with its time in ms;
  - with a template unit marked, the line ends with the template generation; a working stage's
    Save, with its install and reopen (one line each: it waits for them);
  - NEGATIVE CONTROL: the same run without the Save: no [save] line.
"""
import os
import re
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import run as R                    # noqa: E402
import session as S                # noqa: E402
import test_residual_working_stage as W   # noqa: E402

fails = 0


def check(ok, what, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what + ("" if ok else f"\n        {detail}"))
    fails += not ok


def main():
    klusters = R.skip_without_binary()
    with tempfile.TemporaryDirectory() as d:
        base, _ = S.make_session(d, "st", n_per_unit=200)
        rep = R.run(klusters, f"{base}.clu.standard.1",
                    [{"select": [2]}, {"moveToEnd": True}, {"save": True}, {"wait": 500}], d, timeout=600)
        lines = [ln for ln in rep.get("stderr", "").splitlines() if "[save] Save:" in ln]
        line = lines[0] if lines else ""
        check(rep.get("rc") == 0 and len(lines) == 1, "one [save] line for one Save", rep.get("stderr", "")[-600:])
        check(re.search(r"write [0-9]+ file\(s\) [0-9]+ ms", line) and re.search(r"install [0-9]+ ms", line)
              and re.search(r"then .*collision rows rebuilt [0-9]+ ms", line),
              "it names the files written, their install and the collision rows, each with its time", line)
    # The application's work after the save is in the same line: template generation ...
    with tempfile.TemporaryDirectory() as d:
        base, _ = S.make_session(d, "st", n_per_unit=200)
        rep = R.run(klusters, f"{base}.clu.standard.1",
                    [{"templateMarks": [2]}, {"save": True}, {"wait": 1500}], d, timeout=600)
        lines = [ln for ln in rep.get("stderr", "").splitlines() if "[save] Save:" in ln]
        line = lines[0] if lines else ""
        check(rep.get("rc") == 0 and len(lines) == 1 and re.search(r"then .*collision rows rebuilt [0-9]+ ms.*, templates of 1 unit\(s\) [0-9]+ ms", line),
              "with a template unit marked: one line, the template generation after the collision rows", line or rep.get("stderr", "")[-600:])
    # ... and a working stage's install and reopen
    with tempfile.TemporaryDirectory() as d:
        base, ok = W.session(d, [2])
        rep = R.run(klusters, f"{base}.clu.standard.1", [W.ADD([2]), {"save": True}, {"wait": 3000}], d, timeout=900)
        lines = [ln for ln in rep.get("stderr", "").splitlines() if "[save] Save:" in ln]
        line = lines[-1] if lines else ""
        check(ok and rep.get("rc") == 0 and len(lines) == 1 and re.search(r"working stage installed and reopened [0-9]+ ms", line),
              "a working stage's Save: one line, with its install and reopen", line or rep.get("stderr", "")[-600:])
    with tempfile.TemporaryDirectory() as d:
        base, _ = S.make_session(d, "st", n_per_unit=200)
        rep = R.run(klusters, f"{base}.clu.standard.1",
                    [{"select": [2]}, {"moveToEnd": True}, {"wait": 500}], d, timeout=600)
        check(rep.get("rc") == 0 and "[save]" not in rep.get("stderr", ""),
              "NEGATIVE CONTROL: no Save, no [save] line", rep.get("stderr", "")[-600:])
    print("PASSED" if not fails else f"FAILED ({fails})")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
