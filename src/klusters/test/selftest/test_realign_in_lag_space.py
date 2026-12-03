#!/usr/bin/env python3
"""Realign and nudge run in a lag (_D) feature space, as they do in its waveform space.

A lag space (standard_D34) has no waveform file: it reads its waveform space's .spk
(.spk.standard).  A realign there was refused ("show its waveform space first"), whether the lag
space was shown over a .clu of another space or was the .clu's own.  It now runs: the alignment
is the one the waveform space gets -- the same waveforms and template, and the PCA refinement
scores on the waveform space's basis -- and the moved spikes are re-projected through the lag
basis, an ordinary PCAE basis on a widened window.

The synthetic session with a lag space added (session.add_lag_space).  Each case is run twice on
the same files: the steps in the lag space, and the same steps in `standard` (the reference).
  A  the .clu in `standard`, the lag space SHOWN: realign cluster 2 (xcorr), nudge cluster 3 by +1,
     Save;
  B  the .clu in the LAG space (its own): realign cluster 2 with the PCA refinement, nudge
     cluster 3 by +1, Save.
For each:
  * every step ran, and the lag space stayed the one shown;
  * the realign moved spikes of cluster 2, and the .res is the reference's;
  * .spk.standard is the reference's, and a fresh cut of the recording at the new .res;
  * .fet.standard_D34 is the new waveforms through the lag basis, with the new times;
  * .fet.standard (which followed) is the reference's.
For B also: the realign log names the waveform space's basis for the refinement, and with that
basis removed the refinement is skipped with a line saying so, and the xcorr alignment stands (the
.res of a run without the refinement).
Undo, the lag space the .clu's own: realign cluster 2, Undo, Save leaves the four files as the
session came; realign, Undo, Redo, Save gives the files of realign, Save.
NEGATIVE CONTROL: in B the refinement changes the result (the .res with it is not the .res
without it), so "the reference's" is a check of the refinement too.
"""
import os
import shutil
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import session as S            # noqa: E402
import run as R                # noqa: E402

fails = 0
LAG = "standard_D34"


def check(ok, what, extra=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what + (("\n" + extra) if (not ok and extra) else ""))
    fails += not ok


def session(d, name, own_lag):
    """The session in its own directory; the .clu opened is the lag space's when own_lag."""
    os.makedirs(os.path.join(d, name))
    base, made = S.make_session(os.path.join(d, name), "rat")
    token, basis = S.add_lag_space(base, made)
    assert token == LAG
    clu = f"{base}.clu.standard.1"
    if own_lag:
        shutil.copyfile(clu, f"{base}.clu.{LAG}.1")
        clu = f"{base}.clu.{LAG}.1"
    return base, made, basis, clu


def files(base):
    nch, ns = len(S.CHANS), S.NSAMP
    return dict(res=S.read_res(f"{base}.res.standard.1"),
                spk=S.read_spk(f"{base}.spk.standard.1", ns, nch),
                fet=S.read_fet(f"{base}.fet.standard.1"),
                lag=S.read_fet(f"{base}.fet.{LAG}.1"))


def run(klusters, clu, steps, mode):
    rep = R.run(klusters, clu, steps, os.path.dirname(clu), realignFromAnySpace=True, realignMode=mode,
                realignVerbose=True)
    results = [r for r in rep.get("results", []) if "step" in r]
    bad = [r for r in results if not r.get("ok")]
    return rep, results, bad


def case(klusters, d, tag, own_lag, mode):
    nch, ns = len(S.CHANS), S.NSAMP
    what = "the .clu's own" if own_lag else "shown over a .clu in standard"
    print(f"{tag}: the lag space {what}, realign mode {mode}")
    base, made, basis, clu = session(d, tag + "-lag", own_lag)
    shown = [] if own_lag else [{"show": LAG}]
    steps = shown + [{"realign": 2}, {"dump": True, "cluster": 2}, {"nudge": [3, 1]}, {"dump": True, "cluster": 3},
                     {"save": True}, {"dump": True, "cluster": 2}]
    rep, results, bad = run(klusters, clu, steps, mode)
    check(rep.get("code") == 0 and rep["rc"] == 0 and not bad,
          f"{tag}: every step ran in the lag space (code {rep.get('code')}, rc {rep['rc']})",
          str(bad) + rep.get("stderr", "")[-1500:])
    dumps = [r["dump"] for r in results if "dump" in r]
    check(len(dumps) == 3 and all(dd["active"] == LAG for dd in dumps), f"{tag}: the lag space stayed the one shown",
          str([dd.get("active") for dd in dumps]))
    got = files(base)

    # the reference: the same steps in the waveform space, on the same files as made
    rbase, rmade, _, rclu = session(d, tag + "-ref", False)
    assert np.array_equal(rmade["res"], made["res"]) and np.array_equal(rmade["spk"], made["spk"])
    rrep, _, rbad = run(klusters, rclu, [{"realign": 2}, {"nudge": [3, 1]}, {"save": True}], mode)
    check(rrep.get("code") == 0 and not rbad, f"{tag}: the reference ran in standard", str(rbad))
    ref = files(rbase)

    ids = S.read_clu(f"{base}.clu.standard.1")
    c2, c3 = ids == 2, ids == 3
    moved = got["res"] != made["res"]
    check(moved[c2].sum() > 20 and moved[c3].sum() > 20 and not moved[~(c2 | c3)].any(),
          f"{tag}: the realign moved {int(moved[c2].sum())} spikes of cluster 2, the nudge {int(moved[c3].sum())} of cluster 3, nothing else")
    check(np.array_equal(got["res"], ref["res"]), f"{tag}: the .res is the reference's",
          f"{int((got['res'] != ref['res']).sum())} times differ")
    recut = S.cut(made["fil"], got["res"], S.CHANS, ns, S.PEAK)
    check(np.array_equal(got["spk"], ref["spk"]) and np.array_equal(got["spk"], recut),
          f"{tag}: .spk.standard is the reference's, and a fresh cut at the new .res")
    want = S.lag_project(got["spk"], basis, nch, ns)
    check(np.array_equal(got["lag"][:, -1], got["res"]) and np.array_equal(got["lag"][:, :-1], want),
          f"{tag}: .fet.{LAG} is the new waveforms through the lag basis, at the new times",
          f"{int((got['lag'][:, :-1] != want).any(axis=1).sum())} rows differ")
    check(not np.array_equal(got["lag"][:, :-1], S.lag_project(made["spk"], basis, nch, ns)),
          f"{tag}: (those features are not the ones the session came with)")
    check(np.array_equal(got["fet"], ref["fet"]), f"{tag}: .fet.standard followed: it is the reference's",
          f"{int((got['fet'] != ref['fet']).any(axis=1).sum())} rows differ")
    check(np.array_equal(got["lag"], ref["lag"]), f"{tag}: and the reference's .fet.{LAG} (followed there) is this one")
    return rep, got


