#!/usr/bin/env python3
"""The automatic realign leaves large clusters alone; after a merge the smaller part is aligned to the larger.

Preferences > Realignment > "Do not auto-align a cluster of this many spikes or more" (64000;
here a few hundred).  A cluster of that size or more is not realigned by the automatic realign
after an edit.  When a merge gives one, the spikes of the smaller cluster(s) are aligned to the
mean waveform of the largest, whose spikes do not move.

The synthetic session (clusters 2 and 3, 300 spikes each, times jittered by +-2 samples), with 100
of cluster 3's spikes made cluster 4 (the same unit): 3 has 200 spikes, 4 has 100.
  MERGE  Group 3 + 4 (300 spikes) with the limit at 250:
    * no spike of the old cluster 3 (the larger) moves; spikes of the old cluster 4 do;
    * the realign log says 100 spikes are aligned to the mean of the 200 others;
    * the old cluster 4's spikes are better aligned than before (the spread of time - true time
      drops) and sit where the larger cluster's do (the same median offset, within a sample);
    * the waveforms on disk are a fresh cut at the new times.
  NEGATIVE CONTROLS  the limit off (0), and the limit above the merged size (1000): the whole
    merged cluster is realigned -- spikes of the old cluster 3 move -- and both give the same files.
  NO PART LEFT  after the merge with its part realign, Realign Spikes on the merged cluster is a
    realign of the whole cluster (its log has no part; spikes of the old cluster 3 move).
  UNDO  the merge and its part realign are one step: Undo, Save gives the session's files back.
  NOT A MERGE  half of cluster 2 cut off with a lasso (two clusters of 150): with the limit off
    both are realigned; with the limit at 100 neither is, no time changes, and the log names them.
  HIERARCHY  Merge Parents (the batch realign) on a session with a child layer, two parents of 200:
    with the limit at 300 the second parent's spikes are aligned to the first's, which do not
    move; with the limit off both move.
"""
import os
import re
import sys
import tempfile

import numpy as np
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import session as S            # noqa: E402
import run as R                # noqa: E402
import test_child_ids as T     # noqa: E402

fails = 0
NCH, NS = len(S.CHANS), S.NSAMP
NAMES = ("res.standard", "spk.standard", "fet.standard", "clu.standard")


def check(ok, what, extra=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what + (("\n        " + str(extra)) if (not ok and extra) else ""))
    fails += not ok


def build(d, name):
    sd = os.path.join(d, name)
    os.makedirs(sd)
    base, made = S.make_session(sd, "rat")
    clu = made["clu"].copy()
    clu[np.flatnonzero(clu == 3)[200:]] = 4
    with open(f"{base}.clu.standard.1", "wb") as fh:
        np.array([4], np.int32).tofile(fh)
        clu.astype(np.int32).tofile(fh)
    return sd, base, made, clu


def files(base):
    return {n: Path(f"{base}.{n}.1").read_bytes() for n in NAMES}


def run(klusters, base, sd, steps, limit, **prefs):
    rep = R.run(klusters, f"{base}.clu.standard.1", steps, sd, autoRealign=True, autoRenumber=False,
                realignVerbose=True, realignMode=0, autoRealignMaxClusterSize=limit, **prefs)
    bad = [r for r in rep.get("results", []) if "step" in r and not r.get("ok")]
    log = [ln for ln in rep.get("stderr", "").splitlines()
           if re.search(r"Realign of cluster|Part realign|\[realign\]|spikes in cluster", ln)]
    return rep.get("code") == 0 and not bad, log, rep


def spread(x):
    return float(np.sqrt(np.mean((x - np.median(x)) ** 2)))


