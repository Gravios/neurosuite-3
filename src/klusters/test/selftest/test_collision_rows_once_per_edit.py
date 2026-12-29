#!/usr/bin/env python3
"""The corrected collision rows are rebuilt once after an edit, not after each realign it sets off.

A new child is realigned automatically, and so is every child it took spikes from.  Each of those
realigns ended with a rebuild of the corrected rows -- every collided spike of the group fitted
again -- so one new child of a parent with many children cost as many rebuilds as it has children.
The session of test_mark_collisions with cluster 2 in 20 children, through `collisionRows`
("builds": the rebuilds so far) and `collisionChild`:

  - the marked rows, spread over cluster 2's children, become one new child: several children are
    realigned (the test needs at least five);
  - the rebuilds for that edit are at most three (the edit's own, one once the realigns have ended,
    one to spare), NEGATIVE CONTROL: fewer than the realigns, which was their number before;
  - the rows are not outdated afterwards, and corrected as a rebuild made on demand corrects them:
    the same number of rows, the same records served.
"""
import os
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import run as R                           # noqa: E402
import test_mark_collisions as M          # noqa: E402

check = M.check
KIDS = 20                                 # children of cluster 2 (odd ids), and as many of cluster 3 (even)


def main():
    klusters = R.skip_without_binary()
    with tempfile.TemporaryDirectory() as d:
        base, clu, plan, _before, _raw = M.build(d, "once")
        rng = np.random.default_rng(3)
        clc = np.where(clu == 2, 2 * rng.integers(1, KIDS + 1, len(clu)) - 1, 2 * rng.integers(1, KIDS + 1, len(clu))).astype(np.int32)
        with open(f"{base}.clc.standard.1", "wb") as fh:
            np.array([np.unique(clc).size], np.int32).tofile(fh)
            clc.tofile(fh)
        with open(f"{base}.clp.standard.1", "wb") as fh:
            np.array([2 * KIDS], np.int32).tofile(fh)
            np.where(np.arange(1, 2 * KIDS + 1) % 2 == 1, 2, 3).astype(np.int32).tofile(fh)
        ask = [int(i) for i in plan[2][0]][:12]
        steps = [{"markCollisions": {"clusters": [2], "apply": True}},
                 {"collisionRows": {}},
                 {"collisionChild": {"clusters": [2]}},
                 {"collisionRows": {"rows": ask}},
                 {"collisionRows": {"refresh": True, "rows": ask}}]
        rep = R.run(klusters, f"{base}.clu.standard.1", steps, d)
        realigns = sum("realignDone" in r for r in rep.get("results", []))
        st = [r for r in rep.get("results", []) if "realignDone" not in r]
        ok = rep.get("rc") == 0 and len(st) == len(steps)
        check(ok, "the session opened and every step ran", rep.get("stderr", "")[-1500:])
        if not ok:
            return 1
        made = st[2].get("created", [])
        check(len(made) == 1 and realigns >= 5, "one new child from the marked rows; its source children are realigned too",
              f"{made}, {realigns} realigns")
        builds = st[3]["builds"] - st[1]["builds"]
        print(f"      {realigns} realigns after the edit, {builds} rebuild(s) of the collision rows")
        check(1 <= builds <= 3, "the edit and its realigns end in at most three rebuilds", str(builds))
        check(builds < realigns, "NEGATIVE CONTROL: fewer rebuilds than realigns (one per realign before)", f"{builds} vs {realigns}")
        check(st[3].get("outdated") is False and st[3].get("corrected", 0) > 0, "afterwards the rows are corrected and not outdated",
              str({k: st[3].get(k) for k in ("outdated", "corrected")}))
        same = st[3].get("corrected") == st[4].get("corrected") and st[3].get("records") == st[4].get("records")
        check(same and st[4]["builds"] == st[3]["builds"] + 1, "a rebuild made on demand corrects the same rows to the same records",
              str((st[3].get("corrected"), st[4].get("corrected"))))

    print("FAILED" if M.fails else "PASSED", f"({M.fails} failure(s))" if M.fails else "")
    return 1 if M.fails else 0


if __name__ == "__main__":
    sys.exit(main())