def main():
    klusters = R.skip_without_binary()
    with tempfile.TemporaryDirectory() as d:
        case(klusters, d, "A", own_lag=False, mode=0)
        rep, with_refine = case(klusters, d, "B", own_lag=True, mode=1)
        log = rep.get("stderr", "")
        check("on the waveform space's basis, rat.pca.standard.1" in log,
              "B: the realign log names the waveform space's basis for the refinement", log[-1500:])

        # without the waveform space's basis: the refinement is skipped, the xcorr alignment stands
        base, made, basis, clu = session(d, "B-nobasis", True)
        os.remove(f"{base}.pca.standard.1")
        rep, results, bad = run(klusters, clu, [{"realign": 2}, {"save": True}], 1)
        check(rep.get("code") == 0 and not bad, "no waveform basis: the realign ran", str(bad))
        check("rat.pca.standard.1 is not there" in rep.get("stderr", ""),
              "no waveform basis: the log says the refinement was skipped and why", rep.get("stderr", "")[-1500:])
        no_basis = S.read_res(f"{base}.res.standard.1")
        xbase, _, _, xclu = session(d, "B-xcorr", True)
        R.run(klusters, xclu, [{"realign": 2}, {"save": True}], os.path.dirname(xclu), realignFromAnySpace=True, realignMode=0)
        xcorr = S.read_res(f"{xbase}.res.standard.1")
        check(np.array_equal(no_basis, xcorr) and (xcorr != made["res"]).any(),
              "no waveform basis: the .res is the xcorr alignment's")
        ids = S.read_clu(f"{base}.clu.standard.1")
        check(np.array_equal(S.read_fet(f"{base}.fet.{LAG}.1")[:, :-1],
                             S.lag_project(S.read_spk(f"{base}.spk.standard.1", S.NSAMP, len(S.CHANS)), basis, len(S.CHANS), S.NSAMP)),
              "no waveform basis: the lag features are the new waveforms through the lag basis")
        # undo and redo of a realign made in the lag space
        xfiles = files(xbase)
        ubase, umade, _, uclu = session(d, "undo", True)
        came = files(ubase)
        rep, results, bad = run(klusters, uclu, [{"realign": 2}, {"undo": True}, {"save": True}], 0)
        after = files(ubase)
        check(rep.get("code") == 0 and not bad and all(np.array_equal(after[k], came[k]) for k in came),
              "realign, Undo, Save in the lag space: the .res, .spk and both .fet are as the session came",
              str(bad) + str([k for k in came if not np.array_equal(after[k], came[k])]))
        rbase, _, _, rclu = session(d, "redo", True)
        rep, results, bad = run(klusters, rclu, [{"realign": 2}, {"undo": True}, {"redo": True}, {"save": True}], 0)
        after = files(rbase)
        check(rep.get("code") == 0 and not bad and all(np.array_equal(after[k], xfiles[k]) for k in xfiles),
              "realign, Undo, Redo, Save in the lag space: the four files are those of realign, Save",
              str(bad) + str([k for k in xfiles if not np.array_equal(after[k], xfiles[k])]))
        c2 = ids == 2
        n = int((with_refine["res"][c2] != xcorr[c2]).sum())
        check(n > 0, f"NEGATIVE CONTROL: the refinement changes the result ({n} of cluster 2's times differ from the xcorr alignment's)")
    print(f"test_realign_in_lag_space: {'PASS' if not fails else 'FAIL'} ({fails} failed)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
