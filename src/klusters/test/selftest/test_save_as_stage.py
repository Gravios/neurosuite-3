#!/usr/bin/env python3
"""File > Save As Stage: the open stage, with the edits not yet saved, under another stage name.

Klusters copies every file of the open stage to the new name, saves to the open stage, closes, lets
the two sets of files exchange their stage names and opens the new stage.  So the new stage holds
the edits and the old one is what it was on disk.

The session of test_added_rows_stage (stage <name>.rs keeps only the rows it added: an index and a
delta per shared .res/.spk/.fet), which plain Save As refuses:

  - after an edit of the ids and a nudge of the added rows, Save As Stage "cur" leaves every file of
    stage rs byte for byte as it was, and the group's shared files too;
  - stage cur has a file for each of rs's, its .clu the edited ids, its .res the nudged times, and
    Klusters has it open;
  - NEGATIVE CONTROL: the same edits with File > Save change stage rs's files;
  - nothing is left beside them (no parked name, no merged working file);
  - NEGATIVE CONTROL: a name with a dot, the open stage's own name and the name of a stage that
    exists are refused, and write nothing; with "replace" the existing stage is replaced;
  - a clustering without a stage name is saved as a stage too, its own .clu unchanged;
  - a stage on the group's rows (none of its own) is saved under another name the same way.
"""
import glob
import os
import shutil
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
SHARED = ("res.standard.1", "spk.standard.1", "fet.standard.1")


def stage_files(d, stage):
    """{name without the stage: bytes} of the files that end in .1.<stage>."""
    tail = f".1.{stage}"
    return {f[:-len(tail)]: Path(d, f).read_bytes() for f in sorted(os.listdir(d)) if f.endswith(tail)}


def step(rep, key):
    return next((x for x in rep.get("results", []) if key in x.get("step", {})), {})


