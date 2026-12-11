#!/usr/bin/env python3
"""
parameter_links.py — the links of parameter_links.yaml: read, checked, and
resolved on a pipeline graph.

A link says that a step's parameter names what an earlier step wrote, and so
follows that step's parameter.  resolve() is what the Pipeline tab computes
(pipelinedesignerpage.cpp, ndmResolveLink); test_parameter_links.py compares
the two.
"""
import os
import re

HERE = os.path.dirname(os.path.abspath(__file__))
LINKS = os.path.join(HERE, "parameter_links.yaml")


def load(path: str = LINKS) -> list[dict]:
    """The links, flat: one entry per (plugin, parameter) that follows,
    {plugin, param, sources: [{plugin, param, constant, suffixParam,
    suffixText}], why}, in the file's order.  A source with neither param
    nor constant is a step the value is not followed through."""
    import yaml
    with open(path, encoding="utf-8") as fh:
        doc = yaml.safe_load(fh) or {}
    out = []
    for link in doc.get("links", []):
        param = link["param"]
        gives = link.get("gives") or {}
        suffix = link.get("suffix") or {}
        if "same" in link:
            targets = list(link["same"])
            sources = [(p, param) for p in list(link.get("starts") or []) + list(link["same"])]
        else:
            targets = [link["to"]]
            sources = [tuple(s.split(".", 1)) for s in link["from"]]
        srcs = [{"plugin": p, "param": q, "constant": "",
                 "suffixParam": (suffix.get(p) or {}).get("param", ""),
                 "suffixText": (suffix.get(p) or {}).get("text", "")} for p, q in sources]
        srcs += [{"plugin": p, "param": "", "constant": str(v), "suffixParam": "", "suffixText": ""}
                 for p, v in gives.items()]
        srcs += [{"plugin": p, "param": "", "constant": "", "suffixParam": "", "suffixText": ""}
                 for p in link.get("stops") or []]
        for t in targets:
            out.append({"plugin": t, "param": param, "sources": srcs,
                        "why": " ".join(str(link.get("why", "")).split())})
    return out


def problems(links: list[dict], parameters: dict, aliases=()) -> list[str]:
    """What is wrong with the links, given each palette plugin's parameter
    names (and the plugins that have none: the aliases)."""
    bad, seen = [], set()
    for l in links:
        key = (l["plugin"], l["param"])
        if key in seen:
            bad.append(f"{l['plugin']}.{l['param']}: linked twice")
        seen.add(key)
        if l["plugin"] not in parameters:
            bad.append(f"{l['plugin']}: not a plugin of the palette")
        elif l["param"] not in parameters[l["plugin"]]:
            bad.append(f"{l['plugin']}: no parameter {l['param']}")
        if not l["why"]:
            bad.append(f"{l['plugin']}.{l['param']}: no why")
        for s in l["sources"]:
            if s["plugin"] not in parameters and s["plugin"] not in aliases:
                bad.append(f"{l['plugin']}.{l['param']}: source {s['plugin']} is not a plugin of the palette")
                continue
            if s["constant"] or not s["param"]:
                continue
            have = parameters.get(s["plugin"], [])
            if s["param"] not in have:
                bad.append(f"{l['plugin']}.{l['param']}: {s['plugin']} has no parameter {s['param']}")
            if s["suffixParam"] and s["suffixParam"] not in have:
                bad.append(f"{l['plugin']}.{l['param']}: {s['plugin']} has no parameter {s['suffixParam']}")
    return bad


def normal(value: str) -> str:
    """A value as it is compared: no blanks around it or its list items."""
    return ",".join(p.strip() for p in str(value).split(",")) if "," in str(value) else str(value).strip()


def source_values(src: dict, node: dict, row: int, defaults: dict) -> list[str]:
    """What the source gives at a node reached through its row (0 = the main
    port): one value, or one per row of a multi-node whose rows set it."""
    if src["constant"]:
        return [src["constant"]]
    dflt = defaults.get(node["type"], {})

    def get(params, name):
        return params.get(name, "")

    def one(rowp):
        v = (rowp or {}).get(src["param"], "") or get(node["params"], src["param"]) or dflt.get(src["param"], "")
        v = normal(v)
        if src["suffixParam"]:
            f = ((rowp or {}).get(src["suffixParam"], "") or get(node["params"], src["suffixParam"])
                 or dflt.get(src["suffixParam"], "")).strip()
            if re.fullmatch(r"\d+", f) and int(f) >= 2:
                tag = src["suffixText"]
                v = ",".join(i if (not i or re.search(re.escape(tag) + r"\d", i)) else i + tag + str(int(f))
                             for i in v.split(","))
        return v

    rows = node.get("rows") or []
    if 1 <= row <= len(rows):
        return [one(rows[row - 1])]
    if rows and any(src["param"] in r or (src["suffixParam"] and src["suffixParam"] in r) for r in rows):
        return [one(r) for r in rows]
    return [one(None)]


def resolve(link: dict, node_id: str, nodes: dict, edges: list, defaults: dict) -> dict:
    """Where the linked parameter of a node stands: {state, value, sources,
    values}.  state: open (no source before the node), follows, differs,
    unclear (the nearest sources do not give one value)."""
    by_src = {s["plugin"]: s for s in link["sources"]}
    node = nodes[node_id]
    own = normal(node["params"].get(link["param"], "") or defaults.get(node["type"], {}).get(link["param"], ""))
    seen, level = {node_id}, [(e[0], e[2]) for e in edges if e[1] == node_id]
    while level:
        found, nxt, here = [], [], []
        for nid, row in level:
            if nid not in nodes:
                continue
            src = by_src.get(nodes[nid]["type"])
            if src and not src["param"] and not src["constant"]:
                continue                       # not followed through this step
            if src:
                found.append((nid, row))
            here.append(nid)
        if found:
            values, ids = [], []
            for nid, row in found:
                for v in source_values(by_src[nodes[nid]["type"]], nodes[nid], row, defaults):
                    if v not in values:
                        values.append(v)
                if nid not in ids:
                    ids.append(nid)
            if len(values) != 1:
                return {"state": "unclear", "value": "", "sources": ids, "values": values}
            return {"state": "follows" if own == values[0] else "differs",
                    "value": values[0], "sources": ids, "values": values}
        for nid in here:
            if nid in seen:
                continue
            seen.add(nid)
            nxt.extend((e[0], e[2]) for e in edges if e[1] == nid and e[0] not in seen)
        level = nxt
    return {"state": "open", "value": "", "sources": [], "values": []}
