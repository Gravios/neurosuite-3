#!/usr/bin/env python3
"""A stage that keeps only the rows it added (formats/addedrows.md), as Klusters reads and saves it.

Add Residual Spikes writes, for the rows it adds, an index <base>.addrows.<g>.<stage> and per
shared .res/.spk/.fet a delta of those rows; the rows the stage shares with the group stay in the
group's files.  Klusters opens such a stage on the shared files with the added rows merged in, and
Save writes each change where its rows live.

The session of test_residual_spikes (cluster 2 marked; its residual spikes of unit 3 added as
cluster 4 in the stage <name>.rs):

  - the stage holds no full copy of a .res/.spk/.fet: its delta files are the added rows' bytes,
    a fraction of the group's;
  - a save that changes no row (a cluster moved to the end of the palette) rewrites neither the
    group's files (same inode, same bytes) nor the deltas;
  - a nudge of cluster 4 (added rows) changes only the deltas; a nudge of cluster 3 (the group's
    rows) changes only the group's files (NEGATIVE CONTROL for each: the other is untouched);
  - no merged working file (<shared>.<stage>.merged) is left once Klusters closes;
  - Save As and a super-sampled space are refused there, and write nothing;
  - NEGATIVE CONTROL: an index whose shared row count is not the group's is not read: the stage
    then does not open, and nothing is written.
"""
import glob
import os
import struct
import sys
import tempfile

import numpy as np
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import session as S                       # noqa: E402
import run as R                           # noqa: E402
import test_mark_collisions as M          # noqa: E402
import test_residual_working_stage as W   # noqa: E402

check = M.check
NCH = len(S.CHANS)

SHARED = ("res.standard.1", "spk.standard.1", "fet.standard.1")
DELTAS = ("resadd.standard.1.rs", "spkadd.standard.1.rs", "fetadd.standard.1.rs")


def state(base, names):
    """(inode, bytes) of each file, by name."""
    out = {}
    for n in names:
        p = f"{base}.{n}"
        out[n] = (os.stat(p).st_ino, Path(p).read_bytes()) if os.path.exists(p) else None
    return out


def leftovers(d):
    return sorted(os.path.basename(p) for p in glob.glob(os.path.join(d, "*.merged")))


