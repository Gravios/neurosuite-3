#!/usr/bin/env python3
"""Add Residual Spikes' working stage becomes the target stage all at once, or not at all.

When the working stage `<target>_rw` is saved, its files take the target's names.  Until
2026-11-30 they were renamed one by one: a crash part way left the target with old and new row
files mixed, and a rename that failed was followed by the removal of every `_rw` file left --
the new rows with it.  Now each file is linked as the target's staged file and the set is
installed as one commit (the save's journal and rollback); the `_rw` files go only once it is in.

The session of test_residual_spikes (cluster 2 marked), untagged: the target is `rs`.

  - NEGATIVE CONTROL for what follows: added, then closed and saved -- the stage `rs` holds the
    rows (its .clu one row per spike of the working stage), no `_rw` file is left, nor a staged
    file, a rollback or a journal;
  - the same, with the target .clu's staged name taken (a directory with a file in it, so it can
    be neither removed nor written): the close says the stage was not saved; no file of `rs` was
    made (the ones linked before the failure were discarded); every `_rw` file is still there, its
    .clu with the added rows; no journal is left;
  - the same from File > Save, which reopens the target: the working stage opens instead.
"""
import glob
import os
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import session as S                       # noqa: E402
import run as R                           # noqa: E402
import test_mark_collisions as M          # noqa: E402
import test_residual_working_stage as W   # noqa: E402

check = M.check


def names(d, part):
    return sorted(f for f in os.listdir(d) if part in f)


def main():
    klusters = R.skip_without_binary()

    with tempfile.TemporaryDirectory() as d:
        base, ok = W.session(d, [2])
        check(ok, "cluster 2 marked and saved")
        n0 = S.read_clu(f"{base}.clu.standard.1").size
        rep = R.run(klusters, f"{base}.clu.standard.1", [W.ADD([2]), {"close": True}], d)
        r = next((x for x in rep.get("results", []) if "residualSpikes" in x.get("step", {})), {})
        rs = f"{base}.clu.standard.1.rs"
        leftovers = [f for f in os.listdir(d) if f.endswith((".saving", ".rollback", ".commit"))]
        check(rep.get("rc") == 0 and r.get("opened") is True and os.path.exists(rs) and S.read_clu(rs).size > n0
              and not names(d, "_rw") and not leftovers,
              "NEGATIVE CONTROL: added, closed and saved -- stage rs holds the rows; no _rw file, staged file, rollback or journal left",
              str({"rs": os.path.exists(rs), "rw": names(d, "_rw"), "left": leftovers}))

    with tempfile.TemporaryDirectory() as d:
        base, ok = W.session(d, [2])
        check(ok, "cluster 2 marked and saved")
        n0 = S.read_clu(f"{base}.clu.standard.1").size
        block = f"{base}.clu.standard.1.rs.saving"
        os.makedirs(os.path.join(block, "x"))
        rep = R.run(klusters, f"{base}.clu.standard.1", [W.ADD([2]), {"close": True}], d)
        c = next((x for x in rep.get("results", []) if "close" in x.get("step", {})), {})
        err = rep.get("stderr", "")
        rs_files = [f for f in os.listdir(d) if f.endswith(".1.rs") or ".1.rs." in f and not f.startswith(os.path.basename(block))]
        rw = names(d, ".rs_rw")
        rw_clu = f"{base}.clu.standard.1.rs_rw"
        leftovers = [f for f in os.listdir(d) if f.endswith((".saving", ".rollback", ".commit")) and f != os.path.basename(block)]
        check(rep.get("rc") == 0 and "was NOT saved" in err and "kept in stage \"rs_rw\"" in err,
              "the target's staged name taken: the close says the stage was not saved, and where the rows are",
              str({"close": c, "stderr": err[-600:]}))
        check(not rs_files and not leftovers, "... no file of rs was made (those linked before the failure discarded), no journal left",
              str({"rs": rs_files, "left": leftovers}))
        check(bool(rw) and os.path.exists(rw_clu) and S.read_clu(rw_clu).size > n0
              and any(".resadd." in f or ".res." in f for f in rw),
              "... every _rw file is still there, its .clu with the added rows", str(rw))
    # ── the same from File > Save: the working stage is what opens again ──
    with tempfile.TemporaryDirectory() as d:
        base, ok = W.session(d, [2])
        block = f"{base}.clu.standard.1.rs.saving"
        os.makedirs(os.path.join(block, "x"))
        rep = R.run(klusters, f"{base}.clu.standard.1", [W.ADD([2]), {"save": True}, {"wait": 3000}, {"dump": True}], d)
        dump = next((x for x in rep.get("results", []) if "dump" in x.get("step", {})), {}).get("dump", {})
        check(rep.get("rc") == 0 and "was NOT saved" in rep.get("stderr", "") and str(dump.get("clu", "")).endswith(".1.rs_rw")
              and not os.path.exists(f"{base}.clu.standard.1.rs"),
              "from File > Save: the same, and the working stage (not a stage rs it did not reach) is what opens again",
              str({"clu": dump.get("clu"), "stderr": rep.get("stderr", "")[-400:]}))
    print("FAILED" if M.fails else "PASSED", f"({M.fails} failure(s))" if M.fails else "")
    return 1 if M.fails else 0


if __name__ == "__main__":
    sys.exit(main())
