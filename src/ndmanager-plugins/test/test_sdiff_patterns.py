#!/usr/bin/env python3
"""Difference patterns from a probe's geometry (probeFile.sdiff).

A rule says which sites of a group are a site's references, by distance in µm;
the pattern is each site minus the mean of its references.  ndmanager makes
it (Probes page, Spike Groups page; sdiffpatterns.cpp) and so does
ndm_setupgroups (scripts/ndm_sdiffpattern.py).

  - the Python rule: the references are the sites in range, the nearest ones
    when a count is given, never the site itself; a group in which a site has
    no reference, or a position is missing, gets no pattern; a group that has
    lost a site gets the pattern for the sites it has;
  - the patterns are expression patterns (order 6) for the steps, and
    evaluate to 0 on a signal common to all sites;
  - a probe file's sdiff key is the rule; a file without it has none
    (NEGATIVE CONTROL);
  - ndm_setupgroups gives each new group its probe's pattern, shanks of
    different sizes each their own, and none without the key;
  - ndmanager agrees with the Python rule: for every probe of the library
    and six rules, shank by shank, also with a site left out
    (ndmanager --sdiff-pattern; skipped without ndmanager).

Exits nonzero on failure (repo test convention).
"""
import glob
import math
import os
import shutil
import subprocess
import sys
import tempfile

import yaml
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
SCRIPTS = os.path.join(HERE, "..", "scripts")
LIBRARY = os.path.join(ROOT, "src", "nphys-data", "src", "probes")
sys.path.insert(0, SCRIPTS)
import ndm_sdiffpattern as sp      # noqa: E402
import probe_geometry              # noqa: E402

fails = 0


def check(name, cond, detail=""):
    global fails
    if not cond:
        fails += 1
    print(f"  [{'PASS' if cond else 'FAIL'}] {name}{'' if cond else ': ' + str(detail)}")


RULES = [  # (min, max, nearest)
    (40, 0, 0), (0, 0, 0), (30, 0, 2), (0, 0, 2), (25, 120, 3), (0, 45, 0),
]


def rule(mn, mx, k):
    return {"min": mn or None, "max": mx or None, "nearest": k or None}


