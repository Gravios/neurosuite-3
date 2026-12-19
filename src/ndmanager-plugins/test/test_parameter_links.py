#!/usr/bin/env python3
"""Parameters that follow an earlier step (tools/parameter_links.yaml).

A parameter that names what an earlier step of the pipeline wrote follows that
step's parameter in ndmanager's Pipeline tab.

  - the generated files (parameterlinks.inc, doc/ndmanager/parameter-links.md)
    are up to date, and every link names plugins and parameters of the palette;
    NEGATIVE CONTROL: a link to a parameter the plugin does not have is found;
  - the Pipeline tab resolves every link as parameter_links.py does
    (ndmanager --pipeline-links against resolve()), on graphs with two
    extractions, rows, a super-sampled extraction, an alias step, a step the
    value is not followed through, and steps that disagree;
  - a change goes to the nodes behind that agreed with it, through a chain,
    and a super-sampling factor goes into the token;
    NEGATIVE CONTROL: a node that had another value keeps it;
  - Detect Spikes' method is not followed by Extract Spikes;
  - a node connected behind another takes its value when its own was never
    chosen; NEGATIVE CONTROL: a chosen value stays, and is reported as differing;
  - "follow" takes the value of the step before;
  - the inspector marks a parameter that follows (←) and one that differs (≠,
    with an arrow that takes the value); a value typed into a field goes to
    the nodes behind and the tab names them; NEGATIVE CONTROL: no arrow on a
    field that follows;
  - loading and saving alone changes no parameter (NEGATIVE CONTROL: after an
    edit the saved file does differ).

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
TOOLS = os.path.join(ROOT, "src", "ndmanager", "tools")
sys.path.insert(0, TOOLS)
import parameter_links as pl           # noqa: E402
import pipeline_script_defs as gen     # noqa: E402

fails = 0


def check(what, ok, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    if not ok and detail:
        print("        " + str(detail)[-1500:].replace("\n", "\n        "))
    fails += not ok


TWO = """nodes:
  - {id: n1, type: ndm_start, pos: [40, 60]}
  - {id: n3, type: ndm_hipass, pos: [40, 240]}
  - {id: n4, type: ndm_detectspikes, pos: [280, 240]}
  - {id: n5, type: ndm_extractspikes, pos: [520, 200]}
  - {id: n6, type: ndm_extractspikes, pos: [520, 320], params: {method: stderiv_C5}}
  - {id: n7, type: ndm_pca, pos: [800, 200]}
  - {id: n8, type: ndm_pca, pos: [800, 320]}
  - {id: n9, type: ndm_klustakwik, pos: [1060, 200]}
  - {id: n10, type: ndm_fiber-kit, pos: [1060, 320]}
  - {id: n11, type: ndm_stripdat, pos: [1300, 260]}
  - {id: n12, type: ndm_autoklusta, pos: [1300, 100], params: {outCluExt: auto2}}
  - {id: n13, type: ndm_refeaturize, pos: [1300, 400], params: {method: sdiff}}
edges:
  - {from: n1, to: n3}
  - {from: n3, to: n4}
  - {from: n4, to: n5}
  - {from: n4, to: n6}
  - {from: n5, to: n7}
  - {from: n6, to: n8}
  - {from: n7, to: n9}
  - {from: n7, to: n10}
  - {from: n8, to: n10}
  - {from: n10, to: n11}
