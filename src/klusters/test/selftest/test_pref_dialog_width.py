#!/usr/bin/env python3
"""The Preferences dialog opens at twice the width its pages need, as far as the screen allows.

With the `prefPage` step (the dialog built, not shown) on two offscreen screens:

  * 2560 px wide: the dialog's width is twice the pages' own width (to a couple of pixels);
  * 800 px wide (the offscreen default): no wider than the screen, and no narrower than the pages;
  NEGATIVE CONTROL: on the wide screen it is well past the pages' own width, which the old
  dialog opened at.
"""
import json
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
    print(("  ok:   " if ok else "  FAIL: ") + what + (("\n        " + extra) if (not ok and extra) else ""))
    fails += not ok


def widths(klusters, d, qpa):
    base, _ = S.make_session(d, "pw")
    rep = R.run(klusters, f"{base}.clu.standard.1", [{"prefPage": "PrefDisplay"}], d, qpa=qpa)
    res = [r for r in rep.get("results", []) if "found" in r]
    if rep.get("rc") != 0 or not res:
        return None, rep.get("stderr", "")[-1500:]
    r = res[0]
    return (r.get("dialogWidthHint"), r.get("naturalWidth"), r.get("screenWidth")), ""


def main():
    klusters = R.skip_without_binary()
    with tempfile.TemporaryDirectory() as d:
        cfg = os.path.join(d, "screen.json")
        with open(cfg, "w") as fh:
            json.dump({"synchronousWindowSystemEvents": False, "windowFrameMargins": False,
                       "screens": [{"name": "wide", "x": 0, "y": 0, "width": 2560, "height": 1440,
                                    "logicalDpi": 96, "logicalBaseDpi": 96, "dpr": 1}]}, fh)
        os.makedirs(os.path.join(d, "wide"))
        os.makedirs(os.path.join(d, "narrow"))
        wide, err = widths(klusters, os.path.join(d, "wide"), f"offscreen:configfile={cfg}")
        check(wide is not None, "the wide-screen run reported the dialog", err)
        narrow, err = widths(klusters, os.path.join(d, "narrow"), "offscreen")
        check(narrow is not None, "the default-screen run reported the dialog", err)
        if wide is None or narrow is None:
            return 1
        hint, natural, screen = wide
        check(screen == 2560 and abs(hint - 2 * natural) <= 3,
              f"2560 px screen: the dialog is twice its pages' width ({hint} vs 2 x {natural})")
        check(hint >= natural + natural // 2,
              f"NEGATIVE CONTROL: well past the pages' own width ({hint} vs {natural})")
        hint, natural, screen = narrow
        check(natural <= hint <= screen + 3,
              f"{screen} px screen: between the pages' width and the screen's ({natural} <= {hint} <= {screen})")
    print("FAILED" if fails else "all passed")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
