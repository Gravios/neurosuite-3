#!/usr/bin/env python3
"""Template Pursuit: a spike the detector missed is the template of a search for more like it.

Shift+right-click in the trace view (trace.templatePursuit) on a spike no row holds: the
recording's window there is the template, every peak of its sign on its peak channel deep enough
is compared with it on all the group's channels, the template becomes the median of the matches,
and again.  The matches that are no row become the rows of ONE new cluster, in a working stage
that cannot be saved for now: Save refuses, a close drops it.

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
  - a real Shift+right press in a trace view opens Template Pursuit's dialog; NEGATIVE CONTROL: a
    Shift+left press there does not;
  - applied: one new cluster (4) holds exactly the spikes found, at their times; the working
    stage is open and cannot be saved -- Save leaves every file as it was and writes no stage;
    the close (answered Yes) drops the working stage; answered with the default (Cancel), the
    session stays open.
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

        # ── applied: one new cluster, a working stage that cannot be saved ──
        before = hashes(d)
        rep = R.run(klusters, clu, [{"templatePursuit": {"time": seed2 + 3, "apply": True}},
                                    {"dump": True, "cluster": 4}, {"save": True}, {"dump": True, "cluster": 4},
                                    {"close": True}], d, answerYes=["cannot be saved yet.  Close"])
        p = step(rep, "templatePursuit")
        dumps = [x.get("dump", {}) for x in rep.get("results", []) if "dump" in x.get("step", {})]
        c = step(rep, "close")
        w = p.get("working", {})
        check(p.get("applied") is True and p.get("newCluster") == 4 and w.get("saveBlocked") is True
              and w.get("work") == "rs_rw" and "cannot be saved" in w.get("title", ""),
              "applied: cluster 4 made, in the working stage rs_rw, which cannot be saved",
              str({k: p.get(k) for k in ("applied", "newCluster", "summary", "reason", "working")}))
        got = np.sort(np.array(dumps[0].get("cluster", {}).get("times", []) if dumps else [], np.int64))
        want = np.sort(np.array(p.get("times", []), np.int64))
        check(len(want) > 0 and np.array_equal(got, want), "cluster 4 holds exactly the spikes found, at their times",
              f"{len(got)} rows vs {len(want)} found")
        notes = " | ".join(x.get("dialog", "") for x in rep.get("results", []) if "dialog" in x)
        check("cannot be saved yet" in notes and len(dumps) == 2 and dumps[1].get("working", {}).get("saveBlocked") is True,
              "Save refuses, the working stage stays open", notes[:400])
        check(c.get("closed") is True, "the close, answered Yes, closes", str(c)[:400])
        after = hashes(d)
        check({f: h for f, h in after.items() if f in before} == before,
              "the session's files are as they were", str(sorted(f for f in before if after.get(f) != before[f])))
        left = sorted(f for f in os.listdir(d) if f.endswith((".rs", ".rs_rw")) or ".1.rs" in f)
        check(not left, "no stage is left: nothing was saved and the working stage is dropped", str(left))

        # ── NEGATIVE CONTROL for the drop: the close's default (Cancel) keeps the session open ──
        rep = R.run(klusters, clu, [{"templatePursuit": {"time": seed2 + 3, "apply": True}}, {"close": True}], d)
        c = step(rep, "close")
        check(c.get("closed") is False and "cannot be saved yet" in c.get("dialog", "")
              and "cannot be saved" in c.get("title", ""),
              "NEGATIVE CONTROL: the close answered with its default (Cancel) leaves the working stage open",
              str(c)[:300])

    print("FAILED: %d" % len(FAILED) if FAILED else "all checks passed")
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