loops: []
"""

ROWS = """nodes:
  - {id: n1, type: ndm_start, pos: [40, 60]}
  - {id: n4, type: ndm_detectspikes, pos: [280, 240], params: {inputExtension: dat}}
  - id: n5
    type: ndm_extractspikes
    pos: [520, 240]
    params: {method: '', supersample: '4'}
    rows: [{method: standard}, {method: ' stderiv_C5 , standard_U2'}]
  - {id: n6, type: ndm_pca, pos: [800, 180], params: {method: standard_U4}}
  - {id: n7, type: ndm_pca, pos: [800, 300], params: {method: stderiv}}
  - {id: n8, type: ndm_pca, pos: [800, 400]}
  - {id: n9, type: ndm_klustakwik, pos: [1060, 260]}
  - {id: n10, type: ndm_extractspikes_stderiv, pos: [520, 500]}
  - {id: n11, type: ndm_alignspikes, pos: [800, 500], params: {method: stderiv}}
  - {id: n12, type: ndm_decomposecollisions, pos: [1060, 500]}
  - {id: n13, type: ndm_setupgroups, pos: [40, 500], params: {probeLibrary: /probes}}
  - {id: n14, type: ndm_localise, pos: [1300, 500]}
  - {id: n15, type: ndm_refeaturize, pos: [1060, 100], params: {extra: 'true'}}
edges:
  - {from: n1, to: n13}
  - {from: n13, to: n4}
  - {from: n4, to: n5}
  - {from: n5, to: n6, row: 1}
  - {from: n5, to: n7, row: 2}
  - {from: n5, to: n8}
  - {from: n6, to: n9}
  - {from: n7, to: n9}
  - {from: n4, to: n10}
  - {from: n10, to: n11}
  - {from: n11, to: n12}
  - {from: n12, to: n14}
  - {from: n6, to: n15}