def main():
    klusters = R.skip_without_binary()
    with tempfile.TemporaryDirectory() as d:
        base, ok = W.session(d, [2])
        check(ok, "cluster 2 marked and saved")
        rep = R.run(klusters, f"{base}.clu.standard.1", [{"residualSpikes": {"clusters": [2], "apply": True}}], d)
        if not step(rep, "residualSpikes").get("written"):
            check(False, "its residual spikes added as the stage rs", str(step(rep, "residualSpikes").get("reason")))
            return 1
        cluf = f"{base}.clu.standard.1.rs"
        _, pos = S.read_addrows(S.addrows_path(base, 1, "rs"))
        clu0 = S.read_clu(cluf)
        res0 = S.read_res(S.stage_file(base, "res", "standard", 1, "rs"))
        check(S.keeps_added_rows(base, 1, "rs"), "stage rs keeps only the rows it added")

        # ── NEGATIVE CONTROL: the edits with File > Save, on a copy of the session ──
        d2 = os.path.join(d, "plain")
        shutil.copytree(d, d2, ignore=shutil.ignore_patterns("plain"))
        base2 = os.path.join(d2, os.path.basename(base))
        before2 = stage_files(d2, "rs")
        edits = [{"nudge": [4, 2]}, {"select": [3]}, {"moveToEnd": True}]       # cluster 4: the added rows
        rep = R.run(klusters, f"{base2}.clu.standard.1.rs", edits + [{"save": True}], d2)
        after2 = stage_files(d2, "rs")
        changed2 = sorted(n for n in before2 if before2[n] != after2.get(n))
        check(rep.get("rc") == 0 and any(n.endswith(".clu.standard") for n in changed2) and any(".resadd." in n for n in changed2),
              "NEGATIVE CONTROL: File > Save writes the edits (ids moved, added rows nudged) into stage rs", str(changed2))

        # ── Save As Stage ──
        before = stage_files(d, "rs")
        shared = {n: Path(f"{base}.{n}").read_bytes() for n in SHARED}
        rep = R.run(klusters, cluf, edits + [{"saveasstage": "cur"}, {"dump": True}], d)
        started = step(rep, "saveasstage")
        dump = step(rep, "dump")
        after = stage_files(d, "rs")
        cur = stage_files(d, "cur")
        check(rep.get("rc") == 0 and started.get("started") is True, "Save As Stage \"cur\" starts on a stage with rows of its own",
              str(started.get("reason")) + (rep.get("stderr", "") or "")[-300:])
        check(str(dump.get("dump", {}).get("clu", "")).endswith(".clu.standard.1.cur"), "Klusters has stage cur open afterwards",
              str(dump.get("dump", {}).get("clu")))
        check(after == before, "every file of stage rs is byte for byte as it was",
              str(sorted(n for n in set(before) | set(after) if before.get(n) != after.get(n))))
        check(all(Path(f"{base}.{n}").read_bytes() == shared[n] for n in SHARED), "... and so are the group's shared .res/.spk/.fet")
        check(set(cur) >= set(before), "stage cur has a file for each of rs's", str(sorted(set(before) - set(cur))))
        if os.path.exists(f"{base}.clu.standard.1.cur"):
            clu1 = S.read_clu(f"{base}.clu.standard.1.cur")
            res1 = S.read_res(S.stage_file(base, "res", "standard", 1, "cur"))
            new = np.asarray(pos)
            check(clu1.size == clu0.size and not np.array_equal(clu1, clu0) and np.array_equal(S.read_clu(cluf), clu0),
                  "its .clu holds the edited ids; rs's the ids it had")
            check(np.array_equal(res1[new], res0[new] + 2) and np.array_equal(S.read_res(S.stage_file(base, "res", "standard", 1, "rs")), res0),
                  "its added rows are nudged by 2 samples; rs's are where they were")
            check(S.keeps_added_rows(base, 1, "cur"), "stage cur keeps only its added rows, as rs does")
        left = sorted(os.path.basename(p) for pat in ("*-saving*", "*.merged", "*.saving") for p in glob.glob(os.path.join(d, pat)))
        check(not left, "no parked name and no merged working file is left", str(left))

        # ── refused ──
        listing = sorted(f for f in os.listdir(d) if os.path.isfile(os.path.join(d, f)))
        for name, word in (("a.b", "dot"), ("rs", "open stage"), ("cur", "exists")):
            rep = R.run(klusters, cluf, [{"select": [3]}, {"moveToEnd": True}, {"saveasstage": name}, {"wait": 300}], d)
            r = step(rep, "saveasstage")
            check(r.get("started") is False and word in str(r.get("reason", "")),
                  f"NEGATIVE CONTROL: the name \"{name}\" is refused ({word})", str(r.get("reason")))
        check(sorted(f for f in os.listdir(d) if os.path.isfile(os.path.join(d, f))) == listing and stage_files(d, "rs") == before
              and stage_files(d, "cur") == cur, "... and nothing is written")
        rep = R.run(klusters, cluf, [{"saveasstage": {"stage": "cur", "replace": True}}, {"dump": True}], d)
        cur2 = stage_files(d, "cur")
        check(step(rep, "saveasstage").get("started") is True and stage_files(d, "rs") == before
              and cur2.get(f"{os.path.basename(base)}.clu.standard") == before.get(f"{os.path.basename(base)}.clu.standard"),
              "with \"replace\" the existing stage cur is replaced (here by rs without an edit)",
              str(rep.get("rc")) + str(step(rep, "saveasstage")) + str(sorted(n for n in before if before[n] != cur2.get(n))) + (rep.get("stderr", "") or "")[-600:])

        # ── a clustering without a stage name ──
        plain = f"{base}.clu.standard.1"
        ids0 = Path(plain).read_bytes()
        rep = R.run(klusters, plain, [{"select": [3]}, {"moveToEnd": True}, {"saveasstage": "first"}, {"dump": True}], d)
        dump = step(rep, "dump")
        made = f"{plain}.first"
        check(step(rep, "saveasstage").get("started") is True and os.path.exists(made) and Path(plain).read_bytes() == ids0
              and Path(made).read_bytes() != ids0 and str(dump.get("dump", {}).get("clu", "")).endswith(".first"),
              "a clustering without a stage name is saved as stage first; its own .clu is unchanged",
              str(step(rep, "saveasstage").get("reason")) + str(dump.get("dump", {}).get("clu")))

        # ── a stage on the group's rows (no rows of its own) ──
        first = stage_files(d, "first")
        moved = int(S.read_clu(made).min())                       # a cluster that is not the last one
        rep = R.run(klusters, made, [{"select": [moved]}, {"moveToEnd": True}, {"saveasstage": "second"}, {"dump": True}], d)
        dump = step(rep, "dump")
        second = stage_files(d, "second")
        key = f"{os.path.basename(base)}.clu.standard"
        check(step(rep, "saveasstage").get("started") is True and stage_files(d, "first") == first and set(second) >= set(first)
              and second.get(key) != first.get(key) and str(dump.get("dump", {}).get("clu", "")).endswith(".second"),
              "a stage on the group's rows: stage second has the edit and every file first has; first is as it was",
              str(step(rep, "saveasstage").get("reason")) + str(sorted(set(first) - set(second))) + str(rep.get("rc")))
    print("FAILED" if M.fails else "PASSED", f"({M.fails} failure(s))" if M.fails else "")
    return 1 if M.fails else 0


if __name__ == "__main__":
    sys.exit(main())
