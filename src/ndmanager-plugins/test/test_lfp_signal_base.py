#!/usr/bin/env python3
"""
ndm_lfp on a signal base resamples that base's recording: it starts no strip and removes no recording.

Without a spike-cleaned recording, ndm_lfp runs ndm_stripdat itself (subtractSpikes: auto when the
groups have spikes) and removes "the cleaned dat it made" once the .lfp is written.  That was written
for a copy, <session>-spkclean.dat.  On a signal base (rat01-e: a pipeline with the EMG removed and no
strip step) the strip works in place: rat01-e.dat became rat01-es1.dat, its .fil was retired, and the
clean-up then removed rat01-es1.dat -- the session's only cleaned recording -- with exit 0.

The session of test_stripdat_raw_spk (base s-e, one group with a sort), with the strip's settings in
the session's parameter file, as a session set up in ndmanager has them; the resampler is a stand-in
that copies its input, so the test can tell which recording was read.

  1. s-e, subtractSpikes auto: the recordings and s-e.fil are as they were, s-e.lfp is made from
     s-e.dat, the step says that no spike round is subtracted, and the lineage's newest base is s-e.
  2. s-e, subtractSpikes yes: refused, with the reason; nothing changes and no .lfp is written.
  3. After a strip step (s-es1, in place), ndm_lfp on s-es1 reads s-es1.dat and removes nothing.
  4. A base that is not the newest reads its own recording: with s-e.dat replayed beside s-es1.dat,
     ndm_lfp on s-e reads s-e.dat (it used to read s-es1.dat and write it as s-e.lfp).
  NEGATIVE CONTROL: on a session itself (no lineage) the step still runs the strip for a recording
  without spikes and removes the copy it made -- the outcome 1 to 3 would show if it happened there.
"""
import os
import stat
import subprocess
import sys
import tempfile

import numpy as np
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import test_stripdat_raw_spk as T  # noqa: E402
import test_subtractspikes_pairfit as PF  # noqa: E402

SCRIPTS = T.SCRIPTS
fails = 0
# the strip's settings as the session's parameter file holds them (the Plugins tab): what a strip started
# from another step reads
PROGRAMS = """programs:
  - name: ndm_stripdat
    parameters:
      - name: method
        value: stderiv
      - name: subtractionMode
        value: model
      - name: autoStrip
        value: 'false'
      - name: cluStage
        value: fc_cluster
"""
RESAMPLE = """#!/usr/bin/env bash
# stand-in for process_resample: the last two arguments are the input and the output
in="${@: -2:1}"; out="${@: -1}"
[ -f "$in" ] || { echo "resample stand-in: no input $in" >&2; exit 1; }
cp "$in" "$out"
"""


