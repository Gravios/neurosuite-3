#!/usr/bin/env python3
"""The save lock is held until the work after the save has ended.

After a save Klusters rebuilds the corrected collision rows and writes the .spkc and the .spkr, on
the GUI thread, one turn of the event loop after the save's done-event.  The lock that holds the
curator's input off was released at that event: an edit made in between was written, with those
files, under the saved stage's name.  The session of test_mark_collisions, through `actionsEnabled`:

  - NEGATIVE CONTROL: before any save no lock was held through one;
  - after Mark Collisions and Save the lock was still on when the work after the save ended;
  - and it is off afterwards (no step would run otherwise), with the .spkc written.
"""
import os
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import run as R                           # noqa: E402
import test_mark_collisions as M          # noqa: E402

check = M.check


def main():
    klusters = R.skip_without_binary()
    with tempfile.TemporaryDirectory() as d:
        base = M.build(d, "lock")[0]
        steps = [{"actionsEnabled": True},
                 {"markCollisions": {"clusters": [2], "apply": True}},
                 {"save": True},
                 {"actionsEnabled": True}]
        ok, st = M.run(klusters, base, steps, d)
        check(ok, "the session opened and every step ran")
        if not ok:
            return 1
        check(st[0].get("lockedThroughSave") is False and st[0].get("saveLocked") is False,
              "NEGATIVE CONTROL: before any save no lock is on and none was held through one")
        check(st[3].get("lockedThroughSave") is True, "the lock was still on when the work after the save ended")
        check(st[3].get("saveLocked") is False and st[3].get("saveRunning") is False, "... and is off afterwards")
        check(os.path.exists(f"{base}.spkc.standard.1"), "that work was done: the .spkc is written")

    print("FAILED" if M.fails else "PASSED", f"({M.fails} failure(s))" if M.fails else "")
    return 1 if M.fails else 0


if __name__ == "__main__":
    sys.exit(main())
