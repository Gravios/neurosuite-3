#!/usr/bin/env python3
"""
parameter_conditions.py — the conditions of parameter_conditions.yaml: read,
check, evaluate.

The grammar (parameter_conditions.yaml describes it) is small on purpose: the
Pipeline tab evaluates the same text in C++ (pipelinedefs.cpp,
conditionHolds), and src/ndmanager-plugins/test/test_parameter_conditions.py
holds the two to the same answers.

copyright (C) 2026 neurosuite-3 contributors  GPL-3.0-or-later
"""
from __future__ import annotations

import fnmatch
import os
import re

HERE = os.path.dirname(os.path.abspath(__file__))
CONDITIONS = os.path.join(HERE, "parameter_conditions.yaml")

TERM = re.compile(r"^([A-Za-z][\w.]*)\s*(!=|<=|=|>)\s*(.*)$")


def parse(text: str) -> list[list[tuple[str, str, list[str]]]]:
    """A condition as alternatives of conjunctions of (name, op, values);
    op is '=', '!=', '>0' or '<=0'.  ValueError on text that is not one."""
    alts = []
    for alt in text.split("||"):
        terms = []
        for term in alt.split("&&"):
            m = TERM.match(term.strip())
            if not m:
                raise ValueError(f"not a condition: {term.strip()!r}")
            name, op, rest = m.group(1), m.group(2), m.group(3).strip()
            if op in (">", "<="):
                if rest != "0":
                    raise ValueError(f"{name} {op} {rest}: only > 0 and <= 0 are compared")
                terms.append((name, op + "0", []))
            else:
                values = [v.strip() for v in rest.split("|")]
                if op == "=" and "" in values:
                    raise ValueError(f"{name} =: an empty alternative (use {name} != for 'set')")
                terms.append((name, op, values))
        alts.append(terms)
    return alts


def normal(text: str) -> str:
    """The condition in one spelling (what the .inc carries)."""
    out = []
    for terms in parse(text):
        t = []
        for name, op, values in terms:
            if op in (">0", "<=0"):
                t.append(f"{name} {op[:-1]} 0")
            else:
                t.append(f"{name} {op} {'|'.join(values)}".rstrip())
        out.append(" && ".join(t))
    return " || ".join(out)


def names(text: str) -> list[str]:
    """The parameters a condition looks at."""
    return list(dict.fromkeys(n for terms in parse(text) for n, _, _ in terms))


def _items(value: str) -> list[str]:
    return [v for v in re.split(r"[,\s]+", value.strip()) if v] or [""]


def holds(text: str, value) -> bool:
    """Whether the condition holds; value(name) is the parameter's value."""
    for terms in parse(text):
        ok = True
        for name, op, values in terms:
            v = value(name) or ""
            if op in (">0", "<=0"):
                try:
                    pos = float(v.strip()) > 0
                except ValueError:
                    pos = False
                ok = pos if op == ">0" else not pos
            else:
                hit = any(fnmatch.fnmatchcase(item, pat) for item in _items(v) for pat in values)
                ok = hit if op == "=" else not hit
            if not ok:
                break
        if ok:
            return True
    return False


def load(path: str = CONDITIONS) -> dict:
    """{plugin: {"assume": {name: value}, "when": {param: condition}, "rules": [...]}}."""
    import yaml
    with open(path, encoding="utf-8") as fh:
        doc = yaml.safe_load(fh) or {}
    out = {}
    for plugin, body in doc.items():
        when = {}
        for rule in body.get("rules") or []:
            cond = normal(str(rule["when"]))
            for p in rule["params"]:
                if p in when:
                    raise ValueError(f"{plugin}: {p} is in two rules (write one condition with ||)")
                when[p] = cond
        out[plugin] = {"assume": {str(k): str(v) for k, v in (body.get("assume") or {}).items()},
                       "when": when, "rules": body.get("rules") or []}
    return out


def problems(conditions: dict, parameters: dict) -> list[str]:
    """What is wrong with the conditions, given {plugin: [parameter names]}."""
    bad = []
    for plugin, body in conditions.items():
        if plugin not in parameters:
            bad.append(f"{plugin}: no such plugin in the palette")
            continue
        have = set(parameters[plugin])
        for p, cond in body["when"].items():
            if p not in have:
                bad.append(f"{plugin}: {p} is not a parameter of the plugin")
            for n in names(cond):
                if n not in have:
                    bad.append(f"{plugin}: {p} depends on {n}, which is not a parameter of the plugin")
        for n in body["assume"]:
            if n not in have:
                bad.append(f"{plugin}: assume names {n}, which is not a parameter of the plugin")
            elif not any(n in names(c) for c in body["when"].values()):
                bad.append(f"{plugin}: assume names {n}, which no condition looks at")
        # a parameter must not decide itself, directly or through others
        for p in body["when"]:
            seen, stack = set(), [p]
            while stack:
                for n in names(body["when"][stack.pop()]):
                    if n == p:
                        bad.append(f"{plugin}: {p} depends on itself")
                        stack = []
                        break
                    if n not in seen and n in body["when"]:
                        seen.add(n)
                        stack.append(n)
    return bad


def applies(plugin_conditions: dict, param: str, value, depth: int = 0) -> bool:
    """Whether a parameter is shown: its condition holds (an empty value of a
    deciding parameter is the assumed one) and each parameter that decides it
    is itself shown."""
    cond = plugin_conditions["when"].get(param)
    if not cond or depth > 8:
        return True
    assume = plugin_conditions["assume"]
    def eff(n):
        return (value(n) or "").strip() or assume.get(n, "")
    return holds(cond, eff) and all(applies(plugin_conditions, n, value, depth + 1) for n in names(cond))