def main():
    klusters = R.skip_without_binary()
    with tempfile.TemporaryDirectory() as d:
        base, ok = W.session(d, [2])
        check(ok, "cluster 2 marked and saved")
        rep = R.run(klusters, f"{base}.clu.standard.1", [{"residualSpikes": {"clusters": [2], "apply": True}}], d)
        r = next((x for x in rep.get("results", []) if "residualSpikes" in x.get("step", {})), {})
        check(r.get("written") is True, "its residual spikes added as the stage rs", str(r.get("reason")))
        if not r.get("written"):
            return 1
        cluf = f"{base}.clu.standard.1.rs"
        n_shared, pos = S.read_addrows(S.addrows_path(base, 1, "rs"))
        clu = S.read_clu(cluf)
        new = np.flatnonzero(clu == 4)

        # ── the stage's files ──
        full = [f for f in os.listdir(d) if f.endswith(".rs") and f.split(".")[1] in ("res", "spk", "fet")]
        sizes = {n: os.path.getsize(f"{base}.{n}") for n in SHARED + DELTAS}
        check(not full and np.array_equal(pos, new) and n_shared + len(pos) == clu.size
              and all(os.path.exists(f"{base}.{n}") for n in DELTAS),
              "the stage keeps an index of its added rows and a delta per file, no full copy",
              str({"full": full, "added": len(pos), "nShared": n_shared, "rows": clu.size}))
        spk_rec = S.NSAMP * NCH * 2
        check(sizes[DELTAS[1]] == len(pos) * spk_rec and sizes[DELTAS[0]] == len(pos) * 8,
              "... each delta is the added rows' bytes",
              f"{sizes[DELTAS[1]]} B of {sizes[SHARED[1]]} B for the .spk")
        check(leftovers(d) == [], "no merged working file is left once Klusters closes", str(leftovers(d)))

        # ── a save that changes no row ──
        before = state(base, SHARED + DELTAS)
        rep = R.run(klusters, cluf, [{"select": [3]}, {"moveToEnd": True}, {"save": True}], d)
        after = state(base, SHARED + DELTAS)
        changed = S.read_clu(cluf)
        check(rep.get("rc") == 0 and not np.array_equal(changed, clu) and after == before,
              "a save that changes no row (cluster 3 moved to the end) rewrites neither the group's files nor the deltas",
              str([n for n in before if before[n] != after[n]]))
        check(leftovers(d) == [], "... and leaves no merged file", str(leftovers(d)))

        # ── a nudge of the added rows: the deltas ──
        moved4 = int(changed[new[0]])
        before = state(base, SHARED + DELTAS)
        res_before = S.read_res(S.stage_file(base, "res", "standard", 1, "rs"))
        rep = R.run(klusters, cluf, [{"nudge": [moved4, 2]}, {"save": True}], d)
        after = state(base, SHARED + DELTAS)
        res_after = S.read_res(S.stage_file(base, "res", "standard", 1, "rs"))
        check(rep.get("rc") == 0 and np.array_equal(res_after[new], res_before[new] + 2)
              and all(after[n][1] != before[n][1] for n in DELTAS[:2]),
              f"a nudge of cluster {moved4} (the added rows) is written to the deltas",
              str([n for n in before if before[n] != after[n]]))
        check(all(after[n] == before[n] for n in SHARED),
              "NEGATIVE CONTROL: ... and the group's files are untouched (same inode, same bytes)")

        # ── a nudge of the group's rows: the shared files ──
        c = int(np.bincount(S.read_clu(cluf)[np.setdiff1d(np.arange(clu.size), pos)]).argmax())
        rows_c = np.flatnonzero(S.read_clu(cluf) == c)
        before = state(base, SHARED + DELTAS)
        shared_res0 = S.read_res(f"{base}.res.standard.1")
        stage_res0 = S.read_res(S.stage_file(base, "res", "standard", 1, "rs"))
        rep = R.run(klusters, cluf, [{"nudge": [c, 1]}, {"save": True}], d)
        after = state(base, SHARED + DELTAS)
        shared_res1 = S.read_res(f"{base}.res.standard.1")
        stage_res1 = S.read_res(S.stage_file(base, "res", "standard", 1, "rs"))
        kept = np.setdiff1d(np.arange(clu.size), pos)
        moved = np.flatnonzero(stage_res1 != stage_res0)
        # (a nudge stops a spike at its neighbour -- test_realign_res_order -- so not every row moves)
        check(rep.get("rc") == 0 and moved.size > 0 and set(moved.tolist()) <= set(rows_c.tolist())
              and np.array_equal(shared_res1, stage_res1[kept]) and int((shared_res1 != shared_res0).sum()) == moved.size,
              f"a nudge of cluster {c} (the group's rows) is written to the group's .res, its rows only",
              f"{moved.size} of {rows_c.size} moved; {int((shared_res1 != shared_res0).sum())} in the group's .res")
        check(all(after[n] == before[n] for n in DELTAS),
              "NEGATIVE CONTROL: ... and the deltas are untouched")
        check(S.keeps_added_rows(base, 1, "rs") and not [f for f in os.listdir(d) if f in
              (f"{os.path.basename(base)}.{t}.standard.1.rs" for t in ("res", "spk", "fet"))] and leftovers(d) == [],
              "the stage still keeps only its added rows; no merged file is left")

        # ── refused there ──
        before = state(base, SHARED + DELTAS)
        listing = sorted(os.listdir(d))
        other = f"{base}.clu.standard.1.copy"
        rep = R.run(klusters, cluf, [{"saveas": other}, {"wait": 500}], d)
        check(not os.path.exists(other) and "Save As cannot carry" in rep.get("stderr", "") + str(rep.get("results")),
              "Save As is refused (the stage's rows are not the group's), and says why",
              (rep.get("stderr", "") or "")[-400:])
        rep = R.run(klusters, cluf, [{"supersample": 2}], d)
        ss = (rep.get("results") or [{}])[0]
        check(ss.get("ok") is False and "own" in str(ss.get("error", "")).lower(),
              "a super-sampled space is refused there", str(ss.get("error")))
        check(state(base, SHARED + DELTAS) == before and sorted(os.listdir(d)) == listing,
              "... and neither writes a file", str(sorted(set(os.listdir(d)) ^ set(listing))))

        # ── NEGATIVE CONTROL: an index of another shared row count ──
        idx = S.addrows_path(base, 1, "rs")
        good = Path(idx).read_bytes()
        bad = bytearray(good)
        struct.pack_into("<q", bad, 8, n_shared + 1)
        Path(idx).write_bytes(bytes(bad))
        before = state(base, SHARED + DELTAS)
        rep = R.run(klusters, cluf, [{"dump": True}], d)
        dump = next((x for x in rep.get("results", []) if "dump" in x.get("step", {})), {})
        check(not dump.get("ok") or not str(dump.get("dump", {}).get("clu", "")).endswith(".rs"),
              "NEGATIVE CONTROL: an index whose shared row count is not the group's: the stage does not open",
              str({k: dump.get(k) for k in ("ok", "error")}) + (rep.get("stderr", "") or "")[-300:])
        check(state(base, SHARED + DELTAS) == before and leftovers(d) == [], "... and nothing is written")
        Path(idx).write_bytes(good)
    print("FAILED" if M.fails else "PASSED", f"({M.fails} failure(s))" if M.fails else "")
    return 1 if M.fails else 0


if __name__ == "__main__":
    sys.exit(main())
