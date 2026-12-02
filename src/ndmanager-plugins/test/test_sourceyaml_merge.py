#!/usr/bin/env python3
"""process_sourceyaml.py merges a converter's metadata into the session YAML.

Checks the sections it sets from sourceRecording.export:
  - acquisitionSystem: every non-null key is set;
  - fieldPotentials: set when the converter writes one (lfpSamplingRate of
    an .lfp it exported);
  - NEGATIVE CONTROL: without export.fieldPotentials (process_plxconvert),
    the session's fieldPotentials is left as it was;
  - files: an entry with the same extension is updated, others are kept.

Needs PyYAML only.  Exits nonzero on failure (repo test convention).
"""
import os
import subprocess
import sys
import tempfile
from pathlib import Path

import yaml

HERE = os.path.dirname(os.path.abspath(__file__))
MERGE = os.path.join(HERE, "..", "scripts", "process_sourceyaml.py")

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

    print("OK (0 failures)" if not fails else f"FAILED ({fails} failures)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
