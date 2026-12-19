#!/usr/bin/env python3
"""ndm_xml2yaml writes what ndmanager's YAML writer and the shared reader use.

  * numbers as the file has them: a fractional sampling rate, LFP rate and voltage range are kept
    (they used to become 0, ~ and the default 20 without a word), whole ones stay ints;
  * a value that is not a number is said on stderr, and the default written;
  * <file> entries without an extension (NeuroScope's own .xml lists one per colour slot) are left
    out, and say so; a <channelMapping> becomes channelMapping: [{original: 1.., mapped: [...]}];
  * a program parameter without a value, a program without parameters or help: the key is left out,
    as ndmanager writes them, not written as ~;
  * generalInfo is written when the XML has none, as ndmanager writes it;
  * the databank key: units for a session without group files yet; NEGATIVE CONTROL: flat when
    the directory already holds the session's group files in the flat layout;
  * the rest as before: groups as channels: [{id, skip}], spike groups, units, NeuroScope colours.
"""
import os
import subprocess
import sys
import tempfile

import yaml
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, "..", "scripts", "ndm_xml2yaml")
fails = 0


def check(ok, what, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what + ("" if ok else f"\n        {detail}"))
    fails += not ok


XML = """<?xml version='1.0'?>
<parameters creator="ndManager-1.2.1" version="1.0">
 <acquisitionSystem>
  <nBits>16</nBits><nChannels>4</nChannels><samplingRate>{rate}</samplingRate>
  <voltageRange>{vr}</voltageRange><amplification>400</amplification><offset>0</offset>
 </acquisitionSystem>
 <fieldPotentials><lfpSamplingRate>{lfp}</lfpSamplingRate></fieldPotentials>
 <files>
  <file><extension>whl</extension><samplingRate>39.0625</samplingRate></file>
  <file><extension/><samplingRate>20000</samplingRate></file>
  <file><extension>dat2</extension><samplingRate>20000</samplingRate>
   <channelMapping>
    <originalChannels><channel>2</channel><channel>3</channel></originalChannels>
    <originalChannels><channel>0</channel></originalChannels>
   </channelMapping>
  </file>
 </files>
 <anatomicalDescription><channelGroups>
  <group><channel skip="0">0</channel><channel skip="1">1</channel></group>
  <group><channel skip="0">2</channel><channel skip="0">3</channel></group>
 </channelGroups></anatomicalDescription>
 <spikeDetection><channelGroups>
  <group><channels><channel>0</channel><channel>1</channel></channels>
   <nSamples>32</nSamples><peakSampleIndex>16</peakSampleIndex><nFeatures>3</nFeatures></group>
 </channelGroups></spikeDetection>
 <programs>
  <program><name>ndm_hipass</name><parameters>
   <parameter><name>cutoff</name><value>800</value><status>Mandatory</status></parameter>
   <parameter><name>suffix</name><value></value><status>Optional</status></parameter>
  </parameters></program>
  <program><name>ndm_lfp</name></program>
 </programs>
</parameters>
"""


def convert(xml, beside=()):
    with tempfile.TemporaryDirectory() as d:
        for name in beside:
            open(os.path.join(d, name), "w").close()
        p = os.path.join(d, "s.xml")
        with open(p, "w") as f:
            f.write(xml)
        r = subprocess.run([sys.executable, TOOL, p], capture_output=True, text=True)
        y = yaml.safe_load(Path(os.path.join(d, "s.yaml")).read_text()) if r.returncode == 0 else None
        return y, r.stderr, Path(os.path.join(d, "s.yaml")).read_text() if y is not None else ""


def main():
    y, err, text = convert(XML.format(rate="32552.083", vr="2.5", lfp="1250.5"))
    a = (y or {}).get("acquisitionSystem", {})
    check(a.get("samplingRate") == 32552.083 and a.get("voltageRange") == 2.5
          and y["fieldPotentials"]["lfpSamplingRate"] == 1250.5,
          "fractional sampling rate, voltage range and LFP rate are kept", str(a))
    y2, _, _ = convert(XML.format(rate="20000.0", vr="20", lfp="1250"))
    a2 = y2["acquisitionSystem"]
    check(a2["samplingRate"] == 20000 and isinstance(a2["samplingRate"], int) and a2["voltageRange"] == 20
          and a2["amplification"] == 400, "whole numbers stay ints (20000.0 -> 20000)", str(a2))
    y3, err3, _ = convert(XML.format(rate="fast", vr="20", lfp="1250"))
    check(y3["acquisitionSystem"]["samplingRate"] == 0 and "'fast' is not a number" in err3,
          "a value that is not a number is said on stderr, and the default written", err3.strip())

    files = y["files"]
    check([f["extension"] for f in files] == ["whl", "dat2"] and files[0]["samplingRate"] == 39.0625
          and "1 <file> entry without an extension left out" in err,
          "a <file> without an extension is left out, and said; the others keep their rates", str(files))
    check(files[1].get("channelMapping") == [{"original": 1, "mapped": [2, 3]}, {"original": 2, "mapped": [0]}]
          and "channelMapping" not in files[0],
          "<channelMapping> -> channelMapping: [{original, mapped}], numbered from 1", str(files[1]))

    progs = {p["name"]: p for p in y["programs"]}
    params = {p["name"]: p for p in progs["ndm_hipass"]["parameters"]}
    check(params["cutoff"] == {"name": "cutoff", "value": 800, "status": "Mandatory"}
          and "value" not in params["suffix"] and params["suffix"]["status"] == "Optional",
          "a parameter without a value has no value key (not value: ~)", str(params))
    check(set(progs["ndm_lfp"]) == {"name"} and "help: ~" not in text and "parameters: ~" not in text,
          "a program without parameters or help has neither key", str(progs["ndm_lfp"]))
    check(y.get("generalInfo") == {"date": None, "experimenters": None, "description": None, "notes": None},
          "generalInfo is written when the XML has none", str(y.get("generalInfo")))

    check(y.get("databank") == {"layout": "units", "version": 1}
          and "databank: {layout: units, version: 1}" in text,
          "a session without group files: databank units, version 1", str(y.get("databank")))
    yf, _, _ = convert(XML.format(rate="20000", vr="20", lfp="1250"), beside=("s.dat", "s.clu.standard.1"))
    check(yf.get("databank") == {"layout": "flat", "version": 1},
          "NEGATIVE CONTROL: beside s.clu.standard.1 (flat), databank flat", str(yf.get("databank")))
    yo, _, _ = convert(XML.format(rate="20000", vr="20", lfp="1250"), beside=("other.clu.standard.1",))
    check(yo.get("databank", {}).get("layout") == "units", "another session's group files beside it do not count")

    groups = y["anatomicalDescription"]["channelGroups"]
    check(groups == [{"channels": [{"id": 0, "skip": 0}, {"id": 1, "skip": 1}]},
                     {"channels": [{"id": 2, "skip": 0}, {"id": 3, "skip": 0}]}]
          and y["spikeDetection"]["channelGroups"] == [{"channels": [0, 1], "nSamples": 32, "peakSampleIndex": 16,
                                                        "nFeatures": 3}],
          "groups and spike groups as before", str(groups))
    print("FAILED" if fails else "PASSED", f"({fails} failure(s))" if fails else "")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
