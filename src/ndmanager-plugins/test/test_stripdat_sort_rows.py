#!/usr/bin/env python3
"""
A sort that is not of the group's rows stops the strip; it is not a reason to subtract every spike.

process_subtractspikes used to answer a .clu of another length than the .res (and one it could not
read, and one that was named but not there) with a warning and "raw waveform fallback": every detected
spike of the group was then taken out with its stored window -- the artifact and unsorted clusters
and the reserved ones too -- and the run ended with exit 0.  In a pipeline run that is the outcome
ndm_stripdat's allowNoClusters: no exists to stop.  A stage with added rows (formats/addedrows.md:
Klusters' Add Residual Spikes as Clusters, fiber-kit's fiber-pursue) is such a sort: its .clu labels
the group's rows and the rows it added.

The engine (the recording of test_subtractspikes_pairfit, 15 % of the spikes in cluster 1):
  1. a .clu with more entries, with fewer, one that cannot be read and one that is not there each stop
     the run with a message that says what is wrong; no output is written, and with --in-place the
     input is as it was, under its own name.
     NEGATIVE CONTROLS: the group's own .clu subtracts the units and leaves cluster 1's spikes sample
     for sample; '-' in its place still subtracts every spike (the old outcome, asked for).

ndm_stripdat (the session of test_stripdat_raw_spk, in place):
  2. a stage with added rows is refused by name, however the step came to it: named (cluStage), taken
     from the fiber-kit profile's last step, or recorded as the curated sort.  The recording is as it was.
     NEGATIVE CONTROLS: without its index the same file reaches process_subtractspikes, which stops on
     its length; a stage of the group's rows runs.
"""
import os
import struct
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
SCRIPT = PF.SCRIPT
fails = 0


