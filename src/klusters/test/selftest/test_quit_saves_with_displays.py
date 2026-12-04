#!/usr/bin/env python3
"""Quitting with unsaved changes saves and leaves, with displays open, without a crash.

Closing the window asks to save a modified document; the save runs, then the document is closed.
The work after a save (the corrected collision rows, the residuals shown) tells the displays their
clusters changed, and a waveform display asks for the waveforms again.  The window's close closed
the DOCUMENT FIRST and left the displays to the window's destruction: the display's request came
back to it after the data was gone (WaveformView::customEvent -> getWaveforms -> the document's
data), a segmentation fault after "in ~TracesProvider".  File > Close deleted the displays first
and had no such gap; the quit now does the same.

The harness leaves as a curator does when the spec has "closeWindow" (true: the window is closed
with nothing to save; "save": the document is left modified and the question answered Yes), and
not through the destructors only, as it does otherwise.

The session of test_mark_collisions with cluster 2 marked and its residual spikes added as the
stage .rs, opened on that stage with Re-extract on Save on:
  QUIT, SAVING  residuals shown, a waveform display added, cluster 3 nudged by one sample, then
      the window closed and the question answered Yes:
        * Klusters leaves with exit status 0 (it was killed by SIGSEGV), having said it saved;
        * the stage's files are those of the same steps ended by File > Save (the reference).
  QUIT, SAVING, A JOB RUNNING  the same, the close made to wait as it does when a display's job
      is still running (the question and its save, then the event that closes once the job is
      done): exit status 0, the reference's files.  (That event's handler closed the document
      before the displays: the removal of the first display resized the waveform view into a
      document without data.)
  QUIT, SAVED   the same steps and File > Save, then the window closed: exit status 0.
  NEGATIVE CONTROL  the reference itself differs from the stage as built: the nudge is in the
      saved files, so "the reference's files" is a check that the quit saved.
"""
import glob
import os
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import session as S                       # noqa: E402
import run as R                           # noqa: E402
import test_mark_collisions as M          # noqa: E402

fails = 0


def check(ok, what, extra=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what + (("\n        " + str(extra)) if (not ok and extra) else ""))
    fails += not ok


def stage_files(d):
    """The session's files by name (the report, the spec and the configuration left out)."""
    out = {}
    for p in sorted(glob.glob(os.path.join(d, "rx.*"))):
        if os.path.isfile(p) and not p.endswith((".log", ".merged", ".journal")):
            out[os.path.basename(p)] = open(p, "rb").read()
    return out


EDIT = [{"residuals": {"show": True}}, {"guiState": {"newDisplay": "waveforms"}}, {"guiState": {"current": 0}},
        {"wait": 300}, {"nudge": [3, 1]}]


def main():
    klusters = R.skip_without_binary()
    with tempfile.TemporaryDirectory() as top:
        built = os.path.join(top, "built")
        os.makedirs(built)
        base, _, _, _, _ = M.build(built, "rx")
        ok, _ = M.run(klusters, base, [{"markCollisions": {"clusters": [2], "apply": True}}, {"save": True}], built)
        ok2, st = M.run(klusters, base, [{"residualSpikes": {"clusters": [2], "apply": True}}], built) if ok else (False, [])
        check(ok and ok2 and st and st[0].get("written") is True, "the stage .rs with its residual spikes is built")
        if fails:
            return 1
        for f in ("report.json", "spec.json"):
            if os.path.exists(os.path.join(built, f)):
                os.remove(os.path.join(built, f))
        shutil.rmtree(os.path.join(built, "cfg"), ignore_errors=True)
        as_built = stage_files(built)

        def session(name):
            d = os.path.join(top, name)
            shutil.copytree(built, d)
            return d, os.path.join(d, "rx.clu.standard.1.rs")

        # the reference: the same steps ended by File > Save, left the usual way
        d, clu = session("reference")
        rep = R.run(klusters, clu, EDIT + [{"save": True}], d, reextractOnSave=True)
        check(rep.get("rc") == 0 and rep.get("code") == 0, "reference: the steps and File > Save", rep.get("stderr", "")[-800:])
        reference = stage_files(d)
        changed = sorted(n for n in reference if reference[n] != as_built.get(n))
        check(any(n.startswith("rx.res") for n in changed),
              f"NEGATIVE CONTROL: the reference differs from the stage as built ({len(changed)} files, the times among them)", changed)

        # QUIT, SAVING
        d, clu = session("quit-saving")
        rep = R.run(klusters, clu, EDIT, d, reextractOnSave=True, closeWindow="save")
        log = rep.get("stderr", "")
        check(rep.get("rc") == 0, f"quit, saving: Klusters leaves with exit status 0 (it was {rep.get('rc')})", log[-600:])
        check("[save] Save:" in log, "... having said it saved", log[-600:])
        got = stage_files(d)
        diff = sorted(n for n in set(got) | set(reference) if got.get(n) != reference.get(n))
        check(not diff, "... and the stage's files are those of the same steps ended by File > Save", diff)

        # QUIT, SAVING, A JOB RUNNING
        d, clu = session("quit-deferred")
        rep = R.run(klusters, clu, EDIT, d, reextractOnSave=True, closeWindow="saveDeferred")
        log = rep.get("stderr", "")
        check(rep.get("rc") == 0, f"quit, saving, the close deferred: exit status 0 (it was {rep.get('rc')})", log[-600:])
        got = stage_files(d)
        diff = sorted(n for n in set(got) | set(reference) if got.get(n) != reference.get(n))
        check("[save] Save:" in log and not diff, "... saved: the stage's files are the reference's", diff)

        # QUIT, SAVED
        d, clu = session("quit-saved")
        rep = R.run(klusters, clu, EDIT + [{"save": True}], d, reextractOnSave=True, closeWindow=True)
        check(rep.get("rc") == 0 and stage_files(d) == reference,
              "quit, saved before: exit status 0, the files are the reference's", rep.get("rc"))
    print(f"test_quit_saves_with_displays: {'PASS' if not fails else 'FAIL'} ({fails} failed)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
