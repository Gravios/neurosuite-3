#!/usr/bin/env python3
"""Template Pursuit: a spike the detector missed is the template of a search for more like it.

Shift+right-click in the trace view (trace.templatePursuit) on a spike no row holds: the
recording's window there is the template, every peak of its sign on its peak channel deep enough
is compared with it on all the group's channels, the template becomes the median of the matches,
and again.  The matches that are no row become the rows of ONE new cluster, in a working stage;
the group's files are backed up first, Save puts the rows into the session's own files, and a
close without saving drops them.

The session of session.make_session (units 2 and 3, 400 spikes each), with 120 of unit 2's rows
and 60 of unit 3's taken out of every row file: their spikes are still in the recording, and no
row holds them.

  - seeded 3 samples off one of unit 2's missing spikes: the seed is put on its peak; at least
    90 % of unit 2's missing spikes are found (within 3 samples) and at least 95 % of what is found
    is one of them; the matches that are rows are unit 2's (at least 90 % of its 280), hardly any
    of unit 3's;
  - NEGATIVE CONTROL, specificity: seeded on one of unit 3's missing spikes, unit 3's are found
    and none of unit 2's;
  - NEGATIVE CONTROL, no spike: a click on noise alone is refused (nothing under it);
  - a noisier recording (noise SD 45 added): compared on all the group's channels at 0.9 from the
    first round, only the spike clicked matches (NEGATIVE CONTROL: what a real session showed);
    on the template's channels (channel 3, where the unit is small, left out) and at 0.75 in the
    first round, a quarter or more of the missing spikes are found, nothing else, with the unit's
    rows among the matches;
  - collisions: a unit-2 spike put 10 samples after a detected unit-3 spike, and pairs of them 10
    samples apart in the noise: none is added (counted as left out), the lone missing spikes all
    still are; NEGATIVE CONTROL: with the rule off (collision 0) they are;
  - a real Shift+right press in a trace view opens Template Pursuit's dialog; NEGATIVE CONTROL: a
    Shift+left press there does not; one on a missing spike, accepted and answered Yes, adds the
    spikes and Klusters goes on (the reopen closes the view the click came from);
  - applied: one new cluster (4) holds exactly the spikes found, at their times; the group's files
    are backed up first (klusters-backup/), byte for byte;
  - saved: the rows are in the session's own files -- the .res holds the old times and the new
    ones, the .spk and .fet the old rows unchanged in order with the new ones among them (their
    time column the new times), the .clu cluster 4 at the new rows and the old labels elsewhere;
    another stage's .clu (alt) gets the new rows as 1 (unsorted) and its .eap no class; the .pca
    is untouched; no working stage is left; reopened, cluster 4 is there;
  - searched again after the save, nothing is to add: the spikes found are rows of cluster 4;
  - NEGATIVE CONTROL: the files put back from the backup, added and closed without saving (No):
    every file is as it was.
"""
import hashlib
import os
import sys
import tempfile
from pathlib import Path

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import session as S                       # noqa: E402
import run as R                           # noqa: E402

FAILED = []


def check(ok, what, extra=""):
    print(("  ok:   " if ok else "  FAIL: ") + what + ("" if ok or not extra else "\n        " + extra))
    if not ok:
        FAILED.append(what)


def build(d):
    """The session with rows taken out; returns base, the missing truths per unit, the kept truths per unit."""
    base, m = S.make_session(d, "s", n_per_unit=400)
    res, clu, truth, spk, fet = m["res"], m["clu"], m["truth"], m["spk"], m["fet"]
    rng = np.random.default_rng(5)
    drop = np.zeros(len(res), bool)
    for c, k in ((2, 120), (3, 60)):
        rows = np.flatnonzero(clu == c)
        drop[rng.choice(rows[2:-2], k, replace=False)] = True
    keep = ~drop
    res[keep].tofile(f"{base}.res.standard.1")
    with open(f"{base}.clu.standard.1", "wb") as fh:
        np.array([int(clu[keep].max()) + 1], np.int32).tofile(fh)
        clu[keep].astype(np.int32).tofile(fh)
    spk.reshape(len(res), -1)[keep].tofile(f"{base}.spk.standard.1")
    with open(f"{base}.fet.standard.1", "wb") as fh:
        np.array([fet.shape[1]], np.int32).tofile(fh)
        fet[keep].tofile(fh)
    missing = {c: np.sort(truth[drop & (clu == c)]) for c in (2, 3)}
    kept = {c: np.sort(truth[keep & (clu == c)]) for c in (2, 3)}
    return base, missing, kept, np.sort(truth)


