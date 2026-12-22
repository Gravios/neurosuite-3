#!/usr/bin/env python3
"""The trace view draws every detected spike in grey, so the spikes no row holds stand out.

Each row's spike (of any cluster, shown or not) is drawn over the trace, from nbSamplesBefore to
nbSamplesAfter around its time, in a grey half way between the trace's colour and the background's:
darker than the trace on a dark background, lighter on a light one.  A shown cluster's spikes are
drawn in its colour on top, as before.  A spike no row holds keeps the trace's own colour.

The session of test_template_pursuit (units 2 and 3; 120 of unit 2's rows and 60 of unit 3's taken
out, their spikes still in the recording).  In a 50 ms window around one of unit 2's missing spikes,
with no cluster shown, the pixels of a few columns of channel 0's trace are counted:

  - at a detected spike's peak: the detected grey is there;
  - NEGATIVE CONTROL: at the missing spike's peak, none of it -- the trace's own colour instead;
  - NEGATIVE CONTROL: at a stretch of noise, none of it;
  - the grey is darker than the trace on the dark (default) background, lighter on a white one;
  - with the detected spike's cluster shown, its column holds the cluster's colour, not the grey.
"""
import os
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import run as R                           # noqa: E402
import session as S                       # noqa: E402
import test_template_pursuit as T         # noqa: E402

FAILED = []


def check(ok, what, extra=""):
    print(("  ok:   " if ok else "  FAIL: ") + what + ("" if ok or not extra else "\n        " + extra))
    if not ok:
        FAILED.append(what)


def luma(name):
    h = name.lstrip("#")
    return int(h[0:2], 16) * 0.299 + int(h[2:4], 16) * 0.587 + int(h[4:6], 16) * 0.114


def main():
    klusters = R.skip_without_binary()
    with tempfile.TemporaryDirectory() as d:
        base, missing, kept, allt = T.build(d)
        res = np.fromfile(f"{base}.res.standard.1", np.int64)
        clu = np.fromfile(f"{base}.clu.standard.1", np.int32)[1:]
        # a missing spike of unit 2 with a detected spike of unit 2 10-20 ms away and no other spike near either
        pick = None
        for m in missing[2]:
            near = res[(res > m + 200) & (res < m + 400)]
            for r in near:
                others = allt[(np.abs(allt - m) < 60) | (np.abs(allt - r) < 60)]
                if len(others) == 2 and clu[np.flatnonzero(res == r)[0]] == 2:
                    pick = (int(m), int(r))
                    break
            if pick:
                break
        check(pick is not None, "a missing spike with a detected one near it")
        if not pick:
            return 1
        m, r = pick
        t0 = max(0, int(m * 1000 // S.SR) - 10)
        quiet = m + 120                                  # 6 ms after the missing spike: noise
        if np.min(np.abs(allt - quiet)) < 60:
            quiet = m - 120
        probe = {"traceProbe": {"window": [t0, 40], "samples": [r, m, quiet], "channel": 0}}
        steps = [{"guiState": {"newDisplay": "traces"}}, {"select": []}, probe, {"select": [2]}, probe]

        def runs(cfg):
            if cfg:
                path = os.path.join(d, "cfg", "neurosuite-3", "klusters.conf")
                os.makedirs(os.path.dirname(path), exist_ok=True)
                with open(path, "w") as fh:
                    fh.write(cfg)
            rep = R.run(klusters, f"{base}.clu.standard.1", steps, d)
            return [x.get("probes", []) for x in rep.get("results", []) if "traceProbe" in x.get("step", {})], rep

        (dark, shown), rep = runs(None)
        if not dark:
            check(False, "the probes ran", str(rep.get("results"))[:600] + rep.get("stderr", "")[-600:])
            return 1
        at_r, at_m, at_q = dark
        check(at_r.get("grey", 0) >= 3, "a detected spike (unit 2, not shown) is drawn in the grey", str(at_r))
        check(at_m.get("grey", 1) == 0 and at_m.get("trace", 0) >= 3,
              "NEGATIVE CONTROL: the missing spike is not grey, it has the trace's own colour", str(at_m))
        check(at_q.get("grey", 1) == 0, "NEGATIVE CONTROL: a stretch of noise is not grey", str(at_q))
        check(luma(at_r["greyColor"]) < luma(at_r["traceColor"]) and luma(at_r["background"]) < 128,
              "on the dark background the grey is darker than the trace", str({k: at_r.get(k) for k in ("greyColor", "traceColor", "background")}))
        check(shown[0].get("grey", 1) < at_r.get("grey", 0) and shown[1].get("grey", 1) == 0,
              "with unit 2 shown, its spike is drawn in its colour over the grey", str(shown[:2]))

        # white, as QSettings stores a QColor (spec Rgb, alpha, red, green, blue, pad: 16 bits each)
        white = "@Variant(\\0\\0\\0\\x43\\x1" + "\\xff" * 8 + "\\0\\0)"
        (light, _), rep = runs(f"[%General]\nbackgroundColor={white}\n")
        if light:
            lr, lm, _ = light
            check(luma(lr["background"]) > 128 and luma(lr["greyColor"]) > luma(lr["traceColor"])
                  and lr.get("grey", 0) >= 3 and lm.get("grey", 1) == 0,
                  "on a white background the grey is lighter than the trace, and only on the detected spike",
                  str({k: lr.get(k) for k in ("greyColor", "traceColor", "background", "grey")}) + " " + str(lm))
        else:
            check(False, "the light-background probes ran", rep.get("stderr", "")[-600:])

    print("FAILED: %d" % len(FAILED) if FAILED else "all checks passed")
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
