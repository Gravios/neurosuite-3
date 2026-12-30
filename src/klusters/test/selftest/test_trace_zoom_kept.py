#!/usr/bin/env python3
"""The trace view keeps its zoom when it pages through the recording.

Zoomed in, a pan that reaches the edge of the loaded data asks for the next stretch of the
recording (as the scroll bar and Next Spike do).  The new data rebuilt the view's window, which
showed the whole stretch again: the zoom was lost at every page.  New data for the same duration
and layout now keep the part of the window that was shown.

The session of test_template_pursuit, a trace display, a 40 ms window:

  - three wheel-zoom steps at the centre: the view shows a part of the whole;
  - the window moved on by 40 ms and by 15 ms (two pages): the same part is shown, of the same whole;
  - a real Ctrl+drag past the right edge of what is loaded pages the recording and keeps the zoom;
  - another duration (80 ms) keeps it as well: the view's whole is the same;
  - NEGATIVE CONTROL: Show Labels rebuilds the window for another layout, and all of it is shown --
    the probe does see a zoom that is lost.
"""
import os
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import run as R                           # noqa: E402
import test_template_pursuit as T         # noqa: E402

FAILED = []


def check(ok, what, extra=""):
    print(("  ok:   " if ok else "  FAIL: ") + what + ("" if ok or not extra else "\n        " + extra))
    if not ok:
        FAILED.append(what)


def main():
    klusters = R.skip_without_binary()
    with tempfile.TemporaryDirectory() as d:
        base = T.build(d)[0]
        def probe(start, dur, zoom=0):
            return {"traceProbe": {"window": [start, dur], "samples": [], "channel": 0, "zoom": zoom}}
        steps = [{"guiState": {"newDisplay": "traces"}}, probe(200, 40), probe(200, 40, 3), probe(240, 40), probe(255, 40),
                 {"tracePan": {"from": [0.6, 0.5], "to": [0.05, 0.5]}}, probe(400, 80),
                 {"trigger": "trace.showLabels"}, probe(400, 80)]
        rep = R.run(klusters, f"{base}.clu.standard.1", steps, d)
        z = [x for x in rep.get("results", []) if "traceProbe" in x.get("step", {})]
        pan = [x for x in rep.get("results", []) if "tracePan" in x.get("step", {})]
        if len(z) < 6 or "zoom" not in z[0]:
            check(False, "the probes ran", str(rep.get("results"))[:600] + rep.get("stderr", "")[-600:])
            return 1
        whole, zoomed, page1, page2, other, labels = [x["zoom"] for x in z]
        check(whole["zoomed"] is False, "at first the whole window is shown", str(whole))
        check(zoomed["zoomed"] is True and zoomed["whole"] == whole["whole"], "three zoom steps: a part of the whole is shown", str(zoomed))
        check(page1["shown"] == zoomed["shown"] and page1["whole"] == zoomed["whole"] and z[2].get("startMs") == 240,
              "moved on by 40 ms: the same part of the same whole is shown", str(page1) + " start " + str(z[2].get("startMs")))
        check(page2["shown"] == zoomed["shown"] and z[3].get("startMs") == 255, "and after a second page", str(page2))
        ok = bool(pan) and pan[0].get("startMs", 0) > 255 and pan[0].get("zoom", {}).get("zoomed") is True
        w = pan[0].get("zoom", {}).get("shown", [0, 0, 0, 0]) if pan else [0, 0, 0, 0]
        s = zoomed["shown"]
        check(ok and abs((w[2] - w[0]) - (s[2] - s[0])) <= 1 and abs((w[3] - w[1]) - (s[3] - s[1])) <= 1,
              "a Ctrl+drag past the right edge of what is loaded pages the recording and keeps the zoom",
              str(pan[0] if pan else rep.get("stderr", "")[-400:]))
        check(other["zoomed"] is True and other["whole"] == zoomed["whole"] and z[4].get("windowMs") == 80,
              "another duration keeps the zoom as well: the view's whole is the same", str(other))
        trig = [x for x in rep.get("results", []) if "trigger" in x.get("step", {})]
        check(bool(trig) and trig[0].get("enabled") is True and labels["zoomed"] is False,
              "NEGATIVE CONTROL: Show Labels rebuilds the window for another layout and all of it is shown", str(labels) + str(trig))
    print("FAILED: %d" % len(FAILED) if FAILED else "all checks passed")
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
