#!/usr/bin/env python3
"""Parameter profiles (tools/parameter_profiles.yaml): named sets of values
the Pipeline tab's inspector offers in a drop-down.

  - the generated files are up to date and the profiles name parameters of
    the palette; NEGATIVE CONTROL: a profile that sets an unknown parameter,
    and one that sets other parameters than its neighbours, are found;
  - Detect Spikes has standard, cmstd and cmstd-hybrid, and the values the
    template gives a new node are those of cmstd-hybrid (the default: hybrid
    arms, raw re-centring); NEGATIVE CONTROL: with one value changed it is no
    profile;
  - in the tab (ndmanager --pipeline-links profile:<node>=<name>): choosing a
    profile fills in every value of it, the drop-down then shows it, and a
    value typed afterwards makes it "custom"; the tab and match() agree on
    every profile; standard empties the stderiv options, and a file saved
    then holds none of them;
  - NEGATIVE CONTROL: a name that is no profile is refused, and a node of a
    plugin without profiles has no drop-down.

The tab's part needs the ndmanager binary (NDMANAGER_BIN, set by ctest, else
on PATH) and Qt's offscreen platform; SKIPPED without them.
"""
import copy
import os
import re
import shutil
import subprocess
import sys
import tempfile

import yaml
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
TOOLS = os.path.join(ROOT, "src", "ndmanager", "tools")
sys.path.insert(0, TOOLS)
import parameter_profiles as pp        # noqa: E402
import pipeline_script_defs as gen     # noqa: E402

fails = 0


def check(what, ok, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    if not ok and detail:
        print("        " + str(detail)[-1500:].replace("\n", "\n        "))
    fails += not ok


def node_defaults(plugin):
    """What a new node of the plugin starts with, as generated."""
    text = Path(os.path.join(ROOT, "src", "ndmanager", "src", "pipelinescriptdefs.inc")).read_text(encoding="utf-8")
    m = re.search(r'^\{ "%s", .*?(?=^\{ "|\Z)' % re.escape(plugin), text, re.S | re.M)
    return dict(re.findall(r'\{\s*"(\w+)", "([^"]*)", "(?:Optional|Mandatory)"', m.group(0)))


def main():
    profiles = pp.load()
    r = subprocess.run([sys.executable, os.path.join(TOOLS, "pipeline_script_defs.py"), "--check"],
                       capture_output=True, text=True)
    check("the generated files are up to date", r.returncode == 0, r.stdout + r.stderr)
    params = {m[0]: [n for n, *_ in gen.template_entries().get(m[0], [])] for m in gen.META if not m[6]}
    check("the profiles name plugins and parameters of the palette", not pp.problems(profiles, params),
          pp.problems(profiles, params))
    bad = copy.deepcopy(profiles)
    bad["ndm_detectspikes"][0]["set"]["noSuchParameter"] = "1"
    found = pp.problems(bad, params)
    check("NEGATIVE CONTROL: an unknown parameter, and a profile that sets other parameters than the rest, are found",
          any("no parameter noSuchParameter" in b for b in found) and any("other parameters" in b for b in found), found)

    det = profiles.get("ndm_detectspikes", [])
    dflt = node_defaults("ndm_detectspikes")
    check("Detect Spikes has standard, cmstd and cmstd-hybrid", [p["name"] for p in det] == ["standard", "cmstd", "cmstd-hybrid"])
    check("a new Detect Spikes node has the values of cmstd-hybrid (hybrid arms, raw re-centring)",
          pp.match(det, lambda k: dflt.get(k, "")) == "cmstd-hybrid" and dflt.get("detectArms") == "hybrid"
          and dflt.get("recenterMode") == "raw", dflt)
    check("NEGATIVE CONTROL: with one value changed it is no profile",
          pp.match(det, lambda k: "1.31" if k == "thresholdFactor" else dflt.get(k, "")) == "")

    nd = os.environ.get("NDMANAGER_BIN") or shutil.which("ndmanager")
    if not nd or not os.path.isfile(nd):
        print("  [SKIP] the Pipeline tab (ndmanager not found)")
        print("OK (0 failures)" if not fails else f"FAILED ({fails} failures)")
        return 1 if fails else 0

    graph = ("nodes:\n  - {id: n1, type: ndm_start}\n"
             "  - {id: n4, type: ndm_detectspikes, params: {method: sdiff, thresholdFactor: '2', refractoryPeriod: '25'}}\n"
             "  - {id: n5, type: ndm_extractspikes}\n"
             "edges:\n  - {from: n1, to: n4}\n  - {from: n4, to: n5}\nloops: []\n")
    with tempfile.TemporaryDirectory() as d:
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen", HOME=d)
        src, out = os.path.join(d, "in.pipeline"), os.path.join(d, "out.pipeline")
        Path(src).write_text(graph)

        def tab(*edits):
            r = subprocess.run([nd, "--pipeline-links", src, *edits, "save:" + out], capture_output=True,
                               text=True, env=env, timeout=120)
            shown = [x.split(" ", 2)[2] for x in r.stdout.splitlines() if x.startswith("profile: ")]
            saved = {}
            if r.returncode == 0:
                saved = {n["id"]: n.get("params") or {} for n in yaml.safe_load(Path(out).read_text())["nodes"]}
            return r.returncode, shown, saved, r.stderr

        rc, shown, saved, err = tab("inspect:n4")
        check("a node whose values are those of no profile shows custom", rc == 0 and shown == ["custom"], (shown, err))
        for p in det:
            rc, shown, saved, err = tab(f"profile:n4={p['name']}", "inspect:n4")
            have = saved.get("n4", {})
            want = {k: v for k, v in p["set"].items() if v}
            check(f"{p['name']}: every value is filled in, the drop-down shows it, the tab and match() agree",
                  rc == 0 and shown == [p["name"]] and all(have.get(k) == v for k, v in want.items())
                  and pp.match(det, lambda k, have=have: have.get(k, "")) == p["name"] and have.get("refractoryPeriod") == "25",
                  (shown, have, err))
        rc, shown, saved, err = tab("profile:n4=cmstd-hybrid", "profile:n4=standard", "inspect:n4")
        left = [k for k in ("thresholdNoise", "detectArms", "recenterMode", "recenterHalfWidth",
                            "recenterTopChannels", "dedupSamples") if saved.get("n4", {}).get(k)]
        check("standard after cmstd-hybrid: the stderiv options are emptied, the saved file holds none",
              rc == 0 and shown == ["standard"] and not left and saved["n4"].get("method") == "standard", (left, err))
        rc, shown, saved, err = tab("profile:n4=cmstd", "inspect:n4", "type:n4.thresholdFactor=1.1", "inspect:n4")
        check("a value typed after choosing a profile makes it custom", rc == 0 and shown == ["cmstd", "custom"], (shown, err))
        rc, _, _, err = tab("profile:n4=nosuch")
        check("NEGATIVE CONTROL: a name that is no profile is refused", rc != 0 and "no such profile" in err, err)
        rc, shown, _, err = tab("inspect:n5")
        rc2, _, _, err2 = tab("profile:n5=standard")
        check("NEGATIVE CONTROL: a node of a plugin without profiles has no drop-down",
              rc == 0 and shown == [] and rc2 != 0, (shown, err2))

    print("OK (0 failures)" if not fails else f"FAILED ({fails} failures)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
