#!/usr/bin/env python3
"""A sort updates the curation matrices that are open.

A sort renumbers the clusters, which leaves every open curation matrix (error, template, residual,
drift) out of date: its rows are under the old ids.  The sort now asks for their update, as an edit
does, so the matrix shown after it is the one U would compute.

Session: two units cut into clusters 2 (100 spikes of the first), 4 (its other 200) and 3 (the
second's 300), so Clusters > Sort Clusters > by Spike Count renames all three (3 -> 2, 4 -> 3,
2 -> 4).  For each of the four matrices, opened and computed:

  SORT            the menu command, then the matrix as the sort left it: computed, not out of date,
      and the same picture as after the sort followed by an explicit update (the reference run).
  ANOTHER SORT    Sort by Nearest-Neighbour Waveform, which calls the renumbering itself and not
      through the metric sorts' shared end: the matrix is up to date after it too.
  REORDER BY SIMILARITY  (Shift+S, on the error matrix) asked for the update itself, in the
      display shown; it now leaves that to the renumbering: the error and template matrices are
      up to date after it.
  NOT CURRENT     (error matrix) the sort runs with the other display shown (the Template Library;
      the matrices are in the first): the matrix is up to date when its display is shown again.
  NEGATIVE CONTROL  Undo of the sort renumbers back and asks for no update (as the undo of any
      edit): the matrix is reported out of date.  So "not out of date" above is the sort's doing,
      and the report can say otherwise.  Not for the drift matrix, which computes again whenever it
      is shown out of date, and a renumbering hides and shows the display's views: it was up to
      date after a sort before this, and its checks above only hold that.
"""
import os
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import session as S            # noqa: E402
import run as R                # noqa: E402

VIEWS = ("error", "template", "residual", "drift")
SORTED = {"2": 300, "3": 200, "4": 100}
fails = 0


def check(ok, what, extra=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what + (("\n        " + str(extra)) if (not ok and extra) else ""))
    fails += not ok


def build(d):
    base, made = S.make_session(d, "sm", n_per_unit=300)
    clu = made["clu"].copy()
    first = np.flatnonzero(clu == 2)
    clu[first[100:]] = 4                                   # 2: 100, 4: 200, 3: 300
    with open(f"{base}.clu.standard.1", "wb") as fh:
        np.array([4], np.int32).tofile(fh)
        clu.astype(np.int32).tofile(fh)
    return f"{base}.clu.standard.1"


def matrix(which, **more):
    return {"matrixView": dict(which=which, size=[420, 360], do=[{"state": [1.0, 0.0, 0.0]}], **more)}


def run(klusters, steps):
    with tempfile.TemporaryDirectory() as d:
        rep = R.run(klusters, build(d), steps, d)
    views = [r for r in rep.get("results", []) if "found" in r]
    cmds = [r for r in rep.get("results", []) if "menuCommand" in r]
    return rep, views, cmds


def picture(view):
    return (view.get("after") or [{}])[-1].get("image")


def main():
    klusters = R.skip_without_binary()
    for which in VIEWS:
        opened = matrix(which, open=True, update=True)
        sort = {"menuCommand": "sort.bySpikeCount"}

        # the reference: the sort, then an explicit update
        rep, views, cmds = run(klusters, [opened, sort, matrix(which, update=True)])
        ok = rep.get("code") == 0 and len(views) == 2 and len(cmds) == 1 and views[1].get("computed")
        check(ok and cmds[0].get("commandEnabled") and cmds[0].get("sizes") == SORTED,
              f"{which}: reference -- the sort renames the three clusters, then an explicit update",
              (rep.get("code"), cmds, rep.get("stderr", "")[-300:]))
        want = picture(views[1]) if ok else None

        # SORT
        rep, views, cmds = run(klusters, [opened, sort, matrix(which)])
        ok = rep.get("code") == 0 and len(views) == 2 and len(cmds) == 1
        check(ok and views[0].get("computed") and not views[0].get("outOfDate"),
              f"{which}: computed and up to date before the sort", views[:1])
        check(ok and cmds[0].get("sizes") == SORTED, f"{which}: Sort by Spike Count renames the three clusters", cmds)
        check(ok and views[1].get("computed") and views[1].get("outOfDate") is False,
              f"{which}: SORT -- the matrix is up to date after it, with nothing asked", views[1:] and
              {k: views[1].get(k) for k in ("computed", "outOfDate", "clusters")})
        check(ok and want is not None and picture(views[1]) == want,
              f"{which}: ... and shows what the explicit update shows", (picture(views[1]) if ok else None, want))

        # ANOTHER SORT
        rep, views, cmds = run(klusters, [opened, {"menuCommand": "sort.byWaveformNN"}, matrix(which)])
        ok = rep.get("code") == 0 and len(views) == 2 and len(cmds) == 1 and cmds[0].get("commandEnabled")
        renamed = ok and cmds[0].get("sizes") != {"2": 100, "3": 300, "4": 200}
        check(ok and renamed and views[1].get("outOfDate") is False,
              f"{which}: ANOTHER SORT -- by nearest-neighbour waveform: renamed, the matrix up to date", (cmds, views[1:]))

        # NEGATIVE CONTROL
        if which == "drift":
            continue
        rep, views, cmds = run(klusters, [opened, sort, matrix(which), {"undo": True}, matrix(which)])
        ok = rep.get("code") == 0 and len(views) == 3
        check(ok and views[1].get("outOfDate") is False and views[2].get("outOfDate") is True,
              f"{which}: NEGATIVE CONTROL -- Undo of the sort, which asks for no update, leaves it out of date",
              [v.get("outOfDate") for v in views])

    # REORDER BY SIMILARITY
    steps = [matrix("error", open=True, update=True), matrix("template", open=True, update=True),
             {"menuCommand": "sort.bySimilarity"}, matrix("error"), matrix("template")]
    rep, views, cmds = run(klusters, steps)
    ok = rep.get("code") == 0 and len(views) == 4 and len(cmds) == 1
    check(ok and cmds[0].get("sizes") not in (None, {"2": 100, "3": 300, "4": 200})
          and [v.get("outOfDate") for v in views[2:]] == [False, False],
          "REORDER BY SIMILARITY: renamed, the error and template matrices up to date",
          (rep.get("code"), cmds, [v.get("outOfDate") for v in views]))

    # NOT CURRENT
    steps = [matrix("error", open=True, update=True), {"guiState": {"current": 1}},     # the Template Library
             {"menuCommand": "sort.bySpikeCount"}, {"wait": 500}, {"guiState": {"current": 0}}, matrix("error")]
    rep, views, cmds = run(klusters, steps)
    ok = rep.get("code") == 0 and len(views) == 2 and len(cmds) == 1 and cmds[0].get("sizes") == SORTED
    check(ok and views[1].get("computed") and views[1].get("outOfDate") is False,
          "NOT CURRENT: sorted with another display shown, the error matrix is up to date when shown again",
          (rep.get("code"), cmds, views[1:] and views[1].get("outOfDate")))

    print(f"test_sort_updates_matrices: {'PASS' if not fails else 'FAIL'} ({fails} failed)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