def near(a, b, tol=3):
    """For each of a: is one of b within tol samples."""
    if len(b) == 0:
        return np.zeros(len(a), bool)
    k = np.clip(np.searchsorted(b, a), 1, len(b) - 1) if len(b) > 1 else np.zeros(len(a), int)
    return np.minimum(np.abs(b[k] - a), np.abs(b[np.maximum(k - 1, 0)] - a)) <= tol


def step(rep, key):
    return next((x for x in rep.get("results", []) if key in x.get("step", {})), {})


def hashes(d):
    return {f: hashlib.sha1(Path(os.path.join(d, f)).read_bytes()).hexdigest() for f in sorted(os.listdir(d))
            if f.startswith("s.") and ".cur." not in f and ".cli." not in f and "autosave" not in f}


def main():
    klusters = R.skip_without_binary()
    with tempfile.TemporaryDirectory() as d:
        base, missing, kept, allt = build(d)
        clu = f"{base}.clu.standard.1"
        seed2, seed3 = int(missing[2][10]), int(missing[3][10])
        # a stretch of noise: no spike within 200 samples
        gaps = np.flatnonzero(np.diff(allt) > 600)
        quiet = int(allt[gaps[3]] + 300)
        rep = R.run(klusters, clu, [{"templatePursuit": {"time": seed2 + 3}},
                                    {"templatePursuit": {"time": seed3 - 3}},
                                    {"templatePursuit": {"time": quiet}}], d)
        res = [x for x in rep.get("results", []) if "templatePursuit" in x.get("step", {})]
        check(rep.get("rc") in (0, 1) and len(res) == 3, "the three searches ran", rep.get("stderr", "")[-800:])
        if len(res) != 3:
            return 1
        a, b, q = res
        t = np.array(a.get("times", []), np.int64)
        check(a.get("ok") is True and abs(a.get("seed", 0) - seed2) <= 1,
              "unit 2: the seed is put on its peak (3 samples from the click)",
              str({k: a.get(k) for k in ("ok", "reason", "seed", "channel", "sign")}) + f" truth {seed2}")
        recall = near(missing[2], t).mean() if len(t) else 0.0
        precision = near(t, missing[2]).mean() if len(t) else 0.0
        check(recall >= 0.9, f"unit 2: {recall:.1%} of its {len(missing[2])} missing spikes found (>= 90 %)",
              str({k: a.get(k) for k in ("rounds", "candidates", "matches", "rows", "added", "templateDrift")}))
        check(precision >= 0.95, f"unit 2: {precision:.1%} of the {len(t)} found are its missing spikes (>= 95 %)")
        rows = a.get("rowsByCluster", {})
        check(rows.get("2", 0) >= 0.9 * len(kept[2]) and rows.get("3", 0) <= 0.05 * len(kept[3]),
              "unit 2: the matches that are rows are its own", str(rows))
        t3 = np.array(b.get("times", []), np.int64)
        check(b.get("ok") is True and len(t3) and near(missing[3], t3).mean() >= 0.9 and not near(t3, missing[2]).any(),
              "NEGATIVE CONTROL, specificity: seeded on unit 3, its missing spikes are found and none of unit 2's",
              str({k: b.get(k) for k in ("ok", "reason", "added", "rowsByCluster")})
              + f" recall {near(missing[3], t3).mean() if len(t3) else 0:.2f}, unit-2 hits {int(near(t3, missing[2]).sum()) if len(t3) else 0}")
        check(q.get("ok") is False and "No spike under the click" in q.get("reason", "") and not q.get("times"),
              "NEGATIVE CONTROL, no spike: a click on noise is refused", str({k: q.get(k) for k in ("ok", "reason")}))

        # ── the click: Shift+right in a trace view asks for the search; Shift+left does not ──
        rep = R.run(klusters, clu, [{"guiState": {"newDisplay": "traces"}},
                                    {"tracePress": {"at": [0.5, 0.5], "shift": True}},
                                    {"tracePress": {"at": [0.5, 0.5], "button": "left", "shift": True}}], d)
        presses = [x for x in rep.get("results", []) if "tracePress" in x.get("step", {})]
        asked = [any(str(t).startswith("Template Pursuit") for t in x.get("dialogs", [])) for x in presses]
        check(asked == [True, False],
              "Shift+right-click in the trace view opens Template Pursuit; NEGATIVE CONTROL: Shift+left-click does not",
              str([x.get("dialogs") or x.get("error") for x in presses]) + rep.get("stderr", "")[-300:])

        # ── another stage reading the group's rows: a .clu and a .eap of its own ──
        n0 = len(np.fromfile(f"{base}.res.standard.1", np.int64))
        Path(f"{base}.clu.standard.1.alt").write_bytes(Path(clu).read_bytes())
        T = 3
        eap = np.full((n0, T), -128, np.int8)
        eap[::7, 0] = 0
        with open(f"{base}.eap.standard.1.alt", "wb") as fh:
            fh.write(b"EAP\x01" + np.array([n0, T, 1, 0], np.uint32).tobytes() + bytes(12))
            fh.write(eap.tobytes())
        old = {k: Path(f"{base}.{k}").read_bytes() for k in
               ("res.standard.1", "spk.standard.1", "fet.standard.1", "clu.standard.1", "pca.standard.1",
                "clu.standard.1.alt", "eap.standard.1.alt")}
        before = hashes(d)

        # ── applied and saved: the rows go into the session's own files, backed up first ──
        rep = R.run(klusters, clu, [{"templatePursuit": {"time": seed2 + 3, "apply": True}},
                                    {"dump": True, "cluster": 4}, {"save": True}, {"dump": True, "cluster": 4},
                                    {"close": True}], d)
        p = step(rep, "templatePursuit")
        dumps = [x.get("dump", {}) for x in rep.get("results", []) if "dump" in x.get("step", {})]
        w = p.get("working", {})
        check(p.get("applied") is True and p.get("newCluster") == 4 and w.get("fold") is True
              and w.get("work") == "tp_rw" and w.get("target") == "",
              "applied: cluster 4 made, in the working stage tp_rw, to be saved into the session's own files",
              str({k: p.get(k) for k in ("applied", "newCluster", "summary", "reason", "working")}))
        found = np.sort(np.array(p.get("times", []), np.int64))
        got = np.sort(np.array(dumps[0].get("cluster", {}).get("times", []) if dumps else [], np.int64))
        check(len(found) > 0 and np.array_equal(got, found), "cluster 4 holds exactly the spikes found, at their times",
              f"{len(got)} rows vs {len(found)} found")
        bdir = w.get("backup", "")
        saved = {f: Path(bdir, f).read_bytes() for f in os.listdir(bdir)} if bdir and os.path.isdir(bdir) else {}
        check(all(saved.get(os.path.basename(f"{base}.{k}")) == v for k, v in old.items() if not k.startswith("pca")),
              "the backup holds the group's files as they were, byte for byte", f"{bdir}: {sorted(saved)}")

        n1 = n0 + len(found)
        res = np.fromfile(f"{base}.res.standard.1", np.int64)
        check(len(res) == n1 and np.array_equal(np.sort(res), np.sort(np.concatenate(
              [np.frombuffer(old["res.standard.1"], np.int64), found]))),
              f"saved: the .res holds the {n0} old times and the {len(found)} new ones", f"{len(res)} rows")
        # the new rows: where the .clu says 4
        cl = np.fromfile(clu, np.int32)[1:]
        is_new = cl == 4
        check(len(cl) == n1 and is_new.sum() == len(found) and np.array_equal(np.sort(res[is_new]), found)
              and np.array_equal(cl[~is_new], np.frombuffer(old["clu.standard.1"], np.int32)[1:]),
              "saved: the .clu has cluster 4 at the new rows and the old labels elsewhere")
        rec = len(old["spk.standard.1"]) // n0
        spk1 = np.frombuffer(Path(f"{base}.spk.standard.1").read_bytes(), np.uint8).reshape(-1, rec)
        check(len(spk1) == n1 and spk1[~is_new].tobytes() == old["spk.standard.1"],
              "saved: the .spk holds the old rows unchanged and in order, the new ones among them")
        fb = Path(f"{base}.fet.standard.1").read_bytes()
        nd = int(np.frombuffer(fb[:4], np.int32)[0])
        fet1 = np.frombuffer(fb[4:], np.int64).reshape(-1, nd)
        fet0 = np.frombuffer(old["fet.standard.1"][4:], np.int64).reshape(-1, nd)
        check(len(fet1) == n1 and np.array_equal(fet1[~is_new], fet0) and np.array_equal(fet1[is_new, -1], res[is_new]),
              "saved: the .fet holds the old rows unchanged, the new ones with their times")
        alt = np.fromfile(f"{base}.clu.standard.1.alt", np.int32)[1:]
        check(len(alt) == n1 and (alt[is_new] == 1).all() and np.array_equal(alt[~is_new], np.frombuffer(old["clu.standard.1.alt"], np.int32)[1:]),
              "saved: another stage's .clu gets the new rows as 1 (unsorted)")
        eb = Path(f"{base}.eap.standard.1.alt").read_bytes()
        e1 = np.frombuffer(eb[32:], np.int8).reshape(-1, T)
        check(int(np.frombuffer(eb[4:8], np.uint32)[0]) == n1 and len(e1) == n1 and (e1[is_new] == -128).all()
              and np.array_equal(e1[~is_new], eap), "saved: its .eap gets the new rows with no class")
        check(Path(f"{base}.pca.standard.1").read_bytes() == old["pca.standard.1"], "saved: the .pca is untouched")
        left = sorted(f for f in os.listdir(d) if ".tp_rw" in f or ".1.rs" in f or f.endswith((".saving", ".rollback")))
        check(not left, "saved: no working stage is left", str(left))
        check(len(dumps) == 2 and not dumps[1].get("working") and len(dumps[1].get("cluster", {}).get("times", [])) == len(found)
              and step(rep, "close").get("closed") is True,
              "saved: reopened on the session's own files, cluster 4 there", str(dumps[1:])[:400])

        # ── searched again: what was added is rows now, of cluster 4 ──
        rep = R.run(klusters, clu, [{"templatePursuit": {"time": seed2 + 3}}], d)
        a = step(rep, "templatePursuit")
        check(a.get("ok") is True and a.get("added") == 0 and a.get("rowsByCluster", {}).get("4", 0) == len(found),
              "searched again after the save: nothing to add, the spikes found are rows of cluster 4",
              str({k: a.get(k) for k in ("added", "rowsByCluster", "reason")}))

        # ── NEGATIVE CONTROL: the files put back from the backup, added and closed without saving:
        #    every file is as it was ──
        for f in os.listdir(bdir):
            Path(d, f).write_bytes(Path(bdir, f).read_bytes())
        for f in os.listdir(d):                       # what the save set aside, and the working copies of the open
            if f.endswith((".stalebkp", ".pending")):
                os.remove(os.path.join(d, f))
        before = hashes(d)
        rep = R.run(klusters, clu, [{"templatePursuit": {"time": seed2 + 3, "apply": True}}, {"close": True}], d,
                    answerNo=["are not saved: the session"])
        c = step(rep, "close")
        after = {f: h for f, h in hashes(d).items() if not f.endswith(".pending")}   # the open's working copies
        check(step(rep, "templatePursuit").get("applied") is True and c.get("closed") is True and after == before,
              "NEGATIVE CONTROL: added, closed without saving (No): every file as it was, no stage left",
              str(sorted(set(after) ^ set(before)) + [f for f in before if after.get(f) != before[f]])[:400]
              + str({k: v for k, v in c.items() if k != "step"})[:400] + str(step(rep, "templatePursuit").get("summary"))[:300])

        # ── the click itself, answered to its end: Shift+right on a missing spike, the dialog accepted,
        #    the spikes added (Yes) -- the reopen closes the trace view the click came from ──
        ms = int(seed2 * 1000 // S.SR)
        rep = R.run(klusters, clu, [{"guiState": {"newDisplay": "traces"}},
                                    {"tracePress": {"window": [max(0, ms - 25), 50], "sample": seed2, "shift": True,
                                                    "accept": True}},
                                    {"dump": True, "cluster": 4}, {"close": True}], d,
                    answerNo=["are not saved: the session"])
        pr = step(rep, "tracePress")
        dump = step(rep, "dump").get("dump", {})
        check(rep.get("rc") in (0, 1) and dump.get("working", {}).get("fold") is True
              and len(dump.get("cluster", {}).get("times", [])) > 0 and step(rep, "close").get("closed") is True,
              "a real Shift+right-click, accepted and answered Yes: the spikes are added and Klusters goes on "
              "(the reopen closed the view the click came from)",
              f"rc {rep.get('rc')}; press {pr.get('dialogs') or pr.get('error')} x={pr.get('x')}; "
              + rep.get("stderr", "")[-400:])

    # ── a noisier recording (noise SD 45 added): the seed is one noisy spike ──
    with tempfile.TemporaryDirectory() as d:
        base, missing, kept, allt = build(d)
        fil = np.fromfile(f"{base}.fil", np.int16).reshape(-1, S.NTOT).astype(float)
        fil += np.random.default_rng(3).normal(0, 45.0, fil.shape)
        np.clip(fil, -32768, 32767).astype(np.int16).tofile(f"{base}.fil")
        seed2 = int(missing[2][10])
        rep = R.run(klusters, f"{base}.clu.standard.1",
                    [{"templatePursuit": {"time": seed2, "channelFraction": 0.0, "seedCorrelation": 0.9}},
                     {"templatePursuit": {"time": seed2}}], d)
        res = [x for x in rep.get("results", []) if "templatePursuit" in x.get("step", {})]
        if len(res) == 2:
            old_, new_ = res
            to = np.array(old_.get("times", []), np.int64)
            tn = np.array(new_.get("times", []), np.int64)
            check(old_.get("ok") is True and old_.get("matches", 0) <= 2,
                  "NEGATIVE CONTROL, noisy: on all channels at 0.9 from the first round, only the spike clicked "
                  "matches (the search stops after one round)", str({k: old_.get(k) for k in ("rounds", "matches", "added")}))
            rec = near(missing[2], tn).mean() if len(tn) else 0.0
            pre = near(tn, missing[2]).mean() if len(tn) else 0.0
            check(new_.get("ok") is True and new_.get("rounds", 0) >= 2 and 3 not in new_.get("channels", [3])
                  and rec >= 0.25 and pre >= 0.95 and new_.get("rowsByCluster", {}).get("2", 0) >= 50
                  and len(tn) > 10 * max(1, len(to)),
                  f"noisy: on the template's channels and looser in the first round, {rec:.0%} of the missing spikes "
                  f"found, {pre:.0%} of what is found theirs, and the unit's rows matched",
                  str({k: new_.get(k) for k in ("rounds", "channels", "matches", "rowsByCluster", "added", "templateDrift")}))
        else:
            check(False, "noisy: the two searches ran", rep.get("stderr", "")[-600:])

    # ── collisions: spikes on top of another are left out, the lone ones kept ──
    with tempfile.TemporaryDirectory() as d:
        base, missing, kept, allt = build(d)
        fil = np.fromfile(f"{base}.fil", np.int16).reshape(-1, S.NTOT).astype(float)
        wave = S.template(0, S.NSAMP, 1).T                # unit 2's, [sample][channel], its peak at PEAK - 1
        alone = [int(t) for t in kept[3] if (np.abs(allt - t) < 80).sum() == 1][5:25]
        gap = np.flatnonzero(np.diff(allt) > 600)[5:15]
        pairs = [int(allt[g]) + 300 + k for g in gap for k in (0, 10)]
        on_row = [t + 10 for t in alone]
        for t in on_row + pairs:
            fil[t - S.PEAK + 1:t - S.PEAK + 1 + S.NSAMP, S.CHANS] += wave
        np.clip(fil, -32768, 32767).astype(np.int16).tofile(f"{base}.fil")
        put = np.sort(np.array(on_row + pairs))
        lone = np.array([t for t in missing[2] if (np.abs(allt - t) <= 40).sum() == 1])
        seed = {"time": int(lone[10]), "minCorrelation": 0.6, "seedCorrelation": 0.6, "minScale": 0.5}
        rep = R.run(klusters, f"{base}.clu.standard.1",
                    [{"templatePursuit": {**seed, "collision": 0}}, {"templatePursuit": seed}], d)
        res = [x for x in rep.get("results", []) if "templatePursuit" in x.get("step", {})]
        if len(res) == 2:
            off, on = res
            t0, t1 = (np.sort(np.array(x.get("times", []), np.int64)) for x in res)
            r = np.sort(np.fromfile(f"{base}.res.standard.1", np.int64))
            check(near(np.array(on_row), t0).sum() >= 10 and near(np.array(pairs), t0).sum() >= 10 and off.get("collided") == 0,
                  "NEGATIVE CONTROL, collisions: with the rule off, spikes on a detected one and pairs of missed ones are added",
                  f"{near(np.array(on_row), t0).sum()}/{len(on_row)} on rows, {near(np.array(pairs), t0).sum()}/{len(pairs)} in pairs")
            reach = on.get("collision", 0)
            check(reach == max(S.PEAK - 1, S.NSAMP - S.PEAK) and not near(put, t1).any()
                  and on.get("collided") == len(t0) - len(t1) > 0
                  and np.array_equal(t1, [t for t in t0 if np.abs(r - t).min() > reach and (np.abs(t0 - t) <= reach).sum() == 1]),
                  "collisions: by default none of them is; exactly the matches with another spike in the window are left out",
                  str({k: on.get(k) for k in ("collision", "collided", "added", "matches", "rows")}) + f" {near(put, t1).sum()} of them added")
            check(near(lone, t1).mean() >= 0.95, f"collisions: {near(lone, t1).mean():.1%} of the {len(lone)} lone missing spikes "
                  "still found (>= 95 %)")
        else:
            check(False, "collisions: the two searches ran", rep.get("stderr", "")[-600:])

    print("FAILED: %d" % len(FAILED) if FAILED else "all checks passed")
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
