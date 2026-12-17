#!/usr/bin/env python3
"""
parameter_choices.py — the choices of parameter_choices.yaml: read and checked.

The Pipeline tab's inspector offers a parameter's choices in a list on its field
(pipelineinspector.cpp); `from` names a command whose output lines replace the
listed values when it runs.
"""
import os

HERE = os.path.dirname(os.path.abspath(__file__))
CHOICES = os.path.join(HERE, "parameter_choices.yaml")


def load(path: str = CHOICES) -> dict:
    """{plugin: {parameter: {values: [..], from: [..], about: str, describe: {value: str}}}}, values as text."""
    import yaml
    with open(path, encoding="utf-8") as fh:
        doc = yaml.safe_load(fh) or {}
    out = {}
    for plugin, params in doc.items():
        out[plugin] = {}
        for name, c in (params or {}).items():
            c = c or {}
            out[plugin][str(name)] = {
                "values": ["" if v is None else str(v) for v in (c.get("values") or [])],
                "from": [str(w) for w in (c.get("from") or [])],
                "about": " ".join(str(c.get("about", "")).split()),
                "describe": {("" if k is None else str(k)): " ".join(str(v).split())
                             for k, v in (c.get("describe") or {}).items()},
            }
    return out


def problems(choices: dict, parameters: dict) -> list:
    """What is wrong with the choices, given each palette plugin's parameters."""
    bad = []
    for plugin, params in choices.items():
        if plugin not in parameters:
            bad.append(f"{plugin}: not a plugin of the palette")
            continue
        for name, c in params.items():
            if name not in parameters[plugin]:
                bad.append(f"{plugin}.{name}: not a parameter of the plugin")
            if not c["values"]:
                bad.append(f"{plugin}.{name}: no values (the list when `from` fails)")
            if len(set(c["values"])) != len(c["values"]):
                bad.append(f"{plugin}.{name}: a value is listed twice")
            for v in c.get("describe", {}):
                if v not in c["values"]:
                    bad.append(f"{plugin}.{name}: describe names {v!r}, which is not one of its values")
            if c["from"] and any(w.startswith("$") or "|" in w or ";" in w for w in c["from"]):
                bad.append(f"{plugin}.{name}: `from` is a command and its arguments, not shell")
    return bad
