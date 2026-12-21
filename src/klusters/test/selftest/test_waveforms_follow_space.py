#!/usr/bin/env python3
"""The waveform view follows a switch of the waveform space, every time.

On the synthetic session: build standard_U4 (its .spk has 4 x the samples), show clusters 2 and 3,
then switch standard <-> standard_U4 through the Space box (as a click does) many times: some with
the view given time to load, some in quick succession.  After every switch, once the view had time:
  * the view draws with the data's geometry (its samples per waveform == the shown space's);
  * every shown cluster's waveforms are in the current data's store (nothing left to load);
  * it drew something, and what it drew is the shown space's picture: the same picture each time a
    space is shown again, another one for the other space.
Run in sample mode and in mean mode, side by side and overlaid.
"""
import os
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import session as S            # noqa: E402
import run as R                # noqa: E402

fails = 0
SETTLE = 1500                  # ms for the view's jobs after a switch


def check(ok, what, extra=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what + (("\n" + extra) if (not ok and extra) else ""))
    fails += not ok


def switches(pattern):
    """The steps: a switch, and a waveformState after the view had time ("" = no wait: quick)."""
    steps = []
    for space, wait in pattern:
        steps.append({"show": space, "byUser": True})
        if wait:
            steps += [{"wait": SETTLE}, {"waveformState": {}, "label": space}]
    return steps


def main():
    klusters = R.skip_without_binary()
    pattern = [("standard_U4", 1), ("standard", 1)] * 4 \
        + [("standard_U4", 0), ("standard", 0), ("standard_U4", 1)] \
        + [("standard", 0), ("standard_U4", 0), ("standard", 1)] * 2
    for mode in ("sample", "mean", "overlay"):
        with tempfile.TemporaryDirectory() as d:
            base, _ = S.make_session(d, "rat")
            clu = f"{base}.clu.standard.1"
            first = [{"supersample": 4}, {"select": [2, 3]}]
            if mode == "mean":
                first.append({"menuCommand": "waveforms.meanStd"})
            if mode == "overlay":
                first.append({"menuCommand": "waveforms.overlay"})
            first += [{"wait": SETTLE}, {"waveformState": {}, "label": "standard"}]
            rep = R.run(klusters, clu, first + switches(pattern), d)
            results = [r for r in rep.get("results", []) if "step" in r]
            for r in results:
                if not r.get("ok"):
                    print("   step failed:", {k: r[k] for k in r if k != "dump"})
            check(rep.get("code") == 0 and rep["rc"] == 0, f"{mode}: the self-test ran every step "
                  f"(code {rep.get('code')}, rc {rep['rc']})", rep.get("stderr", "")[-1500:])
            states = [(r["step"].get("label"), r["waveformViews"]) for r in results if "waveformViews" in r]
            check(len(states) == 1 + sum(1 for _, w in pattern if w) and all(len(v) == 1 for _, v in states),
                  f"{mode}: one waveform view, read after each settled switch ({len(states)})")
            pictures, bad = {}, []
            for i, (space, views) in enumerate(states):
                v = views[0]
                problems = []
                if v["viewSamples"] != v["dataSamples"]:
                    problems.append(f"draws {v['viewSamples']} samples, the data has {v['dataSamples']}")
                if v["notInStore"]:
                    problems.append(f"clusters {v['notInStore']} not loaded")
                if v["drawnPixels"] < 50:
                    problems.append(f"drew {v['drawnPixels']} pixels")
                pictures.setdefault(space, set()).add(v["hash"])
                if problems:
                    bad.append(f"switch {i} to {space}: " + "; ".join(problems))
            check(not bad, f"{mode}: after every switch the view shows the space's waveforms, loaded and drawn",
                  "\n".join(bad))
            check(all(len(h) == 1 for h in pictures.values()) and len(set().union(*pictures.values())) == 2,
                  f"{mode}: one picture per space, the same each time it is shown again",
                  str({k: sorted(v) for k, v in pictures.items()}))
    print(f"test_waveforms_follow_space: {'PASS' if not fails else 'FAIL'} ({fails} failed)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
