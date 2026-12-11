#!/usr/bin/env python3
"""
ndm_sdiffpattern.py -- a probe's default spatial difference pattern

A .probe file may say how the reference sites of a site are chosen
(doc/ndmanager-plugins/formats/probe.md):

    probeFile:
      sdiff:
        minDistance_um: 40      # references: the group's sites at least this far away
        maxDistance_um: null    # and at most this far (null: no limit)
        nearest: null           # of those, only this many nearest (null: all)

From the rule and the positions of a group's sites comes the group's sdiffPairs:
one expression per channel, the site minus the mean of its references
("c0 - (c2 + c3)/2, ...").  Distances are in µm between the sites' positions in
the probe file, so the rule holds for shanks with any number of sites and for a
group that has lost channels.  A group in which a site has no reference gets no
pattern.

The same rule is in ndmanager (src/ndmanager/src/sdiffpatterns.cpp: the Probes
page, the Spike Groups page's Diff pattern button); test_sdiff_patterns.py
holds the two to the same patterns.

  ndm_sdiffpattern.py FILE.probe [--min UM] [--max UM] [--nearest N] [--without K]
      one line per shank: <shank>\\t<sites>\\t<pattern or ->, with the file's rule
      (or the one given); --without K leaves out site K (0-based) of every shank.

copyright (C) 2026 neurosuite-3 contributors  GPL-3.0-or-later
"""
from __future__ import annotations

import argparse
import math
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

EPS = 1e-6


def _number(value):
    """A positive number, or None for null / absent / 0 / not a number."""
    try:
        v = float(value)
    except (TypeError, ValueError):
        return None
    return v if v > 0 and math.isfinite(v) else None


def rule_from_probe(probe: dict) -> dict | None:
    """The file's rule {"min": µm|None, "max": µm|None, "nearest": n|None}, or
    None when the file has no sdiff key (no default pattern)."""
    node = (probe or {}).get("sdiff")
    if not isinstance(node, dict):
        return None
    nearest = _number(node.get("nearest"))
    return {"min": _number(node.get("minDistance_um")), "max": _number(node.get("maxDistance_um")),
            "nearest": int(nearest) if nearest else None}


def references(rule: dict, i: int, positions: list) -> list[int]:
    """The reference sites of site i: indices into positions, ascending."""
    here = positions[i]
    if here is None:
        return []
    found = []
    for j, p in enumerate(positions):
        if j == i or p is None:
            continue
        d = math.hypot(p[0] - here[0], p[1] - here[1])
        if rule.get("min") and d < rule["min"] - EPS:
            continue
        if rule.get("max") and d > rule["max"] + EPS:
            continue
        found.append((d, j))
    if rule.get("nearest"):
        found.sort(key=lambda t: (round(t[0] / EPS), t[1]))    # nearest first; the lower site on a tie
        found = found[:rule["nearest"]]
    return sorted(j for _, j in found)


def generate(rule: dict | None, positions: list) -> str:
    """The sdiffPairs of a group whose sites are at positions ((x, y) or None,
    in the group's channel order); "" when the rule is None, a position is
    missing, or a site has no reference."""
    if rule is None or len(positions) < 2 or any(p is None for p in positions):
        return ""
    elements = []
    for i in range(len(positions)):
        refs = references(rule, i, positions)
        if not refs:
            return ""
        names = [f"c{j}" for j in refs]
        elements.append(f"c{i} - {names[0]}" if len(refs) == 1
                        else f"c{i} - ({' + '.join(names)})/{len(refs)}")
    return ", ".join(elements)


def main(argv=None) -> int:
    import yaml
    import probe_geometry
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("probe")
    ap.add_argument("--min", type=float)
    ap.add_argument("--max", type=float)
    ap.add_argument("--nearest", type=int)
    ap.add_argument("--without", type=int)
    a = ap.parse_args(argv)
    with open(a.probe, encoding="utf-8") as fh:
        probe = (yaml.safe_load(fh) or {}).get("probeFile") or {}
    rule = rule_from_probe(probe)
    if a.min is not None or a.max is not None or a.nearest is not None:
        rule = {"min": _number(a.min), "max": _number(a.max), "nearest": a.nearest if a.nearest and a.nearest > 0 else None}
    for s, positions in enumerate(probe_geometry.shank_positions(probe)):
        if a.without is not None:
            positions = [p for k, p in enumerate(positions) if k != a.without]
        print(f"{s}\t{len(positions)}\t{generate(rule, positions) or '-'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
