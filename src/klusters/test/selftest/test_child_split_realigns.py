#!/usr/bin/env python3
"""The automatic realign after an edit of CHILDREN: a split's pieces and a recluster's outputs.

A split or a recluster of parent clusters is followed by the automatic realign of what it made;
on the child layer nothing was realigned.  Now the children the edit produced are realigned, one
after the other, with the same switch and the same size limit as the parents.

SPLIT  the session of test_core_cut with a child layer (child 10002 = parent 2: unit A and 100
spikes of unit B; child 10003 = parent 3).  `coreCut [10002]` on the children makes one new child.
  * automatic realign on: the realign log names the new child and 10002; spikes of parent 2 move,
    none of parent 3; the child layer still holds the same three children and the .clu is as it was;
  * NEGATIVE CONTROL  automatic realign off: nothing is realigned, no time changes;
  * the size limit between the two pieces: the new child is realigned, 10002 is left and named;
  * UNDO  the split and its realigns are one step: one Undo, Save, and the times and the child
    layer are the session's again.
RECLUSTER  the session of test_child_recluster_undo (one parent, children of 700 and 100 spikes),
the larger reclustered with KiloKlustaKwik_cpu (KKK_BIN, else the build tree's; this part is
skipped when there is none).
  * on: every child the recluster made is realigned, and the untouched child 20001 is not;
  * NEGATIVE CONTROL  off: nothing is realigned.
"""
import os
import re
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import session as S                       # noqa: E402
import run as R                           # noqa: E402
import test_core_cut as C                 # noqa: E402
import test_recluster_klustakwik as K     # noqa: E402

fails = 0
H = lambda **k: {"hierarchy": k}          # noqa: E731


def check(ok, what, extra=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what + (("\n        " + str(extra)) if (not ok and extra) else ""))
    fails += not ok


def realign_log(rep):
    log = [ln for ln in rep.get("stderr", "").splitlines()
           if re.search(r"Realign of cluster|\[realign\]|left as they are", ln)]
    ids = sorted({int(m.group(1)) for ln in log for m in [re.search(r"Realign of cluster (\d+)", ln)] if m})
    return log, ids


def split_case(klusters, auto, limit, undo=False):
    with tempfile.TemporaryDirectory() as d:
        base, made = S.make_session(d, "rat")
        clu, _ = C.relabel(base)
        with open(f"{base}.clc.standard.1", "wb") as fh:          # child c = parent c, upgraded on load
            np.array([len(np.unique(clu))], np.int32).tofile(fh)
            clu.astype(np.int32).tofile(fh)
        with open(f"{base}.clp.standard.1", "wb") as fh:
            np.array([3], np.int32).tofile(fh)
            np.array([0, 2, 3], np.int32).tofile(fh)
        steps = [{"coreCut": [10002], "children": True}] + ([H(undo=True)] if undo else []) + [{"save": True}]
        rep = R.run(klusters, f"{base}.clu.standard.1", steps, d,
                    autoRealign=auto, autoRenumber=False, realignVerbose=True, realignMode=0,
                    autoRealignMaxClusterSize=limit)
        steps = [r for r in rep.get("results", []) if "step" in r]
        created = steps[0].get("created", []) if steps else []
        log, ids = realign_log(rep)
        moved = S.read_res(f"{base}.res.standard.1") != made["res"]
        clc = S.read_clu(f"{base}.clc.standard.1")
        ok = rep.get("code") == 0 and all(r.get("ok", True) for r in steps)
        return dict(ok=ok, created=created, ids=ids, log=log, moved2=int(moved[clu == 2].sum()), clu0=clu,
                    moved3=int(moved[clu == 3].sum()), clc=clc, clu_same=np.array_equal(S.read_clu(f"{base}.clu.standard.1"), clu))


