#!/usr/bin/env python3
"""ndmanager's Data management page: the session's directory structure
(ndmanager --data-management FILE [action ...], the page without a window).

The page runs ndm_databank, so this checks that the page asks it the right
things and shows what it answers:

  - a session without the databank key is shown as flat, with each spike
    group's file count;
  - Preview lists the moves and changes nothing (NEGATIVE CONTROL: the files
    are where they were, the session file has no key);
  - Move the files (migrate:units) moves every group's files into
    units/probe_<PPPP>/spk_group_<GGGG>/, leaves the recording in the session
    directory, writes the key, and the page then shows units; back to flat
    puts every file back;
  - a refusal is shown, not hidden: with a file already at a destination
    nothing is moved and the exit status says so;
  - NEGATIVE CONTROL: an action the page does not have, and ndm_databank
    missing from PATH, are reported (exit 2).

Needs the ndmanager binary (NDMANAGER_BIN, set by ctest, else on PATH) and
Qt's offscreen platform; SKIPPED without them.
"""
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.abspath(os.path.join(HERE, "..", "scripts"))
fails = 0

YAML = """parameters: {version: '1.0', creator: test}
acquisitionSystem: {nBits: 16, nChannels: 8, samplingRate: 20000}
spikeDetection:
  channelGroups:
    - {channels: [0, 1, 2, 3], nSamples: 32, peakSampleIndex: 16, nFeatures: 3}
    - {channels: [4, 5, 6, 7], nSamples: 32, peakSampleIndex: 16, nFeatures: 3}
programs: []
"""
GROUP_FILES = ["res.cmstd", "spk.standard", "spk.stderiv", "clu.stderiv"]


def check(what, ok, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    if not ok and detail:
        print("        " + str(detail)[-1500:].replace("\n", "\n        "))
    fails += not ok


def main():
    nd = os.environ.get("NDMANAGER_BIN") or shutil.which("ndmanager")
    if not nd or not os.path.isfile(nd):
        print("test_data_management_page: SKIPPED (ndmanager not found)")
        return 0
    with tempfile.TemporaryDirectory() as d:
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen", HOME=d,
                   PATH=os.pathsep.join([SCRIPTS, os.environ.get("PATH", "")]))
        s = os.path.join(d, "rat01")
        os.mkdir(s)
        Path(os.path.join(s, "rat01.yaml")).write_text(YAML)
        Path(os.path.join(s, "rat01.dat")).write_text("x")
        for g in (1, 2):
            for f in GROUP_FILES:
                Path(os.path.join(s, f"rat01.{f}.{g}")).write_text("x")

        def page(*actions, env=env):
            r = subprocess.run([nd, "--data-management", "rat01.yaml", *actions], capture_output=True, text=True,
                               env=env, cwd=s, timeout=180)
            return r.returncode, r.stdout

        def flat():
            return sorted(f for f in os.listdir(s) if f.startswith("rat01.") and f[-1] in "12")
        def nested():
            return sorted(os.path.relpath(os.path.join(r, f), s) for r, _, fs in os.walk(os.path.join(s, "units")) for f in fs)
        def key():
            return "databank:" in Path(os.path.join(s, "rat01.yaml")).read_text()

        rc, out = page()
        check("a session without the key is shown as flat, each group with its file count",
              rc == 0 and out.startswith("layout: flat") and "group 1: .  (4 files)" in out and "group 2: .  (4 files)" in out, out)
        rc, out = page("preview:units")
        check("Preview lists the moves",
              rc == 0 and "rat01.spk.stderiv.2 -> units/" in out and "dry run: 8 files" in out, out)
        check("NEGATIVE CONTROL: Preview changed nothing (the files in place, no key in the session file)",
              len(flat()) == 8 and not nested() and not key(), (flat(), nested()))
        rc, out = page("migrate:units")
        check("Move the files: every group's files are under units/, the recording stays, the key is written, the page shows units",
              rc == 0 and not flat() and len(nested()) == 8 and os.path.isfile(os.path.join(s, "rat01.dat")) and key()
              and out.rstrip().endswith("layout: units") and "8 files moved" in out, out + str(nested()))
        rc, out = page("migrate:flat")
        check("back to flat: every file is back in the session directory",
              rc == 0 and len(flat()) == 8 and not nested() and out.rstrip().endswith("layout: flat"), out)

        # a refusal: a file already where one would go
        dest = os.path.join(s, "units", "probe_0001", "spk_group_0001")
        os.makedirs(dest, exist_ok=True)
        Path(os.path.join(dest, "rat01.clu.stderiv.1")).write_text("other")
        rc, out = page("migrate:units")
        check("a refusal is shown: a file already at a destination, nothing moved, exit 2",
              rc == 2 and len(flat()) == 8 and "rat01.clu.stderiv.1" in out and out.rstrip().endswith("layout: flat"), out)

        rc, out = page("explode")
        check("NEGATIVE CONTROL: an action the page does not have is said (exit 2)",
              rc == 2 and "not an action of this page" in out, out)
        bare = dict(env, PATH=os.pathsep.join(p for p in os.environ.get("PATH", "").split(os.pathsep)
                                              if not os.path.isfile(os.path.join(p, "ndm_databank"))))
        rc, out = page(env=bare)
        check("NEGATIVE CONTROL: without ndm_databank on PATH the page says so (exit 2)",
              rc == 2 and "ndm_databank was not found" in out and "layout: ?" in out, out)

    print("OK (0 failures)" if not fails else f"FAILED ({fails} failures)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
