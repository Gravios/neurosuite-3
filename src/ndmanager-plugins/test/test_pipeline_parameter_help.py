#!/usr/bin/env python3
"""Hover help of the parameters in the Pipeline tab's inspector.

  - every parameter of every plugin of the palette has a section in its
    plugin's help (the text the hover help shows); NEGATIVE CONTROL: the
    check finds a parameter whose section is taken away;
  - in the tab (ndmanager --pipeline-links help:<node>.<param>): the help of
    a field starts with the parameter's name, whether it is mandatory and what
    a new node starts with, then the help text; a parameter read only under a
    setting of another one says so, and one that follows an earlier step says
    which; no line is wider than 80 characters;
  - NEGATIVE CONTROL: two parameters do not share one text, and a parameter
    the node does not have is refused.

The tab's part needs the ndmanager binary (NDMANAGER_BIN, set by ctest, else
on PATH) and Qt's offscreen platform; SKIPPED without them.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
SRC = os.path.join(ROOT, "src", "ndmanager", "src")
fails = 0


def check(what, ok, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    if not ok and detail:
        print("        " + str(detail)[-1500:].replace("\n", "\n        "))
    fails += not ok


def catalog():
    text = Path(os.path.join(SRC, "parametercatalog.inc")).read_text(encoding="utf-8")
    return {(m.group(1), m.group(2)): m.group(3) for m in re.finditer(
        r'\{ "([\w-]+)", "([\w.]+)", "(?:[^"\\]|\\.)*", "\w+", (?:true|false),\s*"((?:[^"\\]|\\.)*)" \}', text)}


def palette():
    text = Path(os.path.join(SRC, "pipelinescriptdefs.inc")).read_text(encoding="utf-8")
    return [(m.group(1), n) for m in re.finditer(r'^\{ "([\w-]+)", .*?(?=^\{ "|\Z)', text, re.S | re.M)
            for n in re.findall(r'\{\s*"([\w.]+)", "[^"]*", "(?:Optional|Mandatory)"', m.group(0))]


def main():
    cat, pal = catalog(), palette()
    def missing(c):
        return [f"{p}.{n}" for p, n in pal if not c.get((p, n))]
    check(f"every parameter of the palette has a help section ({len(pal)} parameters)",
          len(pal) > 300 and not missing(cat), missing(cat)[:20])
    less = dict(cat)
    less[("ndm_detectspikes", "detectArms")] = ""
    check("NEGATIVE CONTROL: a parameter whose section is taken away is found",
          missing(less) == ["ndm_detectspikes.detectArms"])

    nd = os.environ.get("NDMANAGER_BIN") or shutil.which("ndmanager")
    if not nd or not os.path.isfile(nd):
        print("  [SKIP] the Pipeline tab (ndmanager not found)")
        print("OK (0 failures)" if not fails else f"FAILED ({fails} failures)")
        return 1 if fails else 0
    graph = ("nodes:\n  - {id: n1, type: ndm_start}\n  - {id: n4, type: ndm_detectspikes}\n"
             "  - {id: n5, type: ndm_extractspikes, params: {method: stderiv}}\n  - {id: n6, type: ndm_pca}\n"
             "  - {id: n7, type: ndm_fiber-kit}\n"
             "edges:\n  - {from: n1, to: n4}\n  - {from: n4, to: n5}\n  - {from: n5, to: n6}\n  - {from: n6, to: n7}\nloops: []\n")
    with tempfile.TemporaryDirectory() as d:
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen", HOME=d)
        src = os.path.join(d, "in.pipeline")
        Path(src).write_text(graph)

        def tip(*what):
            r = subprocess.run([nd, "--pipeline-links", src, *[f"help:{w}" for w in what]], capture_output=True,
                               text=True, env=env, timeout=120)
            return r.returncode, [x[6:] for x in r.stdout.splitlines() if x.startswith("help: ") or x == "help:"], r.stderr

        rc, t, err = tip("n4.thresholdFactor")
        check("a field's help: the name, mandatory or optional, what a new node starts with, then the help text",
              rc == 0 and t and t[0].startswith("thresholdFactor") and "mandatory" in t[0] and "starts with 1.3" in t[0]
              and any("baseline noise level" in x for x in t), "\n".join(t) + err)
        rc, t, err = tip("n4.detectArms")
        check("a parameter read only under a setting of another one says so",
              rc == 0 and any("hybrid adds a second detection pass" in x for x in t)
              and any(x.startswith("Read when method is") for x in t), "\n".join(t) + err)
        check("no line of it is wider than 80 characters", t and max(len(x) for x in t) <= 80, max(t, key=len))
        rc, t, err = tip("n6.method")
        check("a parameter that follows an earlier step names that step, under its help",
              rc == 0 and any("waveform domain the PCA" in x for x in t)
              and any("Extract Spikes before this step gives stderiv" in x for x in t), "\n".join(t) + err)
        rc, t, err = tip("n7.profile")
        rc2, t2, _ = tip("n7.intrachunk.cos_thr")
        check("fiber-kit's parameters have help too (profile, an intrachunk knob)",
              rc == 0 and rc2 == 0 and any("configuration is written from that profile" in " ".join(t) for _ in [0])
              and any("FK_INTRA_COS_THR" in x for x in t2), "\n".join(t + t2) + err)
        check("NEGATIVE CONTROL: the two texts are not one text", t[2:] != t2[2:] and len(t) > 2 and len(t2) > 2)
        rc, t, err = tip("n4.noSuchParameter")
        check("NEGATIVE CONTROL: a parameter the node does not have is refused", rc != 0, err)

    print("OK (0 failures)" if not fails else f"FAILED ({fails} failures)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
