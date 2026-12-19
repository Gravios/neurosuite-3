#!/usr/bin/env python3
"""A feature space that is behind the spike times is marked, and synced when it is shown.

A realign rewrites the space it runs in and the shared .res.  A space that did not follow -- the
follow was off, it failed, or another program moved the .res -- keeps features (and, with a
waveform file of its own, waveforms) computed at the old times.  Nothing said so: the Space box
listed it like any other and showing it showed the old features against the new times.

The synthetic session with two more spaces: the lag space standard_D34 (it reads .spk.standard)
and the super-sampled standard_U4 (a waveform file of its own; built and saved by a first run).
  BEHIND  a run with the follow off (realignFromAnySpace false) realigns cluster 2, nudges
          cluster 3 and saves: the .res and `standard` move, the two other spaces do not.
          Opened again:
            * the lag space is marked behind, by the number of spikes that moved, in the dump and
              in the Space box's text; standard_U4 is not in memory, so not yet checked;
            * picked in the Space box, each is synced first and the status bar says so; neither is
              behind afterwards;
            * after Save its files are those of the session FOLLOWED (the same steps with the
              follow on, on the same files): .fet.standard_D34, .fet.standard_U4,
              .spk.standard_U4, .res.standard_U4;
            * and .fet.standard_D34 is the new waveforms through the lag basis at the new times.
  NEGATIVE CONTROL  shown by the harness's direct show (no check) and saved, the lag space's
          file stays as it was: its times are not the .res's.
  CLU BEHIND  the .res alone moved (cluster 2's times + 1): the .clu's own space is the one
          behind.  It is marked "behind the .res" with that count; Sync Feature Spaces refuses
          ("Nothing was synced"); the lag space, picked in the box, is shown and not synced; no
          file changes.  The same with the lag space behind the session as well (the follow-off
          moves first, then the .res moved): picked in the box it is shown as it is, not synced
          to the .clu space's old times.
  The log names what is behind when the session opens, in both cases.
"""
import os
import sys
import tempfile

import numpy as np
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import session as S            # noqa: E402
import run as R                # noqa: E402

fails = 0
LAG, UP = "standard_D34", "standard_U4"
NCH, NS = len(S.CHANS), S.NSAMP


def check(ok, what, extra=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what + (("\n" + str(extra)) if (not ok and extra) else ""))
    fails += not ok


def prep(klusters, d, name, supersampled=True):
    """The session with its lag space and, built and saved by a run, standard_U4."""
    sd = os.path.join(d, name)
    os.makedirs(sd)
    base, made = S.make_session(sd, "rat")
    _, basis = S.add_lag_space(base, made)
    clu = f"{base}.clu.standard.1"
    if supersampled:
        rep = R.run(klusters, clu, [{"supersample": 4}, {"save": True}], sd, supersampleInterp=0)
        assert rep.get("code") == 0 and os.path.exists(f"{base}.fet.{UP}.1"), rep.get("stderr", "")[-800:]
    return sd, base, made, basis, clu


def files(base, names):
    return {n: Path(f"{base}.{n}.1").read_bytes() for n in names}


def run(klusters, clu, steps, sd, **prefs):
    rep = R.run(klusters, clu, steps, sd, supersampleInterp=0, **prefs)
    results = [r for r in rep.get("results", []) if "step" in r]
    bad = [r for r in results if not r.get("ok")]
    return rep, results, bad


def spaces_of(dump):
    return {s["method"]: s for s in dump["spaces"]}


MOVE = [{"realign": 2}, {"nudge": [3, 1]}, {"save": True}]
OTHERS = [f"fet.{LAG}", f"fet.{UP}", f"spk.{UP}", f"res.{UP}"]


