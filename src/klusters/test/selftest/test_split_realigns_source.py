#!/usr/bin/env python3
"""After a split the automatic realign takes every piece, as it does after a recluster.

Split > Split Off Spurious Spikes (and every other split of one cluster into two) used to queue
only the split-off cluster for the automatic realign; the source, which had just lost the spikes
that pulled its template, kept its old alignment.  A recluster realigns all its outputs.  Now the
source that still holds spikes is realigned too.

Session: the synthetic one relabelled as in test_core_cut -- cluster 2 holds unit A (300 spikes)
and 100 spikes of unit B, cluster 3 the other 200 of unit B.  `coreCut [2]` splits the foreign
spikes off into one new cluster.
  * automatic realign on, no size limit: the realign log names the new cluster AND cluster 2;
    cluster 3, which the split did not touch, is not realigned;
  * NEGATIVE CONTROL  automatic realign off: nothing is realigned and no time changes;
  * the size limit still protects a large source: with the limit between the two pieces' sizes
    the new cluster is realigned, cluster 2 is not, and the log says it was left as it is.
"""
import os
import re
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import session as S            # noqa: E402
import run as R                # noqa: E402
import test_core_cut as C      # noqa: E402

fails = 0


def check(ok, what, extra=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what + (("\n        " + str(extra)) if (not ok and extra) else ""))
    fails += not ok


def case(klusters, auto, limit):
    with tempfile.TemporaryDirectory() as d:
        base, made = S.make_session(d, "rat")
        C.relabel(base)
        rep = R.run(klusters, f"{base}.clu.standard.1", [{"coreCut": [2]}, {"save": True}], d,
                    autoRealign=auto, autoRenumber=False, realignVerbose=True, realignMode=0,
                    autoRealignMaxClusterSize=limit)
        steps = [r for r in rep.get("results", []) if "step" in r]
        created = steps[0].get("created", []) if steps else []
        log = [ln for ln in rep.get("stderr", "").splitlines()
               if re.search(r"Realign of cluster|\[realign\]|left as they are", ln)]
        realigned = sorted({int(m.group(1)) for ln in log for m in [re.search(r"Realign of cluster (\d+)", ln)] if m})
        moved = int((S.read_res(f"{base}.res.standard.1") != made["res"]).sum())
        sizes = np.bincount(S.read_clu(f"{base}.clu.standard.1"))
        ok = rep.get("code") == 0 and all(r.get("ok", True) for r in steps)
        return ok, created, realigned, log, moved, sizes


def main():
    global fails
    klusters = R.skip_without_binary()

    print("-- automatic realign on, no size limit")
    ok, created, realigned, log, moved, sizes = case(klusters, True, 0)
    new = created[0] if len(created) == 1 else 0
    check(ok and new > 3, f"the cut makes one new cluster ({created})", log)
    check(new in realigned, f"the new cluster {new} is realigned ({realigned})", log)
    check(2 in realigned, f"the source, cluster 2, is realigned too ({realigned})", log)
    check(3 not in realigned, f"cluster 3, which the split did not touch, is not ({realigned})", log)
    n_src, n_new = (int(sizes[2]), int(sizes[new])) if new and new < sizes.size else (0, 0)

    print("-- negative control: automatic realign off")
    ok, created, realigned, log, moved, _ = case(klusters, False, 0)
    check(ok and len(created) == 1, f"the same cut ({created})", log)
    check(not realigned and moved == 0, f"nothing is realigned and no time changes ({realigned}, {moved} spikes moved)", log)

    if n_new and n_src > n_new + 1:
        limit = (n_src + n_new) // 2
        print(f"-- the size limit between the pieces ({n_new} < {limit} <= {n_src})")
        ok, created, realigned, log, moved, _ = case(klusters, True, limit)
        new = created[0] if len(created) == 1 else 0
        check(ok and new in realigned and 2 not in realigned,
              f"the new cluster is realigned, the large source is not ({realigned})", log)
        check(any("left as they are" in ln and re.search(r"cluster\(s\) 2\b", ln) for ln in log),
              "and the log says cluster 2 was left as it is", log)
    else:
        check(False, f"the pieces differ in size, so the limit can sit between them ({n_new}, {n_src})")

    print("FAILED" if fails else "PASSED")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
