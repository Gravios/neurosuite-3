#!/usr/bin/env python3
"""ndm_xml2yaml converts a Klusters plugin descriptor to the YAML descriptor Klusters reads.

Klusters no longer reads XML descriptors (src/klusters/docs/PLUGIN_API.md §3); it names this
converter for one it finds.

  * both shapes: root <parameter> with <program> and a sibling <klusters> (Klusters' own), and root
    <program> with <klusters> inside (fiber-kit's);
  * every field as Klusters reads it -- name, value (as its text: 0.125, 4.0, '' kept), status,
    type/min/max/step, choices (the empty 'unset' entry kept), the parameter help, the program help
    with its line breaks, and kind / input / command / consumes / produces / integration / selection;
  * a value that YAML would misread is quoted: %variant, @CONFIG@, true, a ':';
  * entities come out as the characters (&lt;base&gt; -> <base>);
  * OUTPUT defaults to PLUGIN.yaml beside it;
  * NEGATIVE CONTROL: a session parameter file (root <parameters>) is still converted as a session.
"""
import os
import subprocess
import sys
import tempfile

import yaml

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, "..", "scripts", "ndm_xml2yaml")
fails = 0


def check(ok, what, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what + ("" if ok else f"\n        {detail}"))
    fails += not ok


SIBLING = """<?xml version='1.0'?>
<parameter>
 <program>
  <n>fiber-refiber</n>
  <parameters>
   <parameter><n>variant</n><value>stderiv</value><status>Optional</status></parameter>
   <parameter><n>min-cos</n><value>0.85</value><status>Optional</status></parameter>
   <parameter><n>snr</n><value>4.0</value><status>Optional</status></parameter>
   <parameter><n>out-tag</n><value></value><status>Mandatory</status></parameter>
   <parameter><n>flag</n><value>true</value><status>Optional</status></parameter>
   <parameter><n>ratio</n><value>a: b</value><status>Optional</status></parameter>
  </parameters>
  <help>Group the atoms (&lt;base&gt;.clc) into fibers.

Engine: the fiber-kit 'fiber-refiber' console script.</help>
 </program>
 <klusters>
  <kind>refiber</kind>
  <consumes>base   group</consumes>
  <produces>triple</produces>
  <integration>hierarchy-reload</integration>
  <selection>none</selection>
 </klusters>
</parameter>
"""

INSIDE = """<?xml version="1.0" encoding="UTF-8"?>
<!-- a comment -->
<program>
  <n>fiber-kit-manifold</n>
  <parameters>
    <parameter>
      <n>profile</n><value></value><status>Optional</status><type>choice</type>
      <choices>|base|exp</choices><help>A shipped profile.</help>
    </parameter>
    <parameter>
      <n>window</n><value>0.125</value><status>Optional</status><type>real</type>
      <min>0.05</min><max>1</max><step>0.05</step><help>Two
lines.</help>
    </parameter>
    <parameter><n>config</n><value>@KLUSTERS_CONFIG@</value><status>Optional</status><type>path</type></parameter>
    <parameter><n>method</n><value>%variant</value><status>Optional</status></parameter>
  </parameters>
  <help>Fit the field manifold.</help>
  <klusters>
    <kind>recluster</kind>
    <input>subsession</input>
    <produces>triple</produces>
    <integration>refine</integration>
    <selection>clusters</selection>
    <command>fk run %group --session %base
      --final-clu %final %params</command>
  </klusters>
</program>
"""

SESSION = """<?xml version='1.0'?>
<parameters creator="ndManager-1.2.1" version="1.0">
 <acquisitionSystem><nBits>16</nBits><nChannels>4</nChannels><samplingRate>20000</samplingRate></acquisitionSystem>
</parameters>
"""


def convert(d, name, text):
    x = os.path.join(d, name + ".xml")
    with open(x, "w") as fh:
        fh.write(text)
    r = subprocess.run([sys.executable, TOOL, x], capture_output=True, text=True)
    y = os.path.join(d, name + ".yaml")
    with open(y) as fh:
        raw = fh.read()
    return r, raw, yaml.load(raw, Loader=yaml.BaseLoader)       # every scalar as its text


with tempfile.TemporaryDirectory() as d:
    r, raw, doc = convert(d, "fiber-refiber", SIBLING)
    check(r.returncode == 0 and "Klusters plugin descriptor" in r.stdout, "root <parameter>: converted as a descriptor", r.stdout + r.stderr)
    prog, kl = doc["program"], doc["klusters"]
    check(prog["name"] == "fiber-refiber" and list(doc) == ["program", "klusters"], "program name, the two blocks", str(doc)[:200])
    vals = {p["name"]: (p["value"], p["status"]) for p in prog["parameters"]}
    check(vals == {"variant": ("stderiv", "Optional"), "min-cos": ("0.85", "Optional"), "snr": ("4.0", "Optional"),
                   "out-tag": ("", "Mandatory"), "flag": ("true", "Optional"), "ratio": ("a: b", "Optional")},
          "values as their text (4.0 stays 4.0, '' kept), statuses", str(vals))
    check(prog["help"] == "Group the atoms (<base>.clc) into fibers.\n\nEngine: the fiber-kit 'fiber-refiber' console script.",
          "program help: line breaks kept, entities decoded", repr(prog["help"]))
    check(kl == {"kind": "refiber", "consumes": "base group", "produces": "triple",
                 "integration": "hierarchy-reload", "selection": "none"}, "the sibling <klusters> block", str(kl))

    r, raw, doc = convert(d, "fiber-kit-manifold", INSIDE)
    prog, kl = doc["program"], doc["klusters"]
    ps = {p["name"]: p for p in prog["parameters"]}
    check(ps["profile"]["choices"] == ["", "base", "exp"] and ps["profile"]["type"] == "choice"
          and ps["profile"]["help"] == "A shipped profile.", "choices with the empty 'unset' entry, type, help", str(ps["profile"]))
    w = ps["window"]
    check((w["value"], w["min"], w["max"], w["step"], w["help"]) == ("0.125", "0.05", "1", "0.05", "Two\nlines."),
          "real with min/max/step, a two-line parameter help", str(w))
    check(ps["config"]["value"] == "@KLUSTERS_CONFIG@" and ps["method"]["value"] == "%variant"
          and '"@KLUSTERS_CONFIG@"' in raw and '"%variant"' in raw, "@ and % values quoted, read back as written", str(ps["method"]))
    check(kl == {"kind": "recluster", "input": "subsession", "produces": "triple", "integration": "refine",
                 "selection": "clusters", "command": "fk run %group --session %base --final-clu %final %params"},
          "<klusters> inside <program>, command on one line", str(kl))
    check(prog["help"] == "Fit the field manifold.", "program help", repr(prog["help"]))
    check(os.path.isfile(os.path.join(d, "fiber-kit-manifold.xml")), "the XML is left as it was")

    # NEGATIVE CONTROL: a session file is converted as a session
    r, raw, doc = convert(d, "s", SESSION)
    check("program" not in doc and doc.get("acquisitionSystem", {}).get("nChannels") == "4"
          and "descriptor" not in r.stdout, "a session parameter file is converted as a session", raw[:200])

print("PASSED" if not fails else f"FAILED ({fails})")
sys.exit(1 if fails else 0)
