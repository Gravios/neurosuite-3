#!/usr/bin/env python3
"""The programs that create or rewrite a session YAML, and its databank key.

  * process_aomconvert writes a new session YAML: it names the layout -- units in an empty
    directory, flat in one that already holds a group file of the session (s.clu.1) -- and the
    session schema 1.1; ndm_resolve_io reads the layout back, and PyYAML reads the whole file;
  * process_setupgroups and process_sourceyaml.py rewrite an existing YAML: the key survives, in
    flow or block form, and still reads as units;
  * process_setupgroups refuses new groups that would put a group whose files are in
    units/probe_0001/spk_group_0001/ under another probe (they would be left behind), and a
    session in a layout it does not know; it writes nothing then.  The same probe, an empty
    group directory and a flat session are written.

process_aomconvert is given a synthetic AlphaOmega .mat (HDF5, made with h5py); that part is
SKIPPED without h5py or the binary (PROCESS_AOMCONVERT_BIN from ctest, else PATH).
"""
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.normpath(os.path.join(HERE, "..", "scripts"))
sys.path.insert(0, SCRIPTS)
import ndm_resolve_io as nio  # noqa: E402

try:
    import yaml
except ImportError:
    print("SKIPPED: PyYAML not installed")
    sys.exit(0)

fails = 0


def check(ok, what, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what + ("" if ok else "\n        " + str(detail)))
    fails += not ok


def make_mat(path, n_ch=8, n=2000):
    import h5py
    import numpy as np
    with h5py.File(path, "w") as f:
        for c in range(1, n_ch + 1):
            name = "CRAW_%03d" % c
            f[name] = (np.arange(n, dtype=np.int16) % 97 + c).reshape(1, n)
            for k, v in (("_KHz", 20.0), ("_BitResolution", 0.25), ("_Gain", 20.0),
                         ("_TimeBegin", 0.0), ("_TimeEnd", n / 20000.0)):
                f[name + k] = np.array([[v]])


def aomconvert(td):
    exe = os.environ.get("PROCESS_AOMCONVERT_BIN") or shutil.which("process_aomconvert")
    try:
        import h5py  # noqa: F401
    except ImportError:
        print("  skip: h5py not installed; process_aomconvert not run")
        return
    if not exe or not os.path.isfile(exe):
        print("  skip: process_aomconvert not found")
        return
    mat = os.path.join(td, "rec.mat")
    make_mat(mat)
    for name, pre, want in (("new", [], "units"), ("old", ["s.clu.1"], "flat")):
        d = os.path.join(td, name)
        os.makedirs(d)
        for f in pre:
            open(os.path.join(d, f), "w").close()
        r = subprocess.run([exe, "-g", "4", mat, os.path.join(d, "s")], capture_output=True, text=True, timeout=120)
        text = Path(os.path.join(d, "s.yaml")).read_text() if os.path.isfile(os.path.join(d, "s.yaml")) else ""
        doc = yaml.safe_load(text) if text else {}
        s = nio.session_of_base(os.path.join(d, "s"))
        check(r.returncode == 0 and ("databank: {layout: %s, version: 1}" % want) in text
              and doc.get("databank") == {"layout": want, "version": 1}
              and str((doc.get("parameters") or {}).get("version")) == "1.1"
              and s.ok and s.layout.name == want,
              "process_aomconvert in a directory %s: the YAML says %s, schema 1.1" %
              ("holding s.clu.1" if pre else "with no group files", want),
              (r.returncode, r.stderr[-500:], text[:400]))


YAML = """parameters:
  version: '1.1'
  creator: test
%sacquisitionSystem: {nBits: 16, nChannels: 4, samplingRate: 20000}
probes:
  - probeId: 0
    probeFile: p.probe
    channelOffset: 0
"""
TETRODE = os.path.normpath(os.path.join(HERE, "..", "..", "nphys-data", "src", "probes", "general", "tetrode.probe"))