loops: []
"""


def defaults():
    """{plugin: {parameter: the value a new node starts with}}, as generated."""
    text = Path(os.path.join(ROOT, "src", "ndmanager", "src", "pipelinescriptdefs.inc")).read_text(encoding="utf-8")
    out = {}
    for m in re.finditer(r'^\{ "([\w-]+)", "[^"]*", "[^"]*", "\w*", "\w*",(.*?)(?=^\{ "|\Z)', text, re.S | re.M):
        out[m.group(1)] = dict(re.findall(r'\{\s*"(\w+)", "([^"]*)", "(?:Optional|Mandatory)"', m.group(2)))
    return out


def expected(text, links, dflt):
    """The lines ndmanager --pipeline-links prints for a pipeline file."""
    import yaml
    doc = yaml.safe_load(text)
    nodes = {n["id"]: {"type": n["type"], "params": {k: str(v) for k, v in (n.get("params") or {}).items()},
                       "rows": [{k: str(v) for k, v in r.items()} for r in n.get("rows") or []]}
             for n in doc["nodes"]}
    edges = [(e["from"], e["to"], int(e.get("row", 0))) for e in doc.get("edges") or []]
    lines = []
    for nid, n in nodes.items():
        for link in links:
            if link["plugin"] != n["type"]:
                continue
            st = pl.resolve(link, nid, nodes, edges, dflt)
            own = pl.normal(n["params"].get(link["param"], "") or dflt[n["type"]].get(link["param"], ""))
            tail = {"follows": "follows " + ",".join(st["sources"]),
                    "differs": f"differs {','.join(st['sources'])} ({st['value']})",
                    "unclear": f"unclear {','.join(st['sources'])} ({'|'.join(st['values'])})",
                    "open": "open"}[st["state"]]
            lines.append(f"{nid} {n['type']} {link['param']}={own} {tail}")
    return sorted(lines)


def main():
    links = pl.load()
    dflt = defaults()

    r = subprocess.run([sys.executable, os.path.join(TOOLS, "pipeline_script_defs.py"), "--check"],
                       capture_output=True, text=True)
    check("the generated files are up to date", r.returncode == 0, r.stdout + r.stderr)
    params = {m[0]: [n for n, *_ in gen.template_entries().get(m[0], [])] for m in gen.META if not m[6]}
    aliases = [m[0] for m in gen.META if m[6]]
    check(f"{len(links)} linked parameters name plugins and parameters of the palette",
          len(links) >= 15 and not pl.problems(links, params, aliases), pl.problems(links, params, aliases))
    broken = [dict(links[0], param="noSuchParameter")] + links[1:]
    check("NEGATIVE CONTROL: a link to a parameter the plugin does not have is found",
          any("noSuchParameter" in b for b in pl.problems(broken, params, aliases)))

    # resolve(), by hand
    exp_two = expected(TWO, links, dflt)
    def has(lines, line):
        return line in lines
    check("a PCA follows the extraction before it; one with another value differs",
          has(exp_two, "n7 ndm_pca method=standard follows n5")
          and has(exp_two, "n8 ndm_pca method=standard differs n6 (stderiv_C5)"), exp_two)
    check("the method is not followed through ndm_fiber-kit; nothing before a node leaves it open",
          has(exp_two, "n11 ndm_stripdat method= open")
          and has(exp_two, "n13 ndm_refeaturize method=sdiff open"), exp_two)
    exp_rows = expected(ROWS, links, dflt)
    check("rows: an edge from a row follows that row; the main port of a node whose rows differ is unclear",
          has(exp_rows, "n6 ndm_pca method=standard_U4 follows n5")
          and has(exp_rows, "n7 ndm_pca method=stderiv differs n5 (stderiv_C5_U4,standard_U2)")
          and has(exp_rows, "n8 ndm_pca method=standard unclear n5 (standard_U4|stderiv_C5_U4,standard_U2)"),
          exp_rows)
    check("two steps equally near that disagree are unclear; an alias step stands for its method",
          has(exp_rows, "n9 ndm_klustakwik method=standard unclear n6,n7 (standard_U4|stderiv)")
          and has(exp_rows, "n11 ndm_alignspikes method=stderiv follows n10"), exp_rows)

    nd = os.environ.get("NDMANAGER_BIN") or shutil.which("ndmanager")
    if not nd or not os.path.isfile(nd):
        print("  [SKIP] the Pipeline tab (ndmanager not found)")
        print("OK (0 failures)" if not fails else f"FAILED ({fails} failures)")
        return 1 if fails else 0

    with tempfile.TemporaryDirectory() as d:
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen", HOME=d)

        said = []            # what the inspector showed in the last run

        def tab(text, *edits):
            src = os.path.join(d, "in.pipeline")
            Path(src).write_text(text)
            r = subprocess.run([nd, "--pipeline-links", src, *edits], capture_output=True, text=True,
                               env=env, timeout=120)
            lines = r.stdout.splitlines()
            said.clear()
            said.extend(x for x in lines if x.startswith(("row: ", "notice: ")))
            return (r.returncode, [x[5:] for x in lines if x.startswith("set: ")],
                    sorted(x for x in lines if not x.startswith(("set: ", "row: ", "notice: "))), r.stderr)

        for name, text, exp in (("two extractions", TWO, exp_two), ("rows and aliases", ROWS, exp_rows)):
            rc, _, got, err = tab(text)
            check(f"the tab resolves the links as parameter_links.py does: {name} ({len(exp)} parameters)",
                  rc == 0 and got == exp and len(exp) >= 10,
                  "\n".join(sorted(set(got) ^ set(exp))) + err)

        rc, sets, got, err = tab(TWO, "set:n5.method=sdiff")
        check("a change goes to the nodes behind that agreed with it, through the chain",
              rc == 0 and sets == ["PCA method = sdiff", "KiloKlustaKwik method = sdiff"]
              and has(got, "n9 ndm_klustakwik method=sdiff follows n7"), (sets, got, err))
        check("NEGATIVE CONTROL: the PCA behind the other extraction, which differed, keeps its value",
              has(got, "n8 ndm_pca method=standard differs n6 (stderiv_C5)"), got)
        rc, sets, got, err = tab(TWO, "set:n6.method=stderiv_C4")
        check("NEGATIVE CONTROL: a change of what a node differed from sets nothing",
              rc == 0 and sets == [] and has(got, "n8 ndm_pca method=standard differs n6 (stderiv_C4)"), (sets, got))
        rc, sets, got, err = tab(TWO, "set:n5.supersample=4")
        check("a super-sampling factor goes into the token the nodes behind follow",
              rc == 0 and sets == ["PCA method = standard_U4", "KiloKlustaKwik method = standard_U4"], (sets, err))
        rc, sets, got, err = tab(TWO, "set:n4.method=stderiv", "set:n4.inputExtension=dat")
        check("Detect Spikes: its method is not followed by Extract Spikes, its inputExtension is",
              rc == 0 and sets == ["Extract Spikes inputExtension = dat", "Extract Spikes inputExtension = dat"]
              and has(got, "n7 ndm_pca method=standard follows n5"), (sets, got, err))

        rc, sets, got, err = tab(TWO, "follow:n8.method")
        check("follow takes the value of the step before",
              rc == 0 and has(got, "n8 ndm_pca method=stderiv_C5 follows n6"), (got, err))
        rc, _, _, err = tab(TWO, "follow:n7.method")
        check("NEGATIVE CONTROL: follow on a parameter that follows already is refused", rc != 0, err)

        rc, sets, got, err = tab(TWO, "connect:n8>n11", "connect:n12>n11", "connect:n6>n13")
        check("a node connected behind another takes what it gives when its own value was never chosen",
              rc == 0 and "Strip DAT method = standard" in sets and "Strip DAT cluStage = auto2" in sets
              and has(got, "n11 ndm_stripdat cluStage=auto2 follows n12"), (sets, got, err))
        check("NEGATIVE CONTROL: a chosen value stays on a new connection, and is reported as differing",
              not any("Re-featurize" in s for s in sets)
              and has(got, "n13 ndm_refeaturize method=sdiff differs n6 (stderiv_C5)"), (sets, got))

        # the inspector: a value typed into a field, and the arrow of one that differs
        rc, _, got, err = tab(TWO, "inspect:n8", "type:n5.method=sdiff", "inspect:n7", "take:n8.method", "inspect:n8")
        rows = [x for x in said if x.startswith("row: ") and " METHOD " in x]
        check("the inspector marks a parameter that follows and one that differs, with the arrow on that one",
              rc == 0 and len(rows) == 3
              and rows[0].startswith("row: n8 METHOD ≠ |  | arrow shown | Extract Spikes before this step gives stderiv_C5")
              and rows[1].startswith("row: n7 METHOD ← | sdiff | arrow hidden | Follows Extract Spikes")
              and rows[2].startswith("row: n8 METHOD ← | stderiv_C5 | arrow hidden"), "\n".join(said) + err)
        check("a value typed into a field goes to the nodes behind, and the tab says which",
              any(x.startswith("notice: ") and "PCA method = sdiff" in x and "KiloKlustaKwik method = sdiff" in x
                  for x in said) and has(got, "n9 ndm_klustakwik method=sdiff follows n7"), "\n".join(said))
        rc, _, _, err = tab(TWO, "take:n7.method")
        check("NEGATIVE CONTROL: a field that follows has no arrow to take", rc != 0, err)

        a, b, c = (os.path.join(d, x) for x in ("a.pipeline", "b.pipeline", "c.pipeline"))
        tab(TWO, "save:" + a)
        subprocess.run([nd, "--pipeline-links", a, "save:" + b], capture_output=True, env=env, timeout=120)
        check("loading and saving alone changes no parameter",
              os.path.isfile(a) and Path(a).read_text() == Path(b).read_text()
              and "method: 'stderiv_C5'" in Path(a).read_text() and Path(a).read_text().count("method:") == 2,
              Path(a).read_text() if os.path.isfile(a) else "no file")
        tab(TWO, "set:n5.method=sdiff", "save:" + c)
        check("NEGATIVE CONTROL: after an edit the saved file holds the followed values",
              os.path.isfile(c) and Path(c).read_text() != Path(a).read_text() and Path(c).read_text().count("method: 'sdiff'") == 4,
              Path(c).read_text() if os.path.isfile(c) else "no file")

    print("OK (0 failures)" if not fails else f"FAILED ({fails} failures)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