def recluster_case(klusters, kkk, auto):
    with tempfile.TemporaryDirectory() as d:
        base, m = S.make_session(d, "kk", n_per_unit=400)
        n = m["clu"].size
        for kind, ids, hdr in (("clu", np.full(n, 2), 3),
                               ("clc", np.where(np.arange(n) % 8 == 0, 20001, 20000), 2),
                               ("clp", np.r_[np.zeros(19999), 2, 2], 20001)):
            with open(f"{base}.{kind}.standard.1", "wb") as fh:
                np.array([hdr], np.int32).tofile(fh)
                np.asarray(ids).astype(np.int32).tofile(fh)
        rep = R.run(klusters, f"{base}.clu.standard.1",
                    [H(), H(showChildren=[20000]),
                     {"recluster": "", "opts": dict(exe=kkk, autoSelect=False, args=K.T + "1111111111111")}, H()],
                    d, timeout=600, autoRealign=auto, autoRenumber=False, realignVerbose=True, realignMode=0,
                    autoRealignMaxClusterSize=0)
        res = [r for r in rep.get("results", []) if "childSizes" in r]
        log, ids = realign_log(rep)
        after = {int(k): v for k, v in res[-1]["childSizes"].items()} if res else {}
        return dict(ok=rep.get("code") == 0 and len(res) >= 2, ids=ids, log=log, after=after,
                    tail=rep.get("stderr", "")[-300:])


def main():
    klusters = R.skip_without_binary()

    print("SPLIT, automatic realign on, no size limit")
    r = split_case(klusters, True, 0)
    new = r["created"][0] if len(r["created"]) == 1 else 0
    check(r["ok"] and new > 0, f"the cut makes one new child ({r['created']})", r["log"])
    check(r["ids"] == sorted([new, 10002]), f"the new child and its source 10002 are realigned ({r['ids']})", r["log"])
    check(r["moved2"] > 50 and r["moved3"] == 0,
          f"spikes of parent 2 move ({r['moved2']}), none of parent 3 ({r['moved3']})")
    v, c = np.unique(r["clc"], return_counts=True)
    check(sorted(v.tolist()) == sorted([10002, 10003, new]) and r["clu_same"],
          f"the child layer holds the same three children and the .clu is unchanged ({dict(zip(v.tolist(), c.tolist()))})")
    sizes = dict(zip(v.tolist(), c.tolist()))
    n_new, n_src = sizes.get(new, 0), sizes.get(10002, 0)

    print("SPLIT, negative control: automatic realign off")
    r = split_case(klusters, False, 0)
    check(r["ok"] and len(r["created"]) == 1, f"the same cut ({r['created']})", r["log"])
    check(not r["ids"] and r["moved2"] == 0 and r["moved3"] == 0,
          f"nothing is realigned and no time changes ({r['ids']}, {r['moved2']} moved)", r["log"])

    if n_new and n_src > n_new + 1:
        limit = (n_new + n_src) // 2
        print(f"SPLIT, the size limit between the pieces ({n_new} < {limit} <= {n_src})")
        r = split_case(klusters, True, limit)
        new = r["created"][0] if len(r["created"]) == 1 else 0
        check(r["ok"] and r["ids"] == [new], f"only the new child is realigned ({r['ids']})", r["log"])
        check(any("child cluster(s) 10002 left as they are" in ln for ln in r["log"]),
              "and the log says child 10002 was left as it is", r["log"])
    else:
        check(False, f"the pieces differ in size, so the limit can sit between them ({n_new}, {n_src})")

    print("SPLIT, then one Undo")
    r = split_case(klusters, True, 0, undo=True)
    check(r["ok"] and len(r["ids"]) == 2, f"the cut and its two realigns were made ({r['ids']})", r["log"])
    check(r["moved2"] == 0 and r["moved3"] == 0, f"one Undo: every time is the session's again ({r['moved2']} differ)")
    check(np.array_equal(np.where(r["clc"] >= 10000, r["clc"] - 10000, r["clc"]), r["clu0"]) and r["clu_same"],
          f"and the child layer is ({dict(zip(*[x.tolist() for x in np.unique(r['clc'], return_counts=True)]))})")

    kkk = K.sorter()
    if not kkk:
        print("RECLUSTER: skipped (no KiloKlustaKwik_cpu: build it or set KKK_BIN)")
    else:
        print("RECLUSTER of child 20000, automatic realign on")
        r = recluster_case(klusters, kkk, True)
        made = sorted(c for c in r["after"] if c != 20001)
        check(r["ok"] and len(made) >= 1 and 20000 not in r["after"], f"the recluster replaced child 20000 ({r['after']})", r["tail"])
        check(r["ids"] == made, f"every child it made is realigned ({r['ids']} of {made})", r["log"])
        check(20001 not in r["ids"], "the untouched child 20001 is not", r["log"])
        print("RECLUSTER, negative control: automatic realign off")
        r = recluster_case(klusters, kkk, False)
        check(r["ok"] and not r["ids"], f"nothing is realigned ({r['ids']})", r["log"])

    print(f"test_child_split_realigns: {'PASS' if not fails else 'FAIL'} ({fails} failed)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