def check(ok, what, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    if not ok and detail:
        print("        " + str(detail).replace("\n", "\n        ")[-1500:])
    fails += not ok


def engine(d, clu, out, *flags, inp="s.dat"):
    """Run the engine on group 1 with `clu` as the spec's sort ('-' or a path); (exit, text, output or None)."""
    spec = f"{d}/s.res.1:{d}/s.spk.1:{clu}:0,1,2,3:{PF.NS}:{PF.PEAK + 1}:-:-"
    p = subprocess.run([sys.executable, SCRIPT, "-n", str(PF.NCH), "-s", str(PF.SR), "--subtraction-mode", "model",
                        *flags, f"{d}/{inp}", f"{d}/{out}", spec], capture_output=True, text=True)
    y = None
    if os.path.exists(f"{d}/{out}"):
        y = np.fromfile(f"{d}/{out}", np.int16).reshape(-1, PF.NCH).astype(np.float64)
    return p.returncode, p.stdout + p.stderr, y


def engine_checks(d):
    xi, times, lab, *_ = PF.recording(7, partners=False)
    x0 = xi.reshape(-1, PF.NCH).astype(np.float64)
    noise = np.random.default_rng(1).random(times.size) < 0.15
    lab = lab.copy()
    lab[noise] = 1
    n = times.size
    xi.tofile(f"{d}/s.dat")
    times.astype(np.int64).tofile(f"{d}/s.res.1")
    np.stack([xi[r - PF.PEAK:r - PF.PEAK + PF.NS] for r in times]).tofile(f"{d}/s.spk.1")

    def clu(name, ids):
        np.concatenate([[4], ids]).astype(np.int32).tofile(f"{d}/{name}")
        return f"{d}/{name}"

    def at(rows):
        return np.concatenate([np.arange(t - PF.PEAK, t - PF.PEAK + PF.NS) for t in times[rows]])

    def rms(y, rows):
        return float(np.sqrt((y[at(rows)] ** 2).mean()))

    own = clu("s.clu.1", lab)
    longer = clu("s.clu.1.longer", np.concatenate([lab, np.full(5, 2)]))
    shorter = clu("s.clu.1.shorter", lab[:-5])
    Path(f"{d}/s.clu.1.broken").write_bytes(b"\x04\x00")
    cases = (("with 5 entries more than the group has spikes", longer, f"has {n + 5} entries"),
             ("with 5 entries fewer", shorter, f"has {n - 5} entries"),
             ("that cannot be read", f"{d}/s.clu.1.broken", "cannot be read as a .clu"),
             ("that is named but not there", f"{d}/s.clu.1.none", "not found"))
    how = "'-' in its place subtracts every spike"          # every message names the way to ask for no clusters
    for k, (what, path, said) in enumerate(cases):
        rc, out, y = engine(d, path, f"bad{k}.dat")
        check(rc != 0 and y is None and said in out and how in out,
              f"a .clu {what}: the run stops (exit {rc}), says so and writes no output", out[-700:])
    # in place: the input is not moved before the sorts are read
    work = f"{d}/work.dat"
    xi.tofile(work)
    rc, out, _ = engine(d, longer, "work-s1.dat", "--in-place", inp="work.dat")
    same = os.path.exists(work) and np.array_equal(np.fromfile(work, np.int16), xi.ravel())
    check(rc != 0 and same and not os.path.exists(f"{d}/work-s1.dat") and not os.path.exists(f"{d}/work-s1.dat.partial"),
          "--in-place: the input is as it was, under its own name; no output, no .partial", out[-700:])

    w = at(noise)
    rc, out, y = engine(d, own, "own.dat")
    ok = rc == 0 and y is not None
    check(ok and np.array_equal(y[w], x0[w]) and rms(y, ~noise) < 0.5 * rms(x0, ~noise),
          f"NEGATIVE CONTROL: the group's own .clu: cluster 1's {int(noise.sum())} spikes are left sample for sample, the "
          f"units are subtracted ({rms(x0, ~noise):.0f} -> {rms(y, ~noise) if ok else 0:.0f})", out[-700:])
    rc, out, y = engine(d, "-", "none.dat")
    ok = rc == 0 and y is not None
    check(ok and rms(y, noise) < 0.05 * rms(x0, noise) and "no .clu" in out,
          f"NEGATIVE CONTROL: '-' in its place still subtracts every spike (cluster 1's: {rms(x0, noise):.0f} -> "
          f"{rms(y, noise) if ok else 0:.0f})", out[-700:])


def strip(d, params, upstream=T.UP):
    Path(f"{d}/n11.params").write_text("program: ndm_stripdat\n" + "".join(f"{k}\t{v}\n" for k, v in params.items()))
    Path(f"{d}/n11.upstream").write_text(upstream)
    env = dict(T.ENV, NDM_NODE="n11@r1", NDM_ROUND="1", NDM_NODE_PARAMS=f"{d}/n11.params",
               NDM_UPSTREAM_PARAMS=f"{d}/n11.upstream")
    r = subprocess.run(["bash", os.path.join(SCRIPTS, "ndm_stripdat"), "s-e"], cwd=d,
                       capture_output=True, text=True, env=env)
    return r.returncode, r.stdout + r.stderr


def wrapper_checks(d):
    x0, times, raw, _ = T.session(d)
    raw.tofile(f"{d}/s-e.spk.standard.1")
    n = times.size
    before = Path(f"{d}/s-e.dat").read_bytes()
    lab = np.fromfile(f"{d}/s-e.clu.stderiv.1.fc_cluster", np.int32)[1:]
    # stage `pursue`: the group's rows and 5 rows it added, with its index (formats/addedrows.md)
    np.r_[lab.max() + 1, lab, np.full(5, 2)].astype(np.int32).tofile(f"{d}/s-e.clu.stderiv.1.pursue")
    index = f"{d}/s-e.addrows.1.pursue"
    Path(index).write_bytes(b"NSAR" + struct.pack("<Iqq", 1, n, 5) + np.arange(n, n + 5, dtype="<i8").tobytes())
    Path(f"{d}/fk-pursue.yaml").write_text("pipeline:\n  - {stage: fiber-cluster, name: cluster, out: fc_cluster}\n"
                                           "  - {stage: fiber-pursue, name: pursue, in: fc_cluster, out: pursue}\n")
    base = dict(method="stderiv", subtractionMode="model", naming="lineage", inPlace="auto", autoStrip="false")

    def untouched():
        return (os.path.exists(f"{d}/s-e.dat") and Path(f"{d}/s-e.dat").read_bytes() == before
                and not os.path.exists(f"{d}/s-es1.dat") and not os.path.exists(f"{d}/s-es1.dat.partial"))

    def refused(rc, out):
        return rc == 11 and "stage with added rows" in out and "s-e.addrows.1.pursue" in out and untouched()

    rc, out = strip(d, dict(base, cluStage="pursue"))
    check(refused(rc, out), "a stage with added rows named as cluStage: refused by name, the recording as it was", out[-900:])
    rc, out = strip(d, base, upstream="program: ndm_fiber-kit\nprofile\tcluster\nprofileFile\tfk-pursue.yaml\n")
    check(refused(rc, out) and "the stage fk-pursue.yaml ends with" in out,
          "... taken from the fiber-kit profile's last step (a group not saved while the gate waited): refused", out[-900:])
    lin = subprocess.run([sys.executable, os.path.join(SCRIPTS, "ndm_lineage"), "curate", "s-e", "--group", "1",
                          "--files", "s-e", "--stage", "pursue", "--gate", "n10@r1"], cwd=d, capture_output=True,
                         text=True, env=T.ENV)
    rc, out = strip(d, base)
    check(lin.returncode == 0 and refused(rc, out) and "curated sort recorded in the lineage" in out,
          "... recorded as the curated sort (that stage curated in Klusters): refused", lin.stdout + lin.stderr + out[-900:])

    os.remove(index)
    rc, out = strip(d, dict(base, cluStage="pursue"))
    check(rc != 0 and f"has {n + 5} entries" in out and "stage with added rows" not in out and untouched(),
          "NEGATIVE CONTROL: without its index the same file reaches process_subtractspikes, which stops on its length",
          out[-900:])
    rc, out = strip(d, dict(base, cluStage="fc_cluster"))
    made = os.path.exists(f"{d}/s-es1.dat")
    y = np.fromfile(f"{d}/s-es1.dat", np.int16).reshape(-1, 4).astype(np.float64) if made else x0
    w = np.concatenate([np.arange(t - 10, t + 10) for t in times])
    r0, r1 = float(np.sqrt((x0[w] ** 2).mean())), float(np.sqrt((y[w] ** 2).mean()))
    check(rc == 0 and made and not os.path.exists(f"{d}/s-e.dat") and r1 < 0.5 * r0,
          f"NEGATIVE CONTROL: a stage of the group's rows runs, in place ({r0:.0f} -> {r1:.0f} at the spikes)", out[-900:])


def main():
    import importlib.util
    if importlib.util.find_spec("scipy") is None or importlib.util.find_spec("yaml") is None:
        print("test_stripdat_sort_rows: SKIP (scipy or PyYAML not installed)")
        return 0
    with tempfile.TemporaryDirectory() as d:
        engine_checks(d)
    with tempfile.TemporaryDirectory() as d:
        wrapper_checks(d)
    print("test_stripdat_sort_rows:", "PASS" if not fails else f"{fails} FAILED")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
