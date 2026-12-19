#!/usr/bin/env python3
"""Marks not yet saved are saved with the clustering, and a close asks about them.

Clusters > Mark Collisions holds its marks in memory until Save, and Clusters > Mark as Template
its units.  Until 2026-11-30 the close did not count either as a change (a session with only
marks closed without asking, and they were gone), the collision marks were written after the save
had reported done -- after the close, for a save the close asked for -- and the template marks
only by the Save menu's path.  Both are now written in the save's own commit.

The session of test_mark_collisions (cluster 2's collisions):

  - a Save writes the marks with it: the [save] line counts the .eap among the files written and
    nothing is written after it; the .eap is the reference for what follows;
  - marks only, then close: the close asks, and Yes writes the same .eap (byte for byte) --
    NEGATIVE CONTROL: answered No, the .eap is as it was;
  - marks and an edit, then close, Yes: the .clu and the same .eap;
  - after a Save the marks are no longer pending: closing asks nothing;
  - template marks only, then close: the close asks; Yes writes the sidecar with the unit --
    NEGATIVE CONTROL: answered No, no sidecar;
  - template marks and Save: the sidecar holds the units; unmarked and Save: it is removed;
  - NEGATIVE CONTROL: a session opened and closed with nothing done asks nothing.
"""
import glob
import os
import re
import sys
import tempfile
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import run as R                           # noqa: E402
import test_mark_collisions as M          # noqa: E402

check = M.check
MARK = {"markCollisions": {"clusters": [2], "apply": True}}


def snap(d, pattern):
    return {os.path.basename(p): Path(p).read_bytes() for p in glob.glob(os.path.join(d, pattern))
            if not p.endswith((".bak", ".saving", ".rollback"))}


def close_of(rep):
    return next((x for x in rep.get("results", []) if "close" in x.get("step", {})), {})


def session(d):
    base, clu, plan, before, raw = M.build(d, "sm")
    return base, f"{base}.clu.standard.1"


def main():
    klusters = R.skip_without_binary()

    # ── the reference: a Save writes the marks in its commit ──
    with tempfile.TemporaryDirectory() as d:
        base, cluf = session(d)
        e0 = snap(d, "*.eap.*")
        rep = R.run(klusters, cluf, [MARK, {"save": True}, {"wait": 300}, {"close": True}], d)
        mk = next((x for x in rep.get("results", []) if "markCollisions" in x.get("step", {})), {})
        line = next((ln for ln in rep.get("stderr", "").splitlines() if "[save] Save:" in ln), "")
        written = re.search(r"write ([0-9]+) file\(s\)", line)
        ref_eap = snap(d, "*.eap.*")
        ref_tcl = snap(d, "*.tcl.*")
        check(rep.get("rc") == 0 and mk.get("marked", 0) > 0 and ref_eap != e0
              and written and int(written.group(1)) >= 1 and "collision offsets" not in line,
              "a Save writes the marks in its commit: the .eap is among the files written, nothing is written after it",
              f"marked {mk.get('marked')}; {line}")
        check("dialog" not in close_of(rep), "... and after it the marks are no longer pending: closing asks nothing",
              str(close_of(rep).get("dialog")))

    # ── marks only, then close ──
    with tempfile.TemporaryDirectory() as d:
        base, cluf = session(d)
        rep = R.run(klusters, cluf, [MARK, {"close": True}], d)
        c = close_of(rep)
        check(rep.get("rc") == 0 and "modified" in str(c.get("dialog", "")) and snap(d, "*.eap.*") == ref_eap
              and snap(d, "*.tcl.*") == ref_tcl,
              "marks only, then close: the close asks, and Yes writes the same .eap (and .tcl) as a Save",
              str(c.get("dialog")))
    with tempfile.TemporaryDirectory() as d:
        base, cluf = session(d)
        e0 = snap(d, "*.eap.*")
        rep = R.run(klusters, cluf, [MARK, {"close": True}], d, answerNo=["modified"])
        check(rep.get("rc") == 0 and "modified" in str(close_of(rep).get("dialog", "")) and snap(d, "*.eap.*") == e0,
              "NEGATIVE CONTROL: answered No, the .eap is as it was")

    # ── marks and an edit, then close ──
    with tempfile.TemporaryDirectory() as d:
        base, cluf = session(d)
        c0 = Path(cluf).read_bytes()
        rep = R.run(klusters, cluf, [MARK, {"select": [2]}, {"moveToEnd": True}, {"close": True}], d)
        check(rep.get("rc") == 0 and "modified" in str(close_of(rep).get("dialog", "")) and Path(cluf).read_bytes() != c0
              and snap(d, "*.eap.*") == ref_eap,
              "marks and an edit, then close, Yes: the .clu saved and the same .eap")

    # ── template marks ──
    side = lambda d: glob.glob(os.path.join(d, "*.templates.*"))     # noqa: E731
    with tempfile.TemporaryDirectory() as d:
        base, cluf = session(d)
        rep = R.run(klusters, cluf, [{"templateMarks": [2]}, {"close": True}], d)
        tm = next((x for x in rep.get("results", []) if "templateMarks" in x.get("step", {})), {})
        files = side(d)
        check(rep.get("rc") == 0 and tm.get("marked") == [2] and "modified" in str(close_of(rep).get("dialog", ""))
              and len(files) == 1 and Path(files[0]).read_text() == "2\n"
              and os.path.basename(files[0]) == os.path.basename(tm.get("sidecar", "")),
              "template marks only, then close: the close asks; Yes writes the sidecar with the unit",
              str({"marked": tm.get("marked"), "dialog": close_of(rep).get("dialog"), "files": files}))
    with tempfile.TemporaryDirectory() as d:
        base, cluf = session(d)
        rep = R.run(klusters, cluf, [{"templateMarks": [2]}, {"close": True}], d, answerNo=["modified"])
        check(rep.get("rc") == 0 and "modified" in str(close_of(rep).get("dialog", "")) and not side(d),
              "NEGATIVE CONTROL: answered No, no sidecar")
    with tempfile.TemporaryDirectory() as d:
        base, cluf = session(d)
        rep = R.run(klusters, cluf, [{"templateMarks": [2, 3]}, {"save": True}, {"wait": 300}], d)
        files = side(d)
        check(rep.get("rc") == 0 and len(files) == 1 and Path(files[0]).read_text() == "2\n3\n",
              "template marks and Save: the sidecar holds the units", str([Path(f).read_text() for f in files]))
        rep = R.run(klusters, cluf, [{"templateMarks": [2, 3]}, {"save": True}, {"wait": 300}, {"close": True}], d)
        tm = next((x for x in rep.get("results", []) if "templateMarks" in x.get("step", {})), {})
        check(rep.get("rc") == 0 and tm.get("marked") == [] and not side(d) and "dialog" not in close_of(rep),
              "unmarked and Save: the sidecar is removed, and closing asks nothing",
              str({"marked": tm.get("marked"), "files": side(d), "dialog": close_of(rep).get("dialog")}))

    # ── NEGATIVE CONTROL: nothing done ──
    with tempfile.TemporaryDirectory() as d:
        base, cluf = session(d)
        rep = R.run(klusters, cluf, [{"close": True}], d)
        check(rep.get("rc") == 0 and close_of(rep).get("closed") is True and "dialog" not in close_of(rep),
              "NEGATIVE CONTROL: a session opened and closed with nothing done asks nothing", str(close_of(rep)))

    print("FAILED" if M.fails else "PASSED", f"({M.fails} failure(s))" if M.fails else "")
    return 1 if M.fails else 0


if __name__ == "__main__":
    sys.exit(main())
