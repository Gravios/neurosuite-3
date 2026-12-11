#!/usr/bin/env python3
"""
parameter_profiles.py — the profiles of parameter_profiles.yaml: read, checked,
and matched against a node's values.

A profile is a named set of values for parameters of a plugin that belong
together.  The Pipeline tab offers a plugin's profiles in a drop-down
(pipelinedesignerpage.cpp); match() is how it says which one a node has.
"""
import os

HERE = os.path.dirname(os.path.abspath(__file__))
PROFILES = os.path.join(HERE, "parameter_profiles.yaml")


def load(path: str = PROFILES) -> dict:
    """{plugin: [{name, about, set: {parameter: value}}]}, values as text."""
    import yaml
    with open(path, encoding="utf-8") as fh:
        doc = yaml.safe_load(fh) or {}
    return {plugin: [{"name": str(p["name"]), "about": " ".join(str(p.get("about", "")).split()),
                      "set": {k: ("" if v is None else str(v)) for k, v in (p.get("set") or {}).items()}}
                     for p in profiles]
            for plugin, profiles in doc.items()}


def problems(profiles: dict, parameters: dict) -> list[str]:
    """What is wrong with the profiles, given each palette plugin's parameters."""
    bad = []
    for plugin, plist in profiles.items():
        if plugin not in parameters:
            bad.append(f"{plugin}: not a plugin of the palette")
            continue
        names = [p["name"] for p in plist]
        for n in set(names):
            if names.count(n) > 1:
                bad.append(f"{plugin}: two profiles named {n}")
        keys = None
        for p in plist:
            if not p["name"].strip() or p["name"] != p["name"].strip():
                bad.append(f"{plugin}: a profile needs a name without blanks around it")
            if not p["about"]:
                bad.append(f"{plugin}/{p['name']}: no about")
            if not p["set"]:
                bad.append(f"{plugin}/{p['name']}: sets nothing")
            for k in p["set"]:
                if k not in parameters[plugin]:
                    bad.append(f"{plugin}/{p['name']}: no parameter {k}")
            if keys is not None and set(p["set"]) != keys:
                bad.append(f"{plugin}/{p['name']}: sets other parameters than the profiles before it "
                           f"({', '.join(sorted(set(p['set']) ^ keys))})")
            keys = set(p["set"]) if keys is None else keys
        for i, a in enumerate(plist):
            for b in plist[i + 1:]:
                if a["set"] == b["set"]:
                    bad.append(f"{plugin}: {a['name']} and {b['name']} set the same values")
    return bad


def match(plist: list, values) -> str:
    """The name of the profile whose every value the node has, or ''."""
    for p in plist:
        if all(str(values(k)).strip() == v for k, v in p["set"].items()):
            return p["name"]
    return ""
