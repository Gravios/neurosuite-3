#!/usr/bin/env python3
"""Collision rows are decided in the raw records; another waveform space shown follows them.

The session of test_collision_rows (40 rows of unit 2 with a spike of unit 3 added to the
recording, 0.9 of its mean, 9-13 samples later; the .eap names the partner), with a SECOND
waveform space `alt`: twice the standard records, except that in some rows the partner part is
changed in `alt` only:

  - WEAK rows (8): the partner at a fifth of its raw size -- 0.18, below what a fit accepts on its
    own (0.3).  Followed at the raw shift, it is still subtracted: served, the row is close to
    twice the record without the partner;
  - FLIPPED rows (4): the partner with the opposite sign -- its amplitude here is negative, so it
    is not subtracted, and the report counts it (refusedHere);
  - the GHOST row (named in the .eap, no partner in the raw record): in `alt` a full partner is
    planted.  The raw records refuse it, so it is not corrected in `alt` either -- a space deciding
    its own would take it.

Checked with `alt` shown: the report names the standard .spk as the one that decided; the rows
corrected in `alt` are the rows corrected in the standard space less the flipped ones; the weak rows
are corrected; the ghost and flipped rows are served as `alt` holds them.  NEGATIVE CONTROL: with
the standard space shown the report names no other file (the shown space decides).
"""
import os
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import session as S                       # noqa: E402
import run as R                           # noqa: E402
import test_collision_rows as C           # noqa: E402
import test_collision_spaces as P         # noqa: E402

check = C.check


def main():
    klusters = R.skip_without_binary()
    with tempfile.TemporaryDirectory() as d:
        nch = len(S.CHANS)
        base, m = S.make_session(d, "rd", n_per_unit=400)
        clu, res = m["clu"], m["res"]
        spk = m["spk"].reshape(-1, S.NSAMP, nch).astype(np.float64)
        n = len(clu)
        a, b = np.flatnonzero(clu == 2), np.flatnonzero(clu == 3)
        rng = np.random.default_rng(11)
        tb = spk[b].mean(0)
        coll = np.sort(rng.choice(a, 40, replace=False))
        true_tau = rng.integers(9, 14, len(coll))
        stored = true_tau + rng.integers(-2, 3, len(coll))
        fil0 = m["fil"].copy()
        fil = m["fil"].astype(np.float64)
        for i, k in zip(coll, true_tau):
            s0 = int(res[i]) - (S.PEAK - 1) + int(k)
            fil[s0:s0 + S.NSAMP, S.CHANS] += 0.9 * tb
        fil = np.clip(np.rint(fil), -32768, 32767).astype(np.int16)
        fil.tofile(base + ".fil")
        fil.tofile(base + ".dat")
        spk16 = S.cut(fil, res, S.CHANS, S.NSAMP, S.PEAK).reshape(-1, S.NSAMP, nch).astype(np.float64)
        spk_wo = S.cut(fil0, res, S.CHANS, S.NSAMP, S.PEAK).reshape(-1, S.NSAMP, nch).astype(np.float64)
        part = spk16 - spk_wo                            # the partner's part of each record (0 elsewhere)
        spk16.astype(np.int16).tofile(f"{base}.spk.standard.1")
        means, evecs = S.write_pca(f"{base}.pca.standard.1", spk16.astype(np.int16).reshape(n, -1), nch, S.NSAMP, S.NCOMP)
        fet = S.project(spk16.reshape(n, -1), means, evecs, nch, S.NSAMP, S.NCOMP)
        with open(f"{base}.fet.standard.1", "wb") as fh:
            np.array([fet.shape[1] + 1], np.int32).tofile(fh)
            np.concatenate([fet, res[:, None]], axis=1).astype(np.int64).tofile(fh)

        others = np.setdiff1d(a, coll)
        ghost = int(others[5])
        weak, flipped = [int(i) for i in coll[:8]], [int(i) for i in coll[8:12]]
        alt = spk16.copy()
        alt[weak] -= 0.8 * part[weak]                     # partner 0.18 of the unit's mean
        alt[flipped] -= 2.0 * part[flipped]               # partner -0.9
        alt[ghost] += C.shift_rows(0.9 * tb, 11)          # a partner only alt holds
        alt = 2.0 * alt
        P.add_alt(base, np.clip(np.rint(alt), -32768, 32767).astype(np.int16), res)

        cells = np.full((n, 4), C.ABSENT, np.int16)
        cells[a, 0] = 0
        cells[b, 1] = 0
        cells[coll, 1] = stored
        cells[ghost, 1] = 11
        C.write_eap(f"{base}.eap.1", cells)

        ask = weak + flipped + [ghost]
        steps = [{"collisionRows": {}},
                 {"show": "alt"},
                 {"collisionRows": {"rows": ask}}]
        rep = R.run(klusters, f"{base}.clu.standard.1", steps, d)
        st = rep.get("results", [])
        if rep.get("rc") != 0 or len(st) != len(steps):
            print(rep.get("stderr", "")[-3000:])
        check(rep.get("rc") == 0 and len(st) == len(steps), "the session opened and every step ran")
        if len(st) != len(steps):
            return 1
        s0, s2 = st[0], st[2]
        print(f"      standard shown: corrected {s0.get('corrected')}, decided in '{s0.get('decidedIn')}';  "
              f"alt shown: corrected {s2.get('corrected')}, decided in '{s2.get('decidedIn')}', "
              f"not fitted in raw {s2.get('notFittedInRaw')}, refused here {s2.get('refusedHere')}")
        check(s0.get("decidedIn") == "", "NEGATIVE CONTROL: standard shown, the shown space decides")
        check(s0.get("corrected") == 40, "standard shown: the 40 collision rows are corrected (the ghost is not)",
              str(s0.get("corrected")))
        check(str(s2.get("decidedIn")).removesuffix(".pending") == os.path.basename(f"{base}.spk.standard.1"),
              "alt shown: the standard .spk (or the session's working copy of it) decides", str(s2.get("decidedIn")))
        check(s2.get("corrected") == 40 - len(flipped) and s2.get("refusedHere") == len(flipped),
              "alt shown: the raw rows less the flipped ones are corrected, the flipped ones counted",
              str((s2.get("corrected"), s2.get("refusedHere"))))
        recs = {r["row"]: r for r in s2.get("records", [])}
        target = 2.0 * spk_wo                            # alt without its partner
        good = 0
        for i in weak:
            r = recs.get(i, {})
            if "served" not in r:
                continue
            served = np.asarray(r["served"], float).reshape(S.NSAMP, nch)
            raw = np.asarray(r["raw"], float).reshape(S.NSAMP, nch)
            good += np.linalg.norm(served - target[i]) < 0.5 * np.linalg.norm(raw - target[i])
        check(good == len(weak), "a WEAK row (0.18, below what a fit accepts alone) is corrected: served much closer "
              "to the record without the partner than as stored", f"{good} of {len(weak)}")
        same = [i for i in flipped + [ghost] if recs.get(i, {}).get("served") == recs.get(i, {}).get("raw") and "raw" in recs.get(i, {})]
        check(len(same) == len(flipped) + 1, "the FLIPPED rows and the GHOST row (a partner only alt holds) are served "
              "as alt holds them", f"{len(same)} of {len(flipped) + 1}")
    print("FAILED" if C.fails else "PASSED", f"({C.fails} failure(s))" if C.fails else "")
    return 1 if C.fails else 0


if __name__ == "__main__":
    sys.exit(main())