def rewriters(td):
    for form, key in (("flow", "databank: {layout: units, version: 1}\n"),
                      ("block", "databank:\n  layout: units\n  version: 1\n")):
        d = os.path.join(td, "sg_" + form)
        os.makedirs(d)
        with open(os.path.join(d, "s.yaml"), "w") as fh:
            fh.write(YAML % key)
        shutil.copyfile(TETRODE, os.path.join(d, "p.probe"))
        r = subprocess.run([sys.executable, os.path.join(SCRIPTS, "process_setupgroups.py"),
                            "--param-file", os.path.join(d, "s.yaml")], capture_output=True, text=True, timeout=60)
        doc = yaml.safe_load(Path(os.path.join(d, "s.yaml")).read_text())
        s = nio.session_of_base(os.path.join(d, "s"))
        check(r.returncode == 0 and doc.get("databank") == {"layout": "units", "version": 1}
              and s.ok and s.layout.name == "units"
              and len((doc.get("spikeDetection") or {}).get("channelGroups") or []) == 1,
              "process_setupgroups rewrites the YAML (key in %s form): the key survives" % form,
              (r.returncode, r.stdout[-300:], r.stderr[-500:]))

        meta = os.path.join(d, "s.plexon.yaml")
        with open(meta, "w") as fh:
            fh.write("sourceRecording:\n  header: {comment: test}\n"
                     "  export: {sessionFiles: [{extension: dat, samplingRate: 20000}]}\n")
        r = subprocess.run([sys.executable, os.path.join(SCRIPTS, "process_sourceyaml.py"),
                            "--param-file", os.path.join(d, "s.yaml"), "--meta", meta],
                           capture_output=True, text=True, timeout=60)
        doc = yaml.safe_load(Path(os.path.join(d, "s.yaml")).read_text())
        s = nio.session_of_base(os.path.join(d, "s"))
        check(r.returncode == 0 and doc.get("databank") == {"layout": "units", "version": 1}
              and "sourceRecording" in doc and s.ok and s.layout.name == "units",
              "process_sourceyaml.py merges the Plexon metadata (key in %s form): the key survives" % form,
              (r.returncode, r.stderr[-500:]))


def setup(d, key, probe_id, files=()):
    os.makedirs(d)
    with open(os.path.join(d, "s.yaml"), "w") as fh:
        fh.write((YAML % key).replace("probeId: 0", "probeId: %d" % probe_id))
    shutil.copyfile(TETRODE, os.path.join(d, "p.probe"))
    for f in files:
        os.makedirs(os.path.dirname(os.path.join(d, f)), exist_ok=True)
        with open(os.path.join(d, f), "w") as fh:
            fh.write(f)
    before = Path(os.path.join(d, "s.yaml")).read_text()
    r = subprocess.run([sys.executable, os.path.join(SCRIPTS, "process_setupgroups.py"),
                        "--param-file", os.path.join(d, "s.yaml"), "--overwrite", "true"],
                       capture_output=True, text=True, timeout=60)
    return r, before, Path(os.path.join(d, "s.yaml")).read_text()


def stranding(td):
    """New groups that would move a group with files in a units session to another probe."""
    key = "databank: {layout: units, version: 1}\n"
    g1 = "units/probe_0001/spk_group_0001/s.clu.standard.1"
    # the probe of group 1 becomes id 1 (probe_0002) while its files are in probe_0001
    r, before, after = setup(os.path.join(td, "strand"), key, 1, [g1])
    check(r.returncode == 1 and "group 1's files are in units/probe_0001/spk_group_0001/" in r.stderr
          and "probe_0002/spk_group_0001/" in r.stderr and after == before
          and os.path.isfile(os.path.join(td, "strand", g1)),
          "process_setupgroups refuses groups that move group 1, with files, to another probe; YAML untouched",
          (r.returncode, r.stderr[-600:]))
    # the same probe: nothing is left behind
    r, before, after = setup(os.path.join(td, "same"), key, 0, [g1])
    check(r.returncode == 0 and after != before, "the same probe for a group with files: written", r.stderr[-400:])
    # a probe change with no files there yet, and a flat session with files at the top
    r, _, _ = setup(os.path.join(td, "empty"), key, 1, ["units/probe_0001/spk_group_0001/.keep"])
    check(r.returncode == 0, "another probe for a group whose directory holds none of its files: written", r.stderr[-400:])
    r, _, _ = setup(os.path.join(td, "flat"), "", 1, ["s.clu.standard.1"])
    check(r.returncode == 0, "a flat session with group files: written (nothing to strand)", r.stderr[-400:])
    # a layout not known: nothing written
    r, before, after = setup(os.path.join(td, "unknown"), "databank: {layout: units, version: 9}\n", 0)
    check(r.returncode == 1 and "version 9" in r.stderr and after == before,
          "a layout version not known: process_setupgroups writes nothing", r.stderr[-400:])


def main():
    td = tempfile.mkdtemp()
    try:
        aomconvert(td)
        rewriters(td)
        stranding(td)
    finally:
        shutil.rmtree(td, ignore_errors=True)
    print("FAILED" if fails else "PASSED", f"({fails} failure(s))" if fails else "")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
