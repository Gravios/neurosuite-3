#!/usr/bin/env python3
"""The correlogram Duration box is a spin box that keeps the time frame (2k + 1) bins wide.

On the synthetic session, through the box as the user drives it (the arrows, typing + Enter) and
the Bin size box:
  * an arrow step moves the half duration by one bin, and the display's time frame by two bins;
  * the step follows the bin size;
  * a typed value is applied on Enter, snapped to the nearest (2k + 1)-bin frame, and not before;
  * held past the end, the box stops at the longest frame the recording allows.
Every report must hold the invariant: time frame == (2k + 1) * bin, box == time frame // 2.
"""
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
    print(("  ok:   " if ok else "  FAIL: ") + what + (("\n" + extra) if (not ok and extra) else ""))
    fails += not ok


def consistent(r):
    """The (2k + 1)-bin relation and the box showing half the frame."""
    tf, b = r["timeFrame"], r["bin"]
    return b > 0 and tf % b == 0 and (tf // b) % 2 == 1 and r["box"] == tf // 2 and r["boxStep"] == b


# (step, expected box, expected time frame, expected bin)
PLAN = [
    ({}, 30, 61, 1),                        # the defaults: 30 ms, bin 1
    ({"stepBy": 5}, 35, 71, 1),             # five arrow clicks: +5 ms, +10 bins
    ({"binSize": 4}, 34, 68, 4),            # bin 4: 35 snaps to 17 bins
    ({"stepBy": 1}, 38, 76, 4),             # one click is one bin each side
    ({"stepBy": -2}, 30, 60, 4),
    ({"type": "50"}, 50, 100, 4),           # typed + Enter
    ({"type": "51"}, 50, 100, 4),           # typed + Enter, snapped to 25 bins
    ({"type": "70", "enter": False}, None, 100, 4),   # typed, no Enter: not applied
    ({"binSize": 3}, 49, 99, 3),
    ({"stepBy": 1}, 52, 105, 3),
]


def main():
    klusters = R.skip_without_binary()
    with tempfile.TemporaryDirectory() as d:
        base, _ = S.make_session(d, "rat")
        steps = [{"select": [2, 3]}, {"wait": 300}]
        steps += [{"correlogramDuration": s} for s, *_ in PLAN]
        steps += [{"correlogramDuration": {"stepBy": 100000}}]
        rep = R.run(klusters, f"{base}.clu.standard.1", steps, d)
        res = [r for r in rep.get("results", []) if "correlogramDuration" in r.get("step", {})]
        check(rep.get("code") == 0 and len(res) == len(PLAN) + 1 and all(r.get("ok") for r in res),
              f"the self-test ran every step (code {rep.get('code')}, {len(res)} reports)",
              str(rep.get("stderr", ""))[-2000:])
        if len(res) != len(PLAN) + 1:
            return
        bad = []
        for (step, box, tf, b), r in zip(PLAN, res):
            got = (r["box"], r["timeFrame"], r["bin"])
            if (box is not None and got[0] != box) or got[1:] != (tf, b):
                bad.append(f"{step}: box/frame/bin {got}, expected {(box, tf, b)}")
        check(not bad, "each step leaves the box, the frame and the bin where they should be", "\n".join(bad))
        applied = [r for (step, *_), r in zip(PLAN, res) if step.get("enter", True)]
        check(all(consistent(r) for r in applied),
              "every applied value keeps frame == (2k + 1) * bin, box == frame // 2, step == bin",
              "\n".join(str(r) for r in applied if not consistent(r)))
        last = res[-1]
        check(consistent(last) and last["boxMax"] - 2 * last["bin"] < last["box"] <= last["boxMax"],
              f"held past the end, the arrows stop at the longest frame the recording allows "
              f"(box {last['box']}, frame {last['timeFrame']}, max {last['boxMax']})")
        # NEGATIVE CONTROL: the invariant check accepts a good report and rejects a frame of an
        # even number of bins and a box that does not show half the frame.
        check(consistent({"timeFrame": 68, "bin": 4, "box": 34, "boxStep": 4})
              and not consistent({"timeFrame": 72, "bin": 4, "box": 36, "boxStep": 4})
              and not consistent({"timeFrame": 68, "bin": 4, "box": 30, "boxStep": 4}),
              "negative control: the invariant check rejects an even frame and a wrong box")

if __name__ == "__main__":
    main()
    print(f"test_correlogram_duration_spin: {'PASS' if not fails else 'FAIL'} ({fails} failed)")
    sys.exit(1 if fails else 0)
