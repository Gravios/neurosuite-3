#!/usr/bin/env python3
"""Klusters opens a session in the units databank layout.

In a units session (databank.hpp; doc/ndmanager-plugins/formats/databank.md) a group's files are in
units/probe_<PPPP>/spk_group_<GGGG>/ and the session-wide ones -- the .yaml, .fil, .dat -- three levels
up.  Klusters opens the group's .clu there, reads the parameters from the session's YAML and re-cuts
waveforms from the session's .fil.

The session of session.py, twice: flat, and moved to units by ndm_databank migrate, with a DECOY in the
group's directory -- a .fil of zeros, where a flat-minded reader would look for the recording.

  - the dump of the units session: its session base and parameter file at the top, layout units, and
    the plugin context's %base (the session's) and %groupbase (the group directory's);
  - a realign of cluster 2, saved, in each: the units session's .res, .spk and .fet are those of the
    flat one (read from the session's .fil and YAML), and they are written in the group's directory;
  - NEGATIVE CONTROL: the flat session with the decoy as its .fil: the realign refuses (Klusters checks
    the stored .spk against the recording it would cut from), so a units realign that read the group
    directory's decoy would not have run;
  - a session YAML naming a layout version this build does not know: the session is not opened, and
    the error says which.
"""
import os
import shutil
import subprocess
import sys
import tempfile

import numpy as np
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import session as S                       # noqa: E402
import run as R                           # noqa: E402

DATABANK = os.path.normpath(os.path.join(HERE, "..", "..", "..", "ndmanager-plugins", "scripts", "ndm_databank"))
GROUP_DIR = os.path.join("units", "probe_0001", "spk_group_0001")
fails = 0


def check(ok, what, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what + ("" if ok else f"\n        {detail}"))
    fails += not ok


def realign(klusters, clu, d):
    rep = R.run(klusters, clu, [{"realign": 2}, {"save": True}], d,
                realignFromAnySpace=True, autoRealign=False, autoMatrices=False)
    done = next((x for x in rep.get("results", []) if "realignDone" in x), {})
    return rep, done


def outputs(gd, name="u"):
    return {t: Path(os.path.join(gd, f"{name}.{t}.standard.1")).read_bytes() for t in ("res", "spk", "fet")}


def main():
    klusters = R.skip_without_binary()
    with tempfile.TemporaryDirectory() as root:
        flat, units, decoy = (os.path.join(root, x) for x in ("flat", "units", "decoy"))
        for d in (flat, units, decoy):
            os.makedirs(d)
            S.make_session(d, "u")
        # the units session: moved by ndm_databank, a zero .fil (the decoy) in the group's directory
        r = subprocess.run([sys.executable, DATABANK, "migrate", os.path.join(units, "u")], capture_output=True, text=True)
        gd = os.path.join(units, GROUP_DIR)
        check(r.returncode == 0 and os.path.isfile(os.path.join(gd, "u.clu.standard.1"))
              and os.path.isfile(os.path.join(units, "u.fil")) and not os.path.exists(os.path.join(units, "u.clu.standard.1")),
              "ndm_databank migrate: the group's files under units/probe_0001/spk_group_0001/", r.stdout + r.stderr)
        n = os.path.getsize(os.path.join(units, "u.fil"))
        with open(os.path.join(gd, "u.fil"), "wb") as fh:
            fh.write(b"\0" * n)

        # where Klusters says the session is
        rep = R.run(klusters, os.path.join(gd, "u.clu.standard.1"), [{"dump": True}], units)
        dump = next((x["dump"] for x in rep.get("results", []) if "dump" in x), {})
        check(dump.get("layout") == "units" and dump.get("sessionBase") == os.path.join(units, "u")
              and dump.get("parameterFile") == os.path.join(units, "u.yaml")
              and dump.get("pluginBase") == os.path.join(units, "u")
              and dump.get("pluginGroupBase") == os.path.join(gd, "u"),
              "the units session: session base and YAML at the top, plugin %base the session's, %groupbase the group's",
              {k: dump.get(k) for k in ("layout", "sessionBase", "parameterFile", "pluginBase", "pluginGroupBase")}
              or rep.get("stderr", "")[-800:])

        # a realign, saved, in each
        _, df = realign(klusters, os.path.join(flat, "u.clu.standard.1"), flat)
        _, du = realign(klusters, os.path.join(gd, "u.clu.standard.1"), units)
        of, ou = outputs(flat), outputs(gd)
        res0 = S.read_res(os.path.join(decoy, "u.res.standard.1"))
        moved = int(np.count_nonzero(S.read_res(os.path.join(flat, "u.res.standard.1")) != res0))
        check(df.get("realignDone") is True and du.get("realignDone") is True and moved > 0,
              "the realign of cluster 2 ran in both and moved spikes", {"flat": df, "units": du, "moved": moved})
        check(of == ou, "the units session's saved .res, .spk and .fet are the flat one's (the session's .fil and YAML)",
              {t: of[t] == ou[t] for t in of})
        check(not any(f.endswith(".standard.1") for f in os.listdir(units)),
              "the units session's group files are written in the group's directory, none at the top",
              sorted(os.listdir(units)))

        # NEGATIVE CONTROL: the decoy as the flat session's .fil gives another .spk
        shutil.copyfile(os.path.join(gd, "u.fil"), os.path.join(decoy, "u.fil"))
        shutil.copyfile(os.path.join(gd, "u.fil"), os.path.join(decoy, "u.dat"))
        _, dd = realign(klusters, os.path.join(decoy, "u.clu.standard.1"), decoy)
        check(dd.get("realignDone") is not True and "raw source verification FAILED" in dd.get("log", ""),
              "NEGATIVE CONTROL: with the decoy (zeros) as the recording, the realign refuses (the .spk is not "
              "from it) -- so the units realign that ran read the session's .fil, not the group directory's",
              dd.get("log", "")[-400:])

        # a layout version not known: not opened, and said
        y = os.path.join(units, "u.yaml")
        text = Path(y).read_text()
        with open(y, "w") as fh:
            fh.write(text.replace("databank: {layout: units, version: 1}", "databank: {layout: units, version: 9}"))
        rep = R.run(klusters, os.path.join(gd, "u.clu.standard.1"), [{"dump": True}], units)
        said = rep.get("stderr", "") + str(rep.get("error", "")) + str(rep.get("results", ""))
        dump = next((x["dump"] for x in rep.get("results", []) if "dump" in x), {})
        check(not dump.get("clu") and "version 9 is not known" in said,
              "a layout version not known: the session is not opened, and the error says which",
              {"rc": rep.get("rc"), "said": said[-600:]})
    print("FAILED" if fails else "PASSED", f"({fails} failure(s))" if fails else "")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