def main():
    # a staggered shank: 8 sites, 20 µm steps, alternating sides
    shank = [((-11 if i % 2 else 11), 20.0 * i) for i in range(8)]
    def d(a, b):
        return math.hypot(a[0] - b[0], a[1] - b[1])
    bad = []
    for mn, mx, k in RULES:
        r = rule(mn, mx, k)
        for i in range(len(shank)):
            refs = sp.references(r, i, shank)
            inrange = [j for j in range(len(shank)) if j != i and (not mn or d(shank[i], shank[j]) >= mn - 1e-6)
                       and (not mx or d(shank[i], shank[j]) <= mx + 1e-6)]
            if k:
                want = sorted(sorted(inrange, key=lambda j: (round(d(shank[i], shank[j]), 6), j))[:k])
            else:
                want = inrange
            if refs != want or i in refs:
                bad.append((mn, mx, k, i, refs, want))
    check("the references are the sites in range, the nearest of them when a count is given", not bad, bad[:3])
    check("40 µm or more on the staggered shank: the next site (22.8 µm) is not a reference, the one after (40.0 µm) is",
          sp.references(rule(40, 0, 0), 0, shank) == [2, 3, 4, 5, 6, 7])
    full = sp.generate(rule(0, 0, 2), shank)
    lost = sp.generate(rule(0, 0, 2), shank[:3] + shank[4:])
    check("a group that lost a site gets the pattern for the sites it has (7 expressions, renumbered)",
          len(full.split(", ")) == 8 and len(lost.split(", ")) == 7 and "c7" not in lost and "c7" in full, lost)
    check("NEGATIVE CONTROL: no rule, a missing position, or a site without a reference: no pattern",
          sp.generate(None, shank) == "" and sp.generate(rule(0, 0, 2), shank[:2] + [None] + shank[3:]) == ""
          and sp.generate(rule(500, 0, 0), shank) == "" and sp.generate(rule(0, 0, 0), shank[:1]) == "")
    check("a tetrode's wires (15 µm apart) have no site 40 µm away: no pattern; all other sites: a pattern",
          sp.generate(rule(40, 0, 0), [(0, 0), (15, 0), (0, 15), (15, 15)]) == ""
          and sp.generate(rule(0, 0, 0), [(0, 0), (15, 0), (0, 15), (15, 15)]).startswith("c0 - (c1 + c2 + c3)/3"))

    # the steps' reading, and the numbers
    orders, nonzero = set(), []
    for mn, mx, k in RULES:
        text = sp.generate(rule(mn, mx, k), shank)
        if not text:
            continue
        r = subprocess.run(["bash", "-c", '. "$1/ndm_custody"; ndm_sdiff_pattern_order "$2"', "x", SCRIPTS, text],
                           capture_output=True, text=True)
        orders.add(r.stdout.strip())
        out = [eval(el, {"__builtins__": {}}, {f"c{j}": 7.0 for j in range(8)}) for el in text.split(", ")]
        if any(abs(v) > 1e-12 for v in out):
            nonzero.append((mn, mx, k))
    check("the steps read each as an expression pattern (order 6); a signal common to all sites gives 0",
          orders == {"6"} and not nonzero, (orders, nonzero))

    # the probe file's key
    check("probeFile.sdiff is the rule: numbers, null and 0 as no limit, an empty map as all other sites",
          sp.rule_from_probe({"sdiff": {"minDistance_um": 40, "maxDistance_um": None, "nearest": 0}}) == rule(40, 0, 0)
          and sp.rule_from_probe({"sdiff": {"nearest": 2}}) == rule(0, 0, 2)
          and sp.rule_from_probe({"sdiff": {}}) == rule(0, 0, 0))
    check("NEGATIVE CONTROL: a file without the key has no rule", sp.rule_from_probe({"model": "x"}) is None
          and sp.rule_from_probe({"sdiff": None}) is None)

    with tempfile.TemporaryDirectory() as tmp:
        # ── ndm_setupgroups: a probe with shanks of 4 and 6 sites and a rule ──
        geometry = [[0, 60 - 20 * i] for i in range(4)] + [[200, 100 - 20 * i] for i in range(6)]
        probe = {"probeFile": {"version": "1.0", "model": "two", "totalChannels": 10,
                               "shanks": {"count": 2, "spacing_um": 200, "length_mm": 5},
                               "sites": {"count_per_shank": [4, 6], "geometry": geometry},
                               "channelMap": {"description": None, "map": None},
                               "sdiff": {"minDistance_um": 40, "maxDistance_um": None, "nearest": 2}}}
        patterns = {}
        for name, keep in (("with", True), ("without", False)):
            sdir = os.path.join(tmp, name)
            os.makedirs(os.path.join(sdir, "probes"))
            p = {"probeFile": dict(probe["probeFile"])}
            if not keep:
                del p["probeFile"]["sdiff"]
            Path(os.path.join(sdir, "probes", "two.probe")).write_text(yaml.safe_dump(p, sort_keys=False))
            session = {"acquisitionSystem": {"nBits": 16, "nChannels": 10, "samplingRate": 20000},
                       "probes": [{"probeId": 0, "probeFile": "two.probe", "channelOffset": 0}]}
            Path(os.path.join(sdir, "s.yaml")).write_text(yaml.safe_dump(session, sort_keys=False))
            r = subprocess.run(["bash", os.path.join(SCRIPTS, "ndm_setupgroups"), "s"], cwd=sdir, capture_output=True, text=True,
                               env=dict(os.environ, PATH=SCRIPTS + os.pathsep + os.environ.get("PATH", "")))
            groups = (yaml.safe_load(Path(os.path.join(sdir, "s.yaml")).read_text()).get("spikeDetection") or {}).get("channelGroups") or []
            patterns[name] = (r.returncode, [g.get("sdiffPairs") for g in groups], r.stdout[-300:] + r.stderr[-300:])
        rc, got, log = patterns["with"]
        check("ndm_setupgroups: each new group gets its probe's pattern, the 4-site and the 6-site shank each its own",
              rc == 0 and got == ["c0 - (c2 + c3)/2, c1 - c3, c2 - c0, c3 - (c0 + c1)/2",
                                  "c0 - (c2 + c3)/2, c1 - (c3 + c4)/2, c2 - (c0 + c4)/2, c3 - (c1 + c5)/2, c4 - (c1 + c2)/2, c5 - (c2 + c3)/2"],
              (got, log))
        rc, got, log = patterns["without"]
        check("NEGATIVE CONTROL: a probe file without the key gives the groups no pattern", rc == 0 and got == [None, None], (got, log))

        # ── ndmanager and the Python rule, on the library ──
        nd = os.environ.get("NDMANAGER_BIN") or shutil.which("ndmanager")
        if not nd or not os.path.isfile(nd):
            print("  [SKIP] ndmanager's patterns (ndmanager not found)")
        else:
            env = dict(os.environ, QT_QPA_PLATFORM="offscreen", HOME=tmp)
            files = sorted(glob.glob(os.path.join(LIBRARY, "**", "*.probe"), recursive=True))
            differ, n, made = [], 0, 0
            for f in files:
                pf = (yaml.safe_load(Path(f).read_text()) or {}).get("probeFile") or {}
                shanks = probe_geometry.shank_positions(pf)
                for mn, mx, k in RULES:
                    for without in (None, 2):
                        args = [nd, "--sdiff-pattern", f, str(mn), str(mx), str(k)] + ([str(without)] if without is not None else [])
                        r = subprocess.run(args, capture_output=True, text=True, env=env, timeout=120)
                        want = []
                        for s, pos in enumerate(shanks):
                            if without is not None:
                                pos = [p for i, p in enumerate(pos) if i != without]
                            text = sp.generate(rule(mn, mx, k), pos)
                            made += bool(text)
                            want.append(f"{s}\t{len(pos)}\t{text or '-'}")
                        n += 1
                        if r.returncode != 0 or r.stdout.rstrip("\n").split("\n") != want:
                            differ.append((os.path.basename(f), mn, mx, k, without))
            check(f"ndmanager and ndm_sdiffpattern.py give the same patterns ({len(files)} library probes, {n} runs, {made} patterns)",
                  len(files) >= 40 and not differ and made > 1000, differ[:4])
            # the file's own rule, and none
            own = os.path.join(tmp, "with", "probes", "two.probe")
            r = subprocess.run([nd, "--sdiff-pattern", own], capture_output=True, text=True, env=env, timeout=60)
            r2 = subprocess.run([nd, "--sdiff-pattern", os.path.join(tmp, "without", "probes", "two.probe")],
                                capture_output=True, text=True, env=env, timeout=60)
            check("ndmanager reads the file's rule (and none from a file without the key)",
                  r.stdout.split("\n")[0] == "0\t4\tc0 - (c2 + c3)/2, c1 - c3, c2 - c0, c3 - (c0 + c1)/2"
                  and r2.stdout.split("\n")[:2] == ["0\t4\t-", "1\t6\t-"], (r.stdout[:200], r2.stdout[:80]))
            r = subprocess.run([nd, "--sdiff-pattern", "list"], capture_output=True, text=True, env=env, timeout=60)
            check("the ready-made rules are listed", [ln.split("\t")[0] for ln in r.stdout.strip().split("\n")]
                  == ["far", "others", "skip", "nearest"], r.stdout)

    print("OK (0 failures)" if not fails else f"FAILED ({fails} failures)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
