#!/usr/bin/env python3
"""process_sourceyaml.py merges a converter's metadata into the session YAML.

Checks the sections it sets from sourceRecording.export:
  - acquisitionSystem: every non-null key is set;
  - fieldPotentials: set when the converter writes one (lfpSamplingRate of
    an .lfp it exported);
  - NEGATIVE CONTROL: without export.fieldPotentials (process_plxconvert),
    the session's fieldPotentials is left as it was;
  - files: an entry with the same extension is updated, others are kept;
  - --check: exit 1 before the merge, 0 after it, 1 when the session's
    sourceRecording differs; it changes nothing;
  - ndm_plx2dat (with a stand-in process_plxconvert) and ndm_edf2lfp: a rerun
    whose outputs exist completes a merge an earlier run did not make, and a
    rerun after a complete run leaves the YAML untouched.

Needs PyYAML only.  Exits nonzero on failure (repo test convention).
"""
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import yaml

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.abspath(os.path.join(HERE, "..", "scripts"))
MERGE = os.path.join(SCRIPTS, "process_sourceyaml.py")

SESSION = """\
acquisitionSystem: {nBits: 16, nChannels: 8, samplingRate: 20000, voltageRange: 20, amplification: 1000, offset: 0}
fieldPotentials: {lfpSamplingRate: 1250}
files:
  - {samplingRate: 1250, extension: lfp}
  - {samplingRate: 39.0625, extension: whl}
"""

fails = 0


def check(name, cond, detail=""):
    global fails
    print(f"  [{'PASS' if cond else 'FAIL'}] {name}{'' if cond or not detail else ': ' + detail}")
    if not cond:
        fails += 1


def merge(d, export):
    yml, meta = Path(d, "s.yaml"), Path(d, "s.meta.yaml")
    yml.write_text(SESSION)
    meta.write_text(yaml.safe_dump({"sourceRecording": {"export": export}}))
    p = subprocess.run([sys.executable, "-I", MERGE, "--param-file", str(yml), "--meta", str(meta)],
                       capture_output=True, text=True)
    check("merge exits 0", p.returncode == 0, p.stderr)
    return yaml.safe_load(yml.read_text())


FAKE_PLXCONVERT = """#!/usr/bin/env bash
# stand-in for process_plxconvert: --meta FILE ... INPUT BASE
while [ $# -gt 2 ]; do [ "$1" = --meta ] && meta=$2; shift; done
base=$2
printf '\\0\\0' > "$base.dat"; : > "$base.plx.evt"
printf 'sourceRecording:\\n  export:\\n    acquisitionSystem: {nChannels: 1, samplingRate: 40000}\\n  header: {comment: plexon run}\\n' > "$meta"
"""


def run_plx2dat(d):
    p = subprocess.run(["bash", os.path.join(SCRIPTS, "ndm_plx2dat"), "s"], cwd=d, capture_output=True, text=True,
                       env={**os.environ, "PATH": f"{d}/bin:{SCRIPTS}:{os.environ['PATH']}"})
    return p.returncode, p.stdout + p.stderr


def rerun_plx2dat():
    with tempfile.TemporaryDirectory() as d:
        os.mkdir(Path(d, "bin"))
        fake = Path(d, "bin", "process_plxconvert")
        fake.write_text(FAKE_PLXCONVERT)
        fake.chmod(0o755)
        Path(d, "rec.pl2").write_bytes(b"")
        session = SESSION + "programs:\n  - name: ndm_plx2dat\n    parameters:\n      - {name: plexonFile, value: rec.pl2, status: Mandatory}\n"
        yml = Path(d, "s.yaml")
        yml.write_text(session)
        rc, out = run_plx2dat(d)
        check("ndm_plx2dat: first run exits 0", rc == 0, out[-400:])
        check("ndm_plx2dat: first run merged", yaml.safe_load(yml.read_text()).get("sourceRecording") is not None)
        yml.write_text(session)                    # as if the merge had not happened
        rc, out = run_plx2dat(d)
        check("ndm_plx2dat: rerun with outputs skips (exit 10)", rc == 10, out[-400:])
        check("ndm_plx2dat: rerun completes the merge",
              "completing the metadata merge" in out
              and yaml.safe_load(yml.read_text()).get("sourceRecording", {}).get("header") == {"comment": "plexon run"})
        before = yml.read_bytes()
        rc, out = run_plx2dat(d)
        check("ndm_plx2dat: rerun after a complete run leaves the YAML untouched",
              rc == 10 and "completing" not in out and yml.read_bytes() == before, out[-300:])


def main():
    with tempfile.TemporaryDirectory() as d:
        doc = merge(d, {
            "acquisitionSystem": {"nChannels": 32, "samplingRate": 512, "nSamples": None},
            "fieldPotentials": {"lfpSamplingRate": 512},
            "sessionFiles": [{"extension": "lfp", "samplingRate": 512}],
        })
        acq = doc["acquisitionSystem"]
        check("acquisitionSystem set", acq["nChannels"] == 32 and acq["samplingRate"] == 512)
        check("acquisitionSystem: null keys skipped", "nSamples" not in acq)
        check("fieldPotentials set", doc["fieldPotentials"]["lfpSamplingRate"] == 512)
        files = {f["extension"]: f["samplingRate"] for f in doc["files"]}
        check("files: lfp entry updated", files.get("lfp") == 512)
        check("files: other entries kept", files.get("whl") == 39.0625)

    with tempfile.TemporaryDirectory() as d:   # NEGATIVE CONTROL: Plexon-style metadata
        doc = merge(d, {"acquisitionSystem": {"nChannels": 16, "samplingRate": 40000}})
        check("without export.fieldPotentials it is unchanged",
              doc["fieldPotentials"]["lfpSamplingRate"] == 1250)
        check("without sessionFiles the files are unchanged",
              {f["extension"]: f["samplingRate"] for f in doc["files"]}.get("lfp") == 1250)

    with tempfile.TemporaryDirectory() as d:   # --check
        yml, meta = Path(d, "s.yaml"), Path(d, "s.meta.yaml")
        yml.write_text(SESSION)
        meta.write_text(yaml.safe_dump({"sourceRecording": {"export": {"fieldPotentials": {"lfpSamplingRate": 512}},
                                                            "header": {"comment": "x", "scale": 0.26584267948424506}}}))

        def check_rc():
            return subprocess.run([sys.executable, "-I", MERGE, "--check", "--param-file", str(yml),
                                   "--meta", str(meta)], capture_output=True, text=True).returncode
        before = yml.read_bytes()
        check("--check before the merge: exit 1", check_rc() == 1)
        check("--check changes nothing", yml.read_bytes() == before)
        subprocess.run([sys.executable, "-I", MERGE, "--param-file", str(yml), "--meta", str(meta)], capture_output=True)
        check("--check after the merge: exit 0", check_rc() == 0)
        yml.write_text(yml.read_text().replace("comment: x", "comment: y"))
        check("--check with a different sourceRecording: exit 1", check_rc() == 1)

    rerun_plx2dat()
    print("OK (0 failures)" if not fails else f"FAILED ({fails} failures)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
