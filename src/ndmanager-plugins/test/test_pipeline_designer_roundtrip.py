#!/usr/bin/env python3
"""
ndmanager's Pipeline tab reads and writes the run-flow parts of a pipeline
file: multi-node rows, edges from a row, a node's rounds and base, loops with
their per-round table, gates (ndmanager --pipeline-check: load, draw, save;
no window).

  - a file with all of them comes back so that ndm_start runs the same steps
    (ndm_pipeline.py plan of the original and of the saved file are equal),
    and saving the saved file again changes nothing;
  - the drawing is made (rows, loop frame);
  - repairs, each named in the warning: a loop member that is the root, or
    already in another loop, is dropped; an edge from a row the node does not
    have hangs on its main port;
  - the shipped templates/pipelines/two-round-cleaning.pipeline loads without repairs and plans the
    same steps after the round trip;
  - the template's nodes do not lie on one another, and its drawing shows the
    whole graph (nothing is cut by the right or bottom border);
    NEGATIVE CONTROL: two nodes moved onto each other are found;
  - the comment a file starts with is kept by a save (twice over); a file
    without one gets ndmanager's own header (NEGATIVE CONTROL);
  - NEGATIVE CONTROL: the comparison sees a difference -- the original with
    one round-table value changed plans differently;
  - a file named <session>.ndm.<name>.pipeline (the tab then asks `ndm status`)
    is loaded, drawn and saved without a crash when the page closes at once.

Needs the ndmanager binary (NDMANAGER_BIN, set by ctest, else on PATH) and
Qt's offscreen platform; SKIPPED without them.
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
PLAN = os.path.join(HERE, "..", "scripts", "ndm_pipeline.py")
fails = 0


def check(ok, what, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    if not ok and detail:
        print("        " + str(detail)[-1500:].replace("\n", "\n        "))
    fails += not ok


GRAPH = """nodes:
  - {id: n1, type: ndm_start, pos: [40, 60]}
  - {id: n2, type: ndm_extractemg, pos: [280, 60]}
  - {id: n3, type: ndm_hipass, pos: [40, 240]}
  - {id: n4, type: ndm_detectspikes, pos: [280, 240], params: {thresholdFactor: '4.5'}}
  - id: n5
    type: ndm_extractspikes
    pos: [520, 240]
    params: {method: ''}
    rows: [{method: standard}, {method: stderiv}]
  - {id: n6, type: ndm_pca, pos: [800, 180], params: {method: ''}}
  - {id: n7, type: ndm_pca, pos: [800, 300], params: {method: stderiv}}
  - {id: n8, type: ndm_pca, pos: [800, 400], params: {method: stderivex}}
  - {id: n9, type: ndm_klustakwik, pos: [1060, 260], rounds: '1', params: {method: ''}}
  - {id: n10, type: ndm_fiber-kit, pos: [1060, 360], rounds: '2'}
  - {id: n11, type: ndm_gate, pos: [1300, 300], params: {waitFor: 'newer:${base}.clu.*', note: 'curate ${round}'}}
  - {id: n12, type: ndm_stripdat, pos: [1300, 420], params: {round: '${round}'}, base: current}
  - {id: n13, type: ndm_lfp, pos: [1300, 600]}
edges:
  - {from: n1, to: n2}
  - {from: n2, to: n3}
  - {from: n3, to: n4}
  - {from: n4, to: n5}
  - {from: n5, to: n6}
  - {from: n5, to: n7, row: 2}
  - {from: n5, to: n8, row: 2}
  - {from: n7, to: n9}
  - {from: n7, to: n10}
  - {from: n9, to: n11}
  - {from: n10, to: n11}
  - {from: n11, to: n12}
  - {from: n12, to: n13}
loops:
  - {id: L1, rounds: 2, nodes: [n3, n4, n5, n6, n7, n8, n9, n10, n11, n12], table: {n4.thresholdFactor: ['4.5', '3.5']}}