def main():
    klusters = R.skip_without_binary()
    with tempfile.TemporaryDirectory() as d:
        # ── MERGE ────────────────────────────────────────────────────────
        print("MERGE: Group 3 + 4, the limit at 250")
        sd, base, made, clu = build(d, "merge")
        c3, c4 = clu == 3, clu == 4
        ok, log, rep = run(klusters, base, sd, [{"group": [3, 4]}, {"save": True}], 250)
        check(ok, "the merge and its automatic realign ran", rep.get("stderr", "")[-1200:])
        res = S.read_res(f"{base}.res.standard.1")
        moved = res != made["res"]
        check(not moved[c3].any() and moved[c4].sum() > 30 and not moved[clu == 2].any(),
              f"no spike of the old cluster 3 moves; {int(moved[c4].sum())} of the old cluster 4's 100 do",
              (int(moved[c3].sum()), int(moved[c4].sum())))
        check(any("Part realign: 100 spike(s) are aligned to the mean of the cluster's 200 other(s)" in ln for ln in log),
              "the realign log: 100 spikes aligned to the mean of the 200 others", log)
        off_in, off_out = (made["res"] - made["truth"])[c4], (res - made["truth"])[c4]
        off_big = (res - made["truth"])[c3]
        check(spread(off_out) < 0.7 * spread(off_in),
              f"the old cluster 4 is better aligned: spread of time - true time {spread(off_in):.2f} -> {spread(off_out):.2f}")
        check(abs(np.median(off_out) - np.median(off_big)) <= 1,
              f"... and sits where the larger cluster does (median offset {np.median(off_out):+.0f}, the larger's {np.median(off_big):+.0f})")
        check(np.array_equal(S.read_spk(f"{base}.spk.standard.1", NS, NCH), S.cut(made["fil"], res, S.CHANS, NS, S.PEAK)),
              "the waveforms on disk are a fresh cut at the new times")
        merged_id = int(S.read_clu(f"{base}.clu.standard.1")[np.flatnonzero(c3)[0]])

        # ── NEGATIVE CONTROLS ────────────────────────────────────────────
        whole = {}
        for limit in (0, 1000):
            sd, base, made, clu = build(d, f"whole{limit}")
            ok, log, rep = run(klusters, base, sd, [{"group": [3, 4]}, {"save": True}], limit)
            r = S.read_res(f"{base}.res.standard.1")
            check(ok and (r != made["res"])[clu == 3].sum() > 30 and not any("Part realign" in ln for ln in log),
                  f"NEGATIVE CONTROL, limit {limit or 'off'}: the whole merged cluster is realigned "
                  f"({int((r != made['res'])[clu == 3].sum())} spikes of the old cluster 3 move)", log)
            whole[limit] = files(base)
        check(whole[0] == whole[1000], "... the same files with the limit off and with it above the merged size")

        # ── NO PART LEFT ─────────────────────────────────────────────────
        sd, base, made, clu = build(d, "after")
        ok, log, rep = run(klusters, base, sd, [{"group": [3, 4]}, {"realign": merged_id}, {"save": True}], 250)
        r = S.read_res(f"{base}.res.standard.1")
        check(ok and sum("Part realign" in ln for ln in log) == 1 and sum("Realign of cluster" in ln for ln in log) == 2
              and (r != made["res"])[clu == 3].sum() > 30,
              "NO PART LEFT: Realign Spikes on the merged cluster afterwards realigns the whole cluster", log)

        # ── UNDO ─────────────────────────────────────────────────────────
        sd, base, made, clu = build(d, "undo")
        came = files(base)
        ok, log, rep = run(klusters, base, sd, [{"group": [3, 4]}, {"undoState": True}, {"undo": True}, {"save": True}], 250)
        st = next((r for r in rep.get("results", []) if "undoSteps" in r), {})
        check(ok and st.get("undoSteps") == 1 and files(base) == came,
              "UNDO: the merge and its part realign are one step; Undo, Save gives the session's files back",
              (st, [n for n in NAMES if files(base)[n] != came[n]]))

        # ── NOT A MERGE ──────────────────────────────────────────────────
        print("NOT A MERGE: half of cluster 2 cut off with a lasso")
        for limit in (0, 100):
            sd, base, made, clu = build(d, f"lasso{limit}")
            rows = np.flatnonzero(clu == 2)[:150].tolist()
            ok, log, rep = run(klusters, base, sd, [{"multiLasso": [rows]}, {"save": True}], limit)
            r = S.read_res(f"{base}.res.standard.1")
            n = int((r != made["res"]).sum())
            if limit == 0:
                check(ok and sum("Realign of cluster" in ln for ln in log) == 2 and n > 100,
                      f"the limit off: both clusters of 150 are realigned ({n} spikes move)", log)
            else:
                check(ok and not any("Realign of cluster" in ln for ln in log) and n == 0
                      and any("left as they are (100 spikes or more" in ln for ln in log),
                      "the limit at 100: neither is realigned, no time changes, and the log names them", log)

        # ── HIERARCHY ────────────────────────────────────────────────────
        print("HIERARCHY: Merge Parents 2 + 3 (200 spikes each), the batch realign")
        for limit in (300, 0):
            sd = os.path.join(d, f"hier{limit}")
            os.makedirs(sd)
            base, pclu, _ = T.build(sd)
            res0 = S.read_res(f"{base}.res.standard.1")
            ok, log, rep = run(klusters, base, sd, [{"hierarchy": {"mergeParents": [2, 3]}}, {"save": True}], limit)
            mv = S.read_res(f"{base}.res.standard.1") != res0
            a, b = int(mv[pclu == 2].sum()), int(mv[pclu == 3].sum())
            if limit:
                check(ok and a == 0 and b > 50 and any("Part realign: 200 spike(s)" in ln for ln in log),
                      f"the limit at 300: the second parent's spikes are aligned to the first's ({b} move), which do not move", (a, b, log))
            else:
                check(ok and a > 50 and b > 50 and not any("Part realign" in ln for ln in log),
                      f"the limit off: both parents' spikes move ({a}, {b})", (a, b, log))
    print(f"test_auto_realign_size_limit: {'PASS' if not fails else 'FAIL'} ({fails} failed)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
