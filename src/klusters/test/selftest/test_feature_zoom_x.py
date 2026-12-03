#!/usr/bin/env python3
"""Ctrl+right-drag in the cluster view zooms the horizontal axis alone.

The new gesture cluster.dragZoomX: a Ctrl+Right press begins it, the drag to the right of the
press stretches the abscissa by 2 per 120 pixels (to the left compresses it), the ordinate is
untouched and the world point under the press stays under its pixel.

Real mouse events on the active cluster view of the synthetic session (the harness's
`featureDrag`); the world rectangle shown is read after each move.
  * 60 px to the right: the width shown is the press width / sqrt(2); 120 px: / 2;
  * top and bottom never change, whatever the vertical component of the drag;
  * the world abscissa under the press pixel is the same before and after (within a pixel's
    worth of world), pressed at the middle and at a quarter of the view;
  * back at the press point the window is exactly the one of the press;
  * from a zoomed view, 120 px to the left doubles the width; zoomed out as far as the world,
    it stays there;
  * no popup opens (the right press is this gesture's, not a menu's), the window stays as
    dragged after the release, and the cursor is the mode's again;
  * the command is in the binding registry (so in Preferences > Input and the shortcut list):
    cluster.dragZoomX, the cluster view's scope, category Zoom, Ctrl+Right.
NEGATIVE CONTROLS: a Ctrl+Right drag straight down changes nothing; a Ctrl+Left drag pans (the
width stays); a plain Right press opens the menu and the window does not change.
"""
import math
import os
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import session as S            # noqa: E402
import run as R                # noqa: E402

fails = 0


def check(ok, what, extra=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what + (("\n        " + str(extra)) if (not ok and extra) else ""))
    fails += not ok


def width(r):
    return r[2] - r[0]


def under_press(r, step):
    """The world abscissa under the press pixel for the window r."""
    return r[0] + step["press"][0] / step["size"][0] * width(r)


def main():
    klusters = R.skip_without_binary()
    with tempfile.TemporaryDirectory() as d:
        base, _ = S.make_session(d, "rat")
        drag = lambda **kw: {"featureDrag": kw}          # noqa: E731
        steps = [drag(at=[0.5, 0.5], moves=[[60, 0], [120, 0], [120, 40], [0, 0]]),     # 0: in, and back
                 drag(at=[0.25, 0.5], moves=[[120, 0]]),                               # 1: in x2 off-centre
                 drag(at=[0.5, 0.5], moves=[[-120, 0]]),                               # 2: out x2
                 drag(at=[0.5, 0.5], moves=[[-240, 0]]),                               # 3: out, at the world
                 drag(at=[0.5, 0.5], moves=[[120, 0]]),                                # 4: in x2 (for the controls)
                 drag(at=[0.5, 0.5], moves=[[0, 80]]),                                 # 5: straight down
                 drag(at=[0.5, 0.5], button="left", moves=[[10, 0]]),                  # 6: Ctrl+Left: pan
                 drag(at=[0.5, 0.5], ctrl=False, moves=[[60, 0]], describe="cluster.dragZoomX")]   # 7: plain Right
        rep = R.run(klusters, f"{base}.clu.standard.1", steps, d)
        res = [r for r in rep.get("results", []) if "before" in r]
        if rep.get("code") != 0 or len(res) != 8:
            check(False, "the session ran every step", f"code {rep.get('code')}, {len(res)} drags\n{rep.get('stderr', '')[-1200:]}")
            print("test_feature_zoom_x: FAIL")
            return 1
        a = res[0]
        w0 = width(a["before"])
        world_per_px = w0 / a["size"][0]
        r60, r120, r120d, rback = a["moved"]
        check(abs(width(r60) - w0 / math.sqrt(2)) <= 2 and abs(width(r120) - w0 / 2) <= 2,
              f"60 px to the right: width / sqrt(2); 120 px: width / 2 ({w0} -> {width(r60)} -> {width(r120)})")
        check(all(r[1] == a["before"][1] and r[3] == a["before"][3] for s in res[:6] for r in s["moved"] + [s["after"]]),
              "top and bottom never change", [s["moved"] for s in res[:6]])
        check(r120d == r120, "a vertical component of the drag changes nothing")
        check(abs(under_press(r120, a) - under_press(a["before"], a)) <= world_per_px,
              "the world abscissa under the press stays under its pixel (pressed at the middle)",
              (under_press(a["before"], a), under_press(r120, a)))
        check(rback == a["before"] and a["after"] == a["before"], "back at the press point: exactly the window of the press")
        b = res[1]
        check(abs(width(b["after"]) - w0 / 2) <= 2
              and abs(under_press(b["after"], b) - under_press(b["before"], b)) <= world_per_px
              and b["after"][0] != a["moved"][1][0],
              "pressed at a quarter of the view: the same factor, about that point (another window than from the middle)",
              (b["before"], b["after"]))
        c = res[2]
        check(c["before"] == b["after"] and abs(width(c["after"]) - w0) <= 2,
              "the window stays as dragged after the release; from there 120 px to the left doubles the width", (c["before"], c["after"]))
        e = res[3]
        check(e["after"] == a["before"], "zoomed out as far as the world, it stays there", e["after"])
        check(not any(s["popup"] for s in res[:7]), "no popup opens on a Ctrl press", [s["popup"] for s in res])
        check(all(s["cursor"] == res[7]["cursor"] for s in res[:7]), "after the release the cursor is the mode's again",
              [s["cursor"] for s in res])
        f, g, h = res[5], res[6], res[7]
        check(f["after"] == f["before"] and width(f["before"]) < w0,
              "NEGATIVE CONTROL: a Ctrl+Right drag straight down changes nothing (from a zoomed view)", (f["before"], f["after"]))
        check(g["after"] != g["before"] and abs(width(g["after"]) - width(g["before"])) <= 2,
              "NEGATIVE CONTROL: a Ctrl+Left drag pans: the width stays", (g["before"], g["after"]))
        check(h["popup"] and h["after"] == h["before"],
              "NEGATIVE CONTROL: a plain Right press opens the menu; the window does not change", (h["popup"], h["after"]))
        cmd = h.get("command")
        check(cmd is not None and cmd["category"] == "Zoom" and cmd["scope"] == "view.cluster.scatter"
              and "Ctrl" in cmd["chord"] and "Right" in cmd["chord"],
              "cluster.dragZoomX is in the registry: the cluster view's scope, category Zoom, Ctrl+Right", cmd)
    print(f"test_feature_zoom_x: {'PASS' if not fails else 'FAIL'} ({fails} failed)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