"""


def overlaps(path_or_text):
    """Pairs of nodes whose boxes (200 x 56, plus 16 per row) intersect."""
    import yaml
    doc = yaml.safe_load(Path(path_or_text).read_text() if os.path.isfile(path_or_text) else path_or_text)
    box = {n["id"]: (n["pos"][0], n["pos"][1], 200, 56 + 16 * len(n.get("rows") or [])) for n in doc["nodes"]}
    ids = sorted(box)
    return [(a, b) for i, a in enumerate(ids) for b in ids[i + 1:]
            if box[a][0] < box[b][0] + box[b][2] and box[b][0] < box[a][0] + box[a][2]
            and box[a][1] < box[b][1] + box[b][3] and box[b][1] < box[a][1] + box[a][3]]


def cut_by_border(png, inner=False):
    """Drawn pixels (far from the background colour, in the light or the dark theme) within
    8 px of the right or bottom border; None without Pillow."""
    try:
        from PIL import Image
    except ImportError:
        return None
    im = Image.open(png).convert("RGB")
    w, h = im.size
    edge = [im.getpixel((x, y)) for x in range(w - 8, w) for y in range(h)] \
         + [im.getpixel((x, y)) for y in range(h - 8, h) for x in range(w)]
    bg = max(im.getcolors(maxcolors=1 << 24), key=lambda c: c[0])[1]      # the most frequent colour
    def far(px):
        return sum(abs(a - b) for a, b in zip(px, bg)) > 120
    if inner:        # NEGATIVE CONTROL: the same measure inside the image finds the graph
        return sum(1 for x in range(0, w - 8, 3) for y in range(0, h - 8, 3) if far(im.getpixel((x, y))))
    return sum(1 for px in edge if far(px))


def find_ndmanager():
    p = os.environ.get("NDMANAGER_BIN") or shutil.which("ndmanager")
    return p if p and os.path.isfile(p) else None


def plan(path):
    r = subprocess.run([sys.executable, PLAN, "plan", path], capture_output=True, text=True)
    return r.returncode, [json.loads(l) for l in r.stdout.splitlines()], r.stderr


def main():
    nd = find_ndmanager()
    try:
        import yaml  # noqa: F401
    except ImportError:
        nd = None
    if not nd:
        print("test_pipeline_designer_roundtrip: SKIPPED (ndmanager or PyYAML not found)")
        return 0
    env = dict(os.environ, QT_QPA_PLATFORM="offscreen")

    def run(src, dst, png=None):
        return subprocess.run([nd, "--pipeline-check", src, dst] + ([png] if png else []),
                              capture_output=True, text=True, env=env, timeout=120)

    with tempfile.TemporaryDirectory() as d:
        src, out, out2, png = (os.path.join(d, f) for f in ("in.pipeline", "out.pipeline", "out2.pipeline", "g.png"))
        Path(src).write_text(GRAPH)
        r = run(src, out, png)
        check(r.returncode == 0 and os.path.isfile(out), "load, draw and save", r.stderr)
        rc0, p0, e0 = plan(src)
        rc1, p1, e1 = plan(out)
        keys = [s["key"] for s in p0]
        check(rc0 == 0 and rc1 == 0 and p0 == p1 and len(p0) == 24,
              f"the saved file runs the same {len(p0)} steps (rows, row edges, rounds, base, loop table)",
              (e0, e1, keys))
        r = run(out, out2)
        check(r.returncode == 0 and Path(out).read_text() == Path(out2).read_text(), "saved again: the same file")
        check(os.path.getsize(png) > 20000, f"the drawing is written ({os.path.getsize(png)} bytes)")

        # repairs
        bad = GRAPH.replace("nodes: [n3, n4,", "nodes: [n1, n3, n4,") \
                   .replace("  - {from: n7, to: n9}", "  - {from: n7, to: n9, row: 3}") \
            + "  - {id: L2, rounds: 3, nodes: [n4]}\n"
        Path(src).write_text(bad)
        r = run(src, out)
        o = Path(out).read_text() if os.path.isfile(out) else ""
        check(r.returncode == 0 and "n1 (loop L1)" in r.stderr and "n4 (loop L2)" in r.stderr
              and "id: L2" not in o and "{from: n7, to: n9}" in o,
              "root and twice-placed loop members dropped and named; a row edge to a missing row on the main port",
              r.stderr)

        # the shipped two-round pipeline (templates/pipelines/two-round-cleaning.pipeline)
        tpl = os.path.join(HERE, "..", "..", "..", "templates", "pipelines", "two-round-cleaning.pipeline")
        r = run(tpl, out, png)
        rct, pt, et = plan(tpl)
        _, po, _ = plan(out)
        check(r.returncode == 0 and rct == 0 and pt == po and len(pt) == 24 and not r.stderr.strip().count("dropped"),
              f"templates/pipelines/two-round-cleaning.pipeline loads without repairs and plans its {len(pt)} steps",
              (r.stderr, et))

        # the template on the canvas: no node on another, the whole graph in the drawing
        ov = overlaps(tpl)
        check(ov == [], "the template's nodes do not lie on one another", ov)
        moved = Path(tpl).read_text().replace("pos: [1280, 340]", "pos: [1180, 360]")
        check(overlaps(moved) != [], "NEGATIVE CONTROL: a node moved onto its neighbour is found")
        cut = cut_by_border(png)
        if cut is None:
            print("  skip: the drawing is not inspected (no Pillow)")
        else:
            check(cut == 0, f"the template's drawing shows the whole graph ({cut} drawn pixels at the right/bottom border)")
            inside = cut_by_border(png, inner=True)
            check(inside > 300, f"NEGATIVE CONTROL: the same measure inside the drawing finds the graph ({inside} sampled pixels)")

        # the comment a file starts with is kept by a save
        import itertools
        head = list(itertools.takewhile(lambda ln: ln.startswith("#"), Path(tpl).read_text().splitlines()))
        saved = Path(out).read_text().splitlines()
        check(len(head) > 5 and saved[:len(head)] == head, f"the template's {len(head)} comment lines head the saved file",
              saved[:3])
        r = run(out, out2)
        again = Path(out2).read_text()
        check(r.returncode == 0 and again == Path(out).read_text(), "saved again: the comment is there once, the file the same")
        Path(src).write_text(GRAPH)
        run(src, out)
        check((Path(out).read_text().splitlines(keepends=True) or [""])[0].startswith("# neurosuite-3 pipeline file") and "Two cleaning rounds" not in Path(out).read_text(),
              "NEGATIVE CONTROL: a file without a comment gets ndmanager's own header")

        # a file ndm_start would refuse (a round table one value short): the save names the problem,
        # exit 2, when ndm_pipeline.py is on PATH -- as the Pipeline tab's notice does
        envp = dict(env, PATH=os.pathsep.join([os.path.join(HERE, "..", "scripts"), env.get("PATH", "")]))
        Path(src).write_text(GRAPH.replace("['4.5', '3.5']", "['4.5']"))
        r = subprocess.run([nd, "--pipeline-check", src, out], capture_output=True, text=True, env=envp, timeout=120)
        check(r.returncode == 2 and "ndm_start would refuse it" in r.stderr and "1 value(s) for 2 round(s)" in r.stderr,
              "saved with a round table one value short: ndm_pipeline.py check's problem named, exit 2", r.stderr)
        Path(src).write_text(GRAPH)
        r = subprocess.run([nd, "--pipeline-check", src, out], capture_output=True, text=True, env=envp, timeout=120)
        check(r.returncode == 0 and "refuse" not in r.stderr, "NEGATIVE CONTROL: the good file saves with exit 0", r.stderr)

        # a node saved before its plugin had a parameter: the parameter is offered (printed), and
        # the file is not changed by loading and saving it
        old = ("nodes:\n  - {id: n1, type: ndm_start}\n"
               "  - {id: n2, type: ndm_extractspikes, params: {method: standard, gone: '7'}}\n"
               "edges:\n  - {from: n1, to: n2}\nloops: []\n")
        Path(src).write_text(old)
        r = run(src, out)
        line = next((l for l in r.stdout.split("\n") if l.startswith("n2 ndm_extractspikes:")), "")
        names = line.split(": ", 1)[-1].split()
        check(r.returncode == 0 and names[:2] == ["method=standard", "gone=7"] and "supersample" in names
              and "noiseWindows" in names and "method" not in names[1:],
              "a node of an older file is offered the parameters its plugin has now, after its own", line)
        import yaml
        saved = {n["id"]: n for n in yaml.safe_load(Path(out).read_text())["nodes"]}
        check(saved["n2"]["params"] == {"method": "standard", "gone": "7"},
              "loaded and saved: the node's parameters in the file are as they were", str(saved["n2"].get("params")))
        _, pa, _ = plan(src)
        _, pb, _ = plan(out)
        check(pa == pb and len(pa) == 1, "and its step is planned the same (the digest does not change)")
        r = run(out, out2)
        check(yaml.safe_load(Path(out2).read_text())["nodes"] == yaml.safe_load(Path(out).read_text())["nodes"], "saved again: the same")
        Path(src).write_text(old.replace(", params: {method: standard, gone: '7'}", ""))
        r = run(src, out)
        full = next((l for l in r.stdout.split("\n") if l.startswith("n2 ndm_extractspikes:")), "")
        check("supersample" in full and "inputExtension" in full and "gone" not in full,
              "NEGATIVE CONTROL: a node with no parameters in the file gets the whole list", full)
        # ndm_start has no parameters: a file of before loses its root's, and the load says so
        Path(src).write_text(old.replace("type: ndm_start}", "type: ndm_start, params: {suffixes: nlx, log: 'false'}}"))
        r = run(src, out)
        root = next((l for l in r.stdout.split("\n") if l.startswith("n1 ndm_start:")), "x")
        check(root.strip() == "n1 ndm_start:" and "suffixes=nlx" in r.stderr and "no parameters" in r.stderr
              and "suffixes" not in Path(out).read_text(),
              "the root of a file of before loses its parameters (suffixes, log), the load names them", r.stderr + root)
        Path(src).write_text(old)
        r = run(src, out)
        check("no parameters any more" not in r.stderr, "NEGATIVE CONTROL: a root without parameters gives no such warning", r.stderr)

        # NEGATIVE CONTROL
        Path(src).write_text(GRAPH.replace("['4.5', '3.5']", "['4.5', '3.0']"))
        _, p2, _ = plan(src)
        check(p2 != p1, "NEGATIVE CONTROL: one round-table value changed plans differently")

    # A file named <session>.ndm.<name>.pipeline is a run's pipeline: the tab asks
    # `ndm status` about it.  The page closed while that question ran crashed
    # (exit 139): its process reported back to a page that was gone.
    with tempfile.TemporaryDirectory() as d:
        src = os.path.join(d, "in.pipeline")
        Path(src).write_text(GRAPH)
        envp = dict(env, PATH=os.pathsep.join([os.path.join(HERE, "..", "scripts"), env.get("PATH", "")]))
        codes, said = [], ""
        for name in ("rat01.ndm.default.pipeline", "rat01.ndm.default.pipeline", "plain.pipeline"):
            r = subprocess.run([nd, "--pipeline-check", src, os.path.join(d, name), os.path.join(d, "o.png")],
                               capture_output=True, text=True, env=envp, timeout=120)
            codes.append(r.returncode)
            said += r.stderr
        check(codes == [0, 0, 0] and "Destroyed while process" not in said,
              "a file named as a run's pipeline: closing while `ndm status` is asked does not crash", f"{codes} {said[-300:]}")

    print("test_pipeline_designer_roundtrip: " + ("PASS" if fails == 0 else f"FAIL ({fails})"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