def main():
    klusters = R.skip_without_binary()
    with tempfile.TemporaryDirectory() as d:
        # ── the reference: the same moves, followed ──────────────────────
        sd, base, made, basis, clu = prep(klusters, d, "followed")
        rep, _, bad = run(klusters, clu, MOVE, sd, realignFromAnySpace=True)
        check(rep.get("code") == 0 and not bad, "reference: realign, nudge, Save with the follow on", bad)
        followed = files(base, ["res.standard", "spk.standard", "fet.standard"] + OTHERS)

        # ── BEHIND ───────────────────────────────────────────────────────
        print("BEHIND: the same moves with the follow off, then the session opened again")
        sd, base, made, basis, clu = prep(klusters, d, "behind")
        before = files(base, OTHERS)
        rep, _, bad = run(klusters, clu, MOVE, sd, realignFromAnySpace=False)
        check(rep.get("code") == 0 and not bad, "the moves ran with the follow off", bad)
        after = files(base, ["res.standard", "spk.standard", "fet.standard"] + OTHERS)
        res = S.read_res(f"{base}.res.standard.1")
        moved = int((res != made["res"]).sum())
        check(moved > 100 and all(after[n] == followed[n] for n in ("res.standard", "spk.standard", "fet.standard"))
              and all(after[n] == before[n] for n in OTHERS),
              f"{moved} spikes moved in the .res and `standard` (as in the reference); the other spaces' files did not change")

        steps = [{"dump": True}, {"show": LAG, "byUser": True}, {"dump": True},
                 {"show": UP, "byUser": True}, {"dump": True}, {"show": "standard", "byUser": True}, {"save": True}]
        rep, results, bad = run(klusters, clu, steps, sd)
        check(rep.get("code") == 0 and not bad, "opened again: every step ran", str(bad) + rep.get("stderr", "")[-1200:])
        dumps = [r["dump"] for r in results if "dump" in r]
        shows = [r for r in results if "show" in r.get("step", {})]
        check(f"[spaces] Behind the spike times: {LAG} ({moved} spike(s))" in rep.get("stderr", ""),
              "the log names the space behind when the session opens", rep.get("stderr", "")[-600:])
        if len(dumps) == 3 and len(shows) == 3:
            sp = spaces_of(dumps[0])
            check(sp[LAG]["behind"] == moved and sp["standard"]["behind"] == 0,
                  f"at open the lag space is behind by the {moved} spikes that moved, the .clu's own space by none",
                  {m: s["behind"] for m, s in sp.items()})
            check(any(t.startswith(LAG) and "(behind)" in t for t in dumps[0]["spaceBox"])
                  and not any("behind" in t for t in dumps[0]["spaceBox"] if not t.startswith(LAG)),
                  "the Space box marks it, and no other", dumps[0]["spaceBox"])
            check(not sp[UP]["held"] and sp[UP]["behind"] == 0, f"{UP} is not in memory: not checked yet", sp[UP])
            check("was behind the spike times" in shows[0].get("status", "") and str(moved) in shows[0].get("status", ""),
                  "picked in the Space box, the lag space is synced first and the status bar says so", shows[0].get("status"))
            sp = spaces_of(dumps[1])
            check(sp[LAG]["behind"] == 0 and sp[LAG]["synced"] and dumps[1]["active"] == LAG
                  and not any("behind" in t for t in dumps[1]["spaceBox"]),
                  "it is shown, synced and no longer marked", (sp[LAG], dumps[1]["spaceBox"]))
            check("was behind the spike times" in shows[1].get("status", ""),
                  f"{UP}, read when picked, was behind too: synced first", shows[1].get("status"))
            sp = spaces_of(dumps[2])
            check(sp[UP]["behind"] == 0 and sp[UP]["synced"] and dumps[2]["active"] == UP, "it is shown, synced and not behind", sp[UP])
        else:
            check(False, "three dumps and three shows", (len(dumps), len(shows)))
        got = files(base, ["res.standard", "spk.standard", "fet.standard"] + OTHERS)
        for n in OTHERS:
            check(got[n] == followed[n], f"after Save, .{n} is the followed session's")
        check(all(got[n] == followed[n] for n in ("res.standard", "spk.standard", "fet.standard")),
              "the .res and `standard` are untouched by the syncs")
        lag = S.read_fet(f"{base}.fet.{LAG}.1")
        want = S.lag_project(S.read_spk(f"{base}.spk.standard.1", NS, NCH), basis, NCH, NS)
        check(np.array_equal(lag[:, -1], res) and np.array_equal(lag[:, :-1], want),
              f".fet.{LAG} is the new waveforms through the lag basis, at the new times")

        # ── NEGATIVE CONTROL: shown without the check ────────────────────
        sd, base, made, basis, clu = prep(klusters, d, "direct", supersampled=False)
        run(klusters, clu, MOVE, sd, realignFromAnySpace=False)
        res = S.read_res(f"{base}.res.standard.1")
        rep, results, bad = run(klusters, clu, [{"show": LAG}, {"dump": True}, {"show": "standard"}, {"save": True}], sd)
        lag = S.read_fet(f"{base}.fet.{LAG}.1")
        dumps = [r["dump"] for r in results if "dump" in r]
        check(rep.get("code") == 0 and not bad and not np.array_equal(lag[:, -1], res)
              and dumps and spaces_of(dumps[0])[LAG]["behind"] > 0,
              "NEGATIVE CONTROL: shown by the direct show (no check) and saved, the lag space stays behind, and stays marked")

        # ── CLU BEHIND: the .res alone moved ─────────────────────────────
        print("CLU BEHIND: the .res moved, the .clu's own space did not")
        sd, base, made, basis, clu = prep(klusters, d, "clu", supersampled=False)
        ids = S.read_clu(clu)
        res = made["res"].copy()
        res[ids == 2] += 1
        res.astype(np.int64).tofile(f"{base}.res.standard.1")
        n2 = int((ids == 2).sum())
        names = ["res.standard", "spk.standard", "fet.standard", f"fet.{LAG}"]
        before = files(base, names)
        rep, results, bad = run(klusters, clu, [{"dump": True}, {"syncSpaces": True}, {"show": LAG, "byUser": True},
                                               {"dump": True}], sd)
        check(rep.get("code") == 0 and not bad, "every step ran", str(bad) + rep.get("stderr", "")[-1200:])
        dumps = [r["dump"] for r in results if "dump" in r]
        sync = next((r for r in results if "syncSpaces" in r.get("step", {})), {})
        show = next((r for r in results if "show" in r.get("step", {})), {})
        if len(dumps) == 2:
            sp = spaces_of(dumps[0])
            check(sp["standard"]["behind"] == n2 and sp[LAG]["behind"] == 0,
                  f"the .clu's own space is behind the .res by cluster 2's {n2} spikes; the lag space is at the session's times",
                  {m: s["behind"] for m, s in sp.items()})
            check(any(t.startswith("standard ") and "behind the .res" in t for t in dumps[0]["spaceBox"]),
                  "the Space box says so", dumps[0]["spaceBox"])
            check("Nothing was synced" in sync.get("box", ""), "Sync Feature Spaces refuses", sync.get("box"))
            check(dumps[1]["active"] == LAG and "was behind" not in show.get("status", "") and not spaces_of(dumps[1])[LAG]["synced"]
                  and not dumps[1]["modified"],
                  "the lag space, picked in the box, is shown and not synced; the document is not modified",
                  (show.get("status"), spaces_of(dumps[1])[LAG]))
        else:
            check(False, "two dumps", len(dumps))
        check(files(base, names) == before, "no file changed")
        check(f"[spaces] The standard space (the .clu's own) is behind the .res: {n2} spike(s)" in rep.get("stderr", ""),
              "the log says so when the session opens", rep.get("stderr", "")[-600:])

        # the lag space behind the session too: not synced to the .clu space's old times
        sd, base, made, basis, clu = prep(klusters, d, "both", supersampled=False)
        run(klusters, clu, MOVE, sd, realignFromAnySpace=False)
        res = S.read_res(f"{base}.res.standard.1")
        res[S.read_clu(clu) == 3] += 1
        res.astype(np.int64).tofile(f"{base}.res.standard.1")
        before = files(base, names)
        rep, results, bad = run(klusters, clu, [{"dump": True}, {"show": LAG, "byUser": True}, {"dump": True}], sd)
        dumps = [r["dump"] for r in results if "dump" in r]
        show = next((r for r in results if "show" in r.get("step", {})), {})
        ok = rep.get("code") == 0 and not bad and len(dumps) == 2
        check(ok and spaces_of(dumps[0])["standard"]["behind"] > 0 and spaces_of(dumps[0])[LAG]["behind"] > 0
              and dumps[1]["active"] == LAG and not spaces_of(dumps[1])[LAG]["synced"] and spaces_of(dumps[1])[LAG]["behind"] > 0
              and "was behind" not in show.get("status", "") and files(base, names) == before,
              "both behind: the lag space is shown as it is, still marked, not synced; no file changed",
              (bad, show.get("status"), [spaces_of(x) for x in dumps]))
    print(f"test_spaces_behind: {'PASS' if not fails else 'FAIL'} ({fails} failed)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
