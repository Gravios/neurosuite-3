#!/usr/bin/env python3
"""Klusters opens a cleaned round's files: a signal base <session>-<lineage> (ndm_lineage.md).

ndm_stripdat writes round 2's recording as rat01-es1 (rat01 with EMG and round 1's units removed),
and every product of it takes that base: rat01-es1.fil, rat01-es1.clu.<method>.<g>.  The session's
parameters stay in rat01.yaml; rat01-es1.yaml is at most a link to it, and need not be there.
Klusters looked for rat01-es1.yaml only.

The session of session.py written under the signal base u-es1, with the parameter file as u.yaml:

  - Klusters opens u-es1.clu.standard.1: the parameter file read is u.yaml, the session base
    u-es1 (the round's own files), and a realign of cluster 2 (which reads the YAML and the .fil)
    gives what the same session under the plain name u gives;
  - with u-es1.yaml a link to u.yaml (as ndm_lineage ensure-yaml makes it), the same;
  - NEGATIVE CONTROL: a session named u-es1 with a real u-es1.yaml of its own (and no u.yaml) reads
    its own file;
  - NEGATIVE CONTROL: without u.yaml (no root) the round is not a signal base: no parameter file is
    found, and the document does not open.
"""
import os
import shutil
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import session as S        # noqa: E402
import run as R            # noqa: E402

fails = 0


def check(ok, what, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    if not ok and detail:
        print("        " + str(detail)[-1500:])
    fails += not ok


def as_signal_base(d, name="u", sig="u-es1", link=False, keep_own=False):
    """Rename the session's files from <name>.* to <sig>.*; the YAML stays <name>.yaml."""
    for f in os.listdir(d):
        if f.startswith(name + ".") and not f.endswith(".yaml"):
            os.rename(os.path.join(d, f), os.path.join(d, sig + f[len(name):]))
    if keep_own:
        os.rename(os.path.join(d, name + ".yaml"), os.path.join(d, sig + ".yaml"))
    elif link:
        os.symlink(name + ".yaml", os.path.join(d, sig + ".yaml"))


def dump_and_realign(klusters, clu, d):
    rep = R.run(klusters, clu, [{"dump": True}, {"realign": 2}, {"save": True}], d, autoRenumber=False)
    dump = next((x["dump"] for x in rep.get("results", []) if "dump" in x), {})
    return rep, dump


def main():
    klusters = R.binary()
    if not klusters:
        return R.skip_without_binary()
    root = tempfile.mkdtemp(prefix="sigbase_")
    try:
        plain, sig, linked, own, noroot = (os.path.join(root, x) for x in ("plain", "sig", "linked", "own", "noroot"))
        for d in (plain, sig, linked, own, noroot):
            os.makedirs(d)
            S.make_session(d, "u")
        as_signal_base(sig)
        as_signal_base(linked, link=True)
        as_signal_base(own, keep_own=True)
        as_signal_base(noroot)
        os.remove(os.path.join(noroot, "u.yaml"))

        _, dp = dump_and_realign(klusters, os.path.join(plain, "u.clu.standard.1"), plain)
        rep, ds = dump_and_realign(klusters, os.path.join(sig, "u-es1.clu.standard.1"), sig)
        check(ds.get("parameterFile") == os.path.join(sig, "u.yaml") and ds.get("sessionBase") == os.path.join(sig, "u-es1"),
              "u-es1.clu: the parameter file is the root's u.yaml, the session base the round's u-es1",
              {k: ds.get(k) for k in ("parameterFile", "sessionBase")} or rep.get("stderr", "")[-800:])
        same = all(np.array_equal(np.fromfile(os.path.join(plain, f"u.{t}.standard.1"), np.uint8),
                                  np.fromfile(os.path.join(sig, f"u-es1.{t}.standard.1"), np.uint8)) for t in ("res", "spk"))
        check(dp.get("parameterFile") and same, "a realign there gives what the plain session gives (.res, .spk)")

        rep, dl = dump_and_realign(klusters, os.path.join(linked, "u-es1.clu.standard.1"), linked)
        check(os.path.realpath(dl.get("parameterFile") or "/x") == os.path.join(linked, "u.yaml"),
              "with u-es1.yaml a link to u.yaml: the same file", dl.get("parameterFile") or rep.get("stderr", "")[-800:])

        rep, do = dump_and_realign(klusters, os.path.join(own, "u-es1.clu.standard.1"), own)
        check(do.get("parameterFile") == os.path.join(own, "u-es1.yaml"),
              "NEGATIVE CONTROL: a session named u-es1 with its own real u-es1.yaml reads it",
              do.get("parameterFile") or rep.get("stderr", "")[-800:])

        rep, dn = dump_and_realign(klusters, os.path.join(noroot, "u-es1.clu.standard.1"), noroot)
        check(not dn.get("parameterFile") or not os.path.exists(dn.get("parameterFile")),
              "NEGATIVE CONTROL: without u.yaml the round is no signal base: no parameter file found",
              dn or rep.get("stderr", "")[-800:])
    finally:
        shutil.rmtree(root, ignore_errors=True)
    print("test_signal_base: " + ("PASS" if not fails else "FAIL") + f" ({fails} failed)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
