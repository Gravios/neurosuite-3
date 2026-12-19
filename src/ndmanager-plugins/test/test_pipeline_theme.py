#!/usr/bin/env python3
"""The colours of the Pipeline tab's style sheets (pipelinetheme: a sheet
names a colour, "@accent", and the palette says what it is).

  - the palette (ndmanager --pipeline-links FILE colours): every colour has a
    name of its own, a #rrggbb value and a use;
  - every colour a style sheet in the sources names is in the palette;
    NEGATIVE CONTROL: the check finds a name that is not;
  - no widget of the tab is left with a name in its sheet (ndmanager
    --pipeline-links FILE sheets): each was written out;
  - a colour of the palette is found, written out, in the sheets of the
    widgets that use it (the accent on the Run Pipeline button);
  - a colour the palette has is not also written as #rrggbb in a style sheet
    of the sources (it would not follow a change of the palette).

Needs the ndmanager binary (NDMANAGER_BIN, set by ctest, else on PATH) and
Qt's offscreen platform; SKIPPED without them.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.abspath(os.path.join(HERE, "..", "..", "ndmanager", "src"))
FILES = ["pipelinedesignerpage.cpp", "pipelineinspector.cpp", "pipelinepalette.cpp", "pipelineconsole.cpp"]
fails = 0
YAML = "generalInfo:\n  date: ~\nacquisitionSystem: {nBits: 16, nChannels: 4, samplingRate: 20000}\nprograms: []\n"
PIPELINE = ("nodes:\n  - {id: n1, type: ndm_start, pos: [40, 40]}\n"
            "  - {id: n2, type: ndm_detectspikes, pos: [300, 40], params: {method: cmstd, thresholdFactor: '1.3'}}\n"
            "edges:\n  - {from: n1, to: n2}\n")


def check(what, ok, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    if not ok and detail:
        print("        " + str(detail)[-1500:].replace("\n", "\n        "))
    fails += not ok


def sheet_arguments(text):
    """The text of every setSheet( ... ) call and of the sheets kept in constants."""
    out = []
    for m in re.finditer(r"\bsetSheet\(", text):
        depth, k, in_string = 1, m.end(), False
        while depth:
            ch = text[k]
            if in_string:
                if ch == "\\":
                    k += 1
                elif ch == '"':
                    in_string = False
            elif ch == '"':
                in_string = True
            elif ch == "(":
                depth += 1
            elif ch == ")":
                depth -= 1
            k += 1
        out.append(text[m.end():k])
    for m in re.finditer(r"\b(?:const QString|const char\*(?: const)?)\s+k?\w*(?:Style|Sheet)\s*=", text):
        out.append(text[m.end():text.index('";', m.end())])
    return out


def names_in(text):
    found = set()
    for arg in sheet_arguments(text):
        for literal in re.findall(r'"(?:[^"\\]|\\.)*"', arg):
            found |= set(re.findall(r"@([a-z]+(?:-[a-z]+)*)", literal))
    return found


def hexes_in(text):
    found = set()
    for arg in sheet_arguments(text):
        for literal in re.findall(r'"(?:[^"\\]|\\.)*"', arg):
            found |= {h.lower() for h in re.findall(r"#[0-9a-fA-F]{6}\b", literal)}
    return found


def main():
    nd = os.environ.get("NDMANAGER_BIN") or shutil.which("ndmanager")
    if not nd or not os.path.isfile(nd):
        print("test_pipeline_theme: SKIPPED (ndmanager not found)")
        return 0
    with tempfile.TemporaryDirectory() as d:
        Path(os.path.join(d, "rat01.yaml")).write_text(YAML)
        Path(os.path.join(d, "rat01.ndm.default.pipeline")).write_text(PIPELINE)
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen", HOME=d)
        r = subprocess.run([nd, "--pipeline-links", "rat01.ndm.default.pipeline", "colours", "inspect:n2", "sheets"],
                           capture_output=True, text=True, env=env, cwd=d, timeout=120)
        colours = [x[8:].split(None, 2) for x in r.stdout.splitlines() if x.startswith("colour: ")]
        sheets = [x[7:] for x in r.stdout.splitlines() if x.startswith("sheet: ")]
        palette = {c[0][1:]: c[1].lower() for c in colours if len(c) == 3}

        check("the palette: every colour has a name of its own, a #rrggbb value and a use",
              len(colours) >= 15 and len(palette) == len(colours)
              and all(re.fullmatch(r"#[0-9a-f]{6}", v) for v in palette.values())
              and len(set(palette.values())) == len(palette), r.stdout[:800] + r.stderr)

        used, written = set(), set()
        for name in FILES:
            text = Path(os.path.join(SRC, name)).read_text(encoding="utf-8")
            used |= names_in(text)
            written |= hexes_in(text)
        check("every colour a style sheet in the sources names is in the palette (%d names)" % len(used),
              len(used) >= 15 and used <= set(palette), sorted(used - set(palette)))
        planted = names_in('setSheet(w, "color:@accent;border:1px solid @no-such-colour;");')
        check("NEGATIVE CONTROL: the check finds a name that is not",
              planted - set(palette) == {"no-such-colour"}, planted)

        left = [s for s in sheets if "@" in s.split("|", 1)[1]]
        check("no widget of the tab is left with a name in its sheet (%d styled widgets)" % len(sheets),
              len(sheets) > 40 and not left, left[:3])
        run_button = [s for s in sheets if " pipelineRun " in s]
        check("a colour of the palette is found, written out, where it is used (the accent on Run Pipeline)",
              len(run_button) == 1 and palette.get("accent", "?") in run_button[0], run_button)

        twice = sorted(written & set(palette.values()))
        check("a colour the palette has is not also written as #rrggbb in a style sheet of the sources",
              not twice, twice)

    print("OK (0 failures)" if not fails else f"FAILED ({fails} failures)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
