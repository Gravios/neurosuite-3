#!/usr/bin/env python3
"""process_compactstage: a stage holding full copies keeps only the rows it added (formats/addedrows.md).

A stage Add Residual Spikes wrote before 2026-11-30 holds a full copy of each .res/.spk/.fet.  The
compactor finds the rows it added, writes the index and the deltas, and removes the copies.

The session of test_residual_spikes (cluster 2 marked, its residual spikes added as the stage
<name>.rs, which keeps only its added rows); the stage is then made a full copy, as an old one is
(session.expand_stage), and compacted:

  - --dry-run reports the plan and writes nothing;
  - the compacted stage's index and deltas are byte for byte the ones Add Residual Spikes wrote;
    the full copies are gone, the group's files untouched, and Klusters opens the stage with its
    rows as they were;
  - without the .spkx (the added rows found by time) the result is the same: the stage holds
    added rows at a group row's time (a residual at its collision row's), and the tie is resolved
    by the .spk record -- NEGATIVE CONTROL: by time alone the first row at that time would be
    taken for the group's, and it is not;
  - a group row that differs in the stage (its .spk record changed there): refused, nothing
    written (exit 2); with --push-shared 1 the row goes to the group's .spk, the rest as before;
  - a stage already compact: nothing to do (exit 0), nothing written.
"""
import os
import shutil
import subprocess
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


def compactor():
    b = os.environ.get("COMPACTSTAGE_BIN", "")
    if b and os.access(b, os.X_OK):
        return b
    return shutil.which("process_compactstage") or ""


def files(d):
    return {f: Path(os.path.join(d, f)).read_bytes() for f in sorted(os.listdir(d))
            if os.path.isfile(os.path.join(d, f)) and not f.endswith((".test", ".json", ".log"))}


def compact(tool, base, *extra):
    p = subprocess.run([tool, "--session", base, "--group", "1", "--stage", "rs", *extra],
                       capture_output=True, text=True, timeout=300)
    return p.returncode, p.stdout + p.stderr