def check(ok, what, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    if not ok and detail:
        print("        " + str(detail).replace("\n", "\n        ")[-1500:])
    fails += not ok


def big(d):
    return sorted(f for f in os.listdir(d) if f.endswith((".dat", ".fil", ".lfp", ".partial")))


def lfp(d, env, base, subtract="auto"):
    Path(f"{d}/lfp.params").write_text(f"program: ndm_lfp\nsamplingRate\t1250\nsubtractSpikes\t{subtract}\n")
    e = dict(env, NDM_NODE="n18", NDM_NODE_PARAMS=f"{d}/lfp.params")
    e.pop("NDM_UPSTREAM_PARAMS", None)
    r = subprocess.run(["bash", os.path.join(SCRIPTS, "ndm_lfp"), base], cwd=d, capture_output=True, text=True, env=e)
    return r.returncode, r.stdout + r.stderr


def lineage(d, env, *args):
    r = subprocess.run([sys.executable, os.path.join(SCRIPTS, "ndm_lineage"), *args], cwd=d, capture_output=True,
                       text=True, env=env)
    return r.returncode, (r.stdout + r.stderr).strip()


def main():
    import importlib.util
    if importlib.util.find_spec("scipy") is None or importlib.util.find_spec("yaml") is None:
        print("test_lfp_signal_base: SKIP (scipy or PyYAML not installed)")
        return 0
    with tempfile.TemporaryDirectory() as d, tempfile.TemporaryDirectory() as bindir:
        stub = os.path.join(bindir, "process_resample")
        Path(stub).write_text(RESAMPLE)
        os.chmod(stub, os.stat(stub).st_mode | stat.S_IXUSR)
        env = dict(T.ENV, PATH=bindir + os.pathsep + T.ENV["PATH"])
        _, _, raw, _ = T.session(d)
        with open(f"{d}/s.yaml", "a") as fh:
            fh.write(PROGRAMS)
        raw.tofile(f"{d}/s-e.spk.standard.1")
        Path(f"{d}/s-e.fil").write_bytes(b"\0" * 64)              # the round's filtered recording, a stand-in
        s_dat, e_dat = Path(f"{d}/s.dat").read_bytes(), Path(f"{d}/s-e.dat").read_bytes()

        def as_before():
            return (big(d) in (["s-e.dat", "s-e.fil", "s.dat"], ["s-e.dat", "s-e.fil", "s-e.lfp", "s.dat"])
                    and Path(f"{d}/s.dat").read_bytes() == s_dat and Path(f"{d}/s-e.dat").read_bytes() == e_dat)

        rc, out = lfp(d, env, "s-e")
        made = os.path.exists(f"{d}/s-e.lfp") and Path(f"{d}/s-e.lfp").read_bytes() == e_dat
        check(rc == 0 and as_before() and made,
              "s-e, subtractSpikes auto: the recordings and s-e.fil are as they were, s-e.lfp is made from s-e.dat",
              f"{big(d)}\n{out[-900:]}")
        check("No spike round is subtracted from s-e" in out and "ndm_stripdat" in out.split("No spike round")[-1],
              "... and the step says that no spike round is subtracted and how to get an LFP without spikes", out[-900:])
        rc, cur = lineage(d, env, "current", "s")
        check(rc == 0 and os.path.basename(cur) == "s-e", "... and the lineage's newest base is still s-e", cur)

        Path(f"{d}/s-e.lfp").unlink(missing_ok=True)
        rc, out = lfp(d, env, "s-e", subtract="yes")
        check(rc != 0 and "subtractSpikes=yes on the signal base s-e" in out and as_before() and not os.path.exists(f"{d}/s-e.lfp"),
              "s-e, subtractSpikes yes: refused with the reason; nothing changes, no .lfp", f"{big(d)}\n{out[-900:]}")

        # a strip step of its own: s-e.dat becomes s-es1.dat in place, s-e.fil is retired
        Path(f"{d}/n11.params").write_text("program: ndm_stripdat\n" + "".join(
            f"{k}\t{v}\n" for k, v in dict(T.BASE, inPlace="auto", overwrite="false", cluStage="fc_cluster").items()))
        r = subprocess.run(["bash", os.path.join(SCRIPTS, "ndm_stripdat"), "s-e"], cwd=d, capture_output=True, text=True,
                           env=dict(env, NDM_NODE="n11@r1", NDM_ROUND="1", NDM_NODE_PARAMS=f"{d}/n11.params"))
        stripped = big(d) == ["s-es1.dat", "s.dat"]
        subprocess.run([sys.executable, os.path.join(SCRIPTS, "ndm_lineage"), "ensure-yaml", "s-es1"], cwd=d,
                       capture_output=True, env=env)
        s1_dat = Path(f"{d}/s-es1.dat").read_bytes() if stripped else b""
        rc, out = lfp(d, env, "s-es1")
        check(r.returncode == 0 and stripped and rc == 0 and big(d) == ["s-es1.dat", "s-es1.lfp", "s.dat"]
              and Path(f"{d}/s-es1.lfp").read_bytes() == s1_dat and s1_dat != e_dat and "No spike round" not in out,
              "after a strip step: ndm_lfp on s-es1 reads s-es1.dat and removes nothing", f"{big(d)}\n{r.stderr[-400:]}\n{out[-700:]}")

        Path(f"{d}/s-e.lfp").unlink(missing_ok=True)
        rc0, rep = lineage(d, env, "replay", "s-e")
        rc, out = lfp(d, env, "s-e")
        own = os.path.exists(f"{d}/s-e.lfp") and Path(f"{d}/s-e.lfp").read_bytes() == e_dat
        check(rc0 == 0 and rc == 0 and own and os.path.exists(f"{d}/s-es1.dat") and os.path.exists(f"{d}/s-e.dat"),
              "a base that is not the newest reads its own recording (s-e.dat, with s-es1.dat beside it)",
              f"{rep}\n{big(d)}\n{out[-700:]}")

    # NEGATIVE CONTROL: a session itself -- the strip is run from ndm_lfp and its copy removed, as before
    with tempfile.TemporaryDirectory() as d, tempfile.TemporaryDirectory() as bindir:
        stub = os.path.join(bindir, "process_resample")
        Path(stub).write_text(RESAMPLE)
        os.chmod(stub, os.stat(stub).st_mode | stat.S_IXUSR)
        env = dict(T.ENV, PATH=bindir + os.pathsep + T.ENV["PATH"])
        x, times, lab, *_ = PF.recording(7, partners=False)
        Path(f"{d}/p.yaml").write_text(T.YAML)
        x.tofile(f"{d}/p.dat")
        times.astype(np.int64).tofile(f"{d}/p.res.1")
        np.stack([x[r - PF.PEAK:r - PF.PEAK + PF.NS] for r in times]).tofile(f"{d}/p.spk.1")
        np.r_[lab.max() + 1, lab].astype(np.int32).tofile(f"{d}/p.clu.1")
        p_dat = Path(f"{d}/p.dat").read_bytes()
        rc, out = lfp(d, env, "p")
        made = os.path.exists(f"{d}/p.lfp")
        check(rc == 0 and "Running ndm_stripdat" in out and made and Path(f"{d}/p.lfp").read_bytes() != p_dat
              and big(d) == ["p.dat", "p.lfp"] and Path(f"{d}/p.dat").read_bytes() == p_dat,
              "NEGATIVE CONTROL: on a session itself the strip is run from ndm_lfp, the .lfp is made without the spikes "
              "and the copy is removed", f"{big(d)}\n{out[-900:]}")
    print("test_lfp_signal_base:", "PASS" if not fails else f"{fails} FAILED")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