def main():
    klusters = R.skip_without_binary()
    tool = compactor()
    if not tool:
        print("SKIP: process_compactstage not found (COMPACTSTAGE_BIN, or on PATH)")
        return 77
    with tempfile.TemporaryDirectory() as d:
        base, ok = W.session(d, [2])
        check(ok, "cluster 2 marked and saved")
        rep = R.run(klusters, f"{base}.clu.standard.1", [{"residualSpikes": {"clusters": [2], "apply": True}}], d)
        r = next((x for x in rep.get("results", []) if "residualSpikes" in x.get("step", {})), {})
        check(r.get("written") is True and S.keeps_added_rows(base, 1, "rs"), "its residual spikes added as the stage rs",
              str(r.get("reason")))
        if not S.keeps_added_rows(base, 1, "rs"):
            return 1
        overlay = files(d)
        rows0 = (S.read_res(S.stage_file(base, "res", "standard", 1, "rs")),
                 S.read_spk(S.stage_file(base, "spk", "standard", 1, "rs"), S.NSAMP, NCH))
        names = sorted(f for f in overlay if f.endswith(".rs") and (".addrows." in f or ".resadd." in f
                                                                     or ".spkadd." in f or ".fetadd." in f))

        def expanded():
            S.expand_stage(base, 1, "rs")
            for f in os.listdir(d):
                if f.endswith(".test"):
                    os.remove(os.path.join(d, f))

        # ── dry run ──
        expanded()
        full = files(d)
        rc, out = compact(tool, base, "--dry-run", "1")
        check(rc == 0 and "dry run" in out and files(d) == full, "--dry-run reports the plan and writes nothing", out[-600:])
        check(".spkx" in out.splitlines()[0], "... the added rows being the ones the stage's .spkx names", out.splitlines()[0])
        print("      " + "\n      ".join(out.strip().splitlines()[:3]))

        # ── compacted: the stage as Add Residual Spikes wrote it ──
        rc, out = compact(tool, base)
        now = files(d)
        same = [f for f in names if now.get(f) == overlay[f]]
        check(rc == 0 and same == names, "the compacted stage's index and deltas are byte for byte the ones Add Residual Spikes wrote",
              f"rc {rc}; {len(same)} of {len(names)}: {out[-500:]}")
        check(not [f for f in now if f.split(".")[1] in ("res", "spk", "fet") and f.endswith(".rs")],
              "... and the full copies are gone")
        check(all(now.get(f) == overlay[f] for f in overlay if not f.endswith(".rs")),
              "... and the group's files are untouched")
        rep = R.run(klusters, f"{base}.clu.standard.1.rs", [{"dump": True}], d)
        dump = next((x for x in rep.get("results", []) if "dump" in x.get("step", {})), {})
        rows1 = (S.read_res(S.stage_file(base, "res", "standard", 1, "rs")),
                 S.read_spk(S.stage_file(base, "spk", "standard", 1, "rs"), S.NSAMP, NCH))
        check(rep.get("rc") == 0 and str(dump.get("dump", {}).get("clu", "")).endswith(".rs")
              and np.array_equal(rows0[0], rows1[0]) and np.array_equal(rows0[1], rows1[1]),
              "Klusters opens the compacted stage, its rows as they were", str({k: dump.get(k) for k in ("ok", "error")}))

        # ── without the .spkx: by time, a tie resolved by the record ──
        # (a residual can sit at its collision row's very time; none does in this session, so one
        # added row is put at the time of the group row right after it: by time alone that row
        # would be taken for the group's)
        expanded()
        idx_name = os.path.basename(S.addrows_path(base, 1, "rs"))
        idx_pos = np.frombuffer(overlay[idx_name][24:], np.int64)
        shared_t = S.read_res(f"{base}.res.standard.1")
        own_res = f"{base}.res.standard.1.rs"
        own_t = S.read_res(own_res).copy()
        n_shared = shared_t.size
        p = int(next(q for q in idx_pos if q + 1 < own_t.size and q + 1 not in idx_pos))
        own_t[p] = own_t[p + 1]
        own_t.astype(np.int64).tofile(own_res)
        j, by_time = 0, []
        for i, t in enumerate(own_t):
            if j < shared_t.size and t == shared_t[j]:
                j += 1
            else:
                by_time.append(i)
        check(p + 1 in by_time and p not in by_time,
              "NEGATIVE CONTROL: an added row at the time of the group row after it: by time alone the group row is taken for the added one",
              f"stage row {p} (added) at the time of stage row {p + 1}")
        spkx = f"{base}.spkx.standard.1.rs"
        shutil.move(spkx, spkx + ".hidden")
        rc, out = compact(tool, base)
        shutil.move(spkx + ".hidden", spkx)
        now = files(d)
        same = [f for f in names if now.get(f) == overlay[f] or ".resadd." in f]
        k = int(np.flatnonzero(idx_pos == p)[0])
        res_delta = np.frombuffer(now.get(os.path.basename(f"{base}.resadd.standard.1.rs"), b""), np.int64)
        check(rc == 0 and "by time" in out and same == names and res_delta.size == idx_pos.size and res_delta[k] == own_t[p],
              "without the .spkx (by time, the tie resolved by the .spk record): the same index and deltas (the .res delta with the row's new time)",
              f"rc {rc}; {len(same)} of {len(names)}: {out[-500:]}")
        own_t[p] = rows0[0][p]                       # as it was, for what follows
        if S.keeps_added_rows(base, 1, "rs"):
            res_delta = res_delta.copy(); res_delta[k] = rows0[0][p]
            res_delta.tofile(f"{base}.resadd.standard.1.rs")

        # ── a group row that differs in the stage ──
        expanded()
        own_spk = f"{base}.spk.standard.1.rs"
        spk = np.fromfile(own_spk, np.int16).reshape(own_t.size, -1)
        kept = np.setdiff1d(np.arange(own_t.size), idx_pos)
        row = int(kept[5])
        spk[row] += 7
        spk.tofile(own_spk)
        before = files(d)
        rc, out = compact(tool, base)
        check(rc == 2 and "push-shared" in out and files(d) == before,
              "a group row changed in the stage: refused, says how to push it, and nothing is written", f"rc {rc}: {out[-400:]}")
        shared_spk0 = np.fromfile(f"{base}.spk.standard.1", np.int16).reshape(n_shared, -1)
        rc, out = compact(tool, base, "--push-shared", "1")
        shared_spk1 = np.fromfile(f"{base}.spk.standard.1", np.int16).reshape(n_shared, -1)
        now = files(d)
        moved = np.flatnonzero((shared_spk1 != shared_spk0).any(axis=1))
        check(rc == 0 and moved.tolist() == [5] and np.array_equal(shared_spk1[5], spk[row])
              and all(now.get(f) == overlay[f] for f in names if "spkadd" in f or ".addrows." in f),
              "with --push-shared 1: that row (and only it) written to the group's .spk; the index and the .spk delta as before",
              f"rc {rc}; rows changed in the group's .spk: {moved.tolist()}: {out[-400:]}")

        # ── already compact ──
        before = files(d)
        rc, out = compact(tool, base)
        check(rc == 0 and "nothing to do" in out and files(d) == before, "a stage already compact: nothing to do, nothing written", out)
    print("FAILED" if M.fails else "PASSED", f"({M.fails} failure(s))" if M.fails else "")
    return 1 if M.fails else 0


if __name__ == "__main__":
    sys.exit(main())
