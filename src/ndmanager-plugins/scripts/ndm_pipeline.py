#!/usr/bin/env python3
"""
ndm_pipeline.py -- a pipeline file (<session>.ndm.<name>.pipeline) unrolled into
the steps ndm_start runs: one per node, row and round.

The file (written by ndmanager's Pipeline tab):

    nodes:
      - id: n4
        type: ndm_extractspikes
        params: {method: standard}
        rows:                         # optional: a multi-node, run once per row;
          - {method: standard}        # each row's values override the params
          - {method: stderiv}
        rounds: '2'                   # optional, in a loop: only these rounds
        base: current                 # optional: current (default for signal
                                      # steps) | root | a lineage (e, es1, ...)
    edges:
      - {from: n4, to: n5, row: 2}    # row: from that row of n4 only
      - {from: n4, to: n6}            # no row from a multi-node: n6 runs once per row
    loops:
      - id: L1
        rounds: 2
        nodes: [n3, n4, n5, n6, n7]
        table: {n5.thresholdFactor: ['4.5', '3.5']}   # a parameter per round

A child of a multi-node inherits the row it hangs on as its context: a
parameter value ${name} is replaced by the context's value (by nothing where
the context has no such name; ${base} is left for the step, which knows its
signal base).  ${round} is the loop round.  An empty value
stays empty: the plugin's default.  A step's key is <node>[@r<round>], with
#<row path> where the node fans out over a multi-node's rows (n6#1, n6#2) or
has rows of its own; a node on one row keys as itself (n7@r1).
Nodes of a loop run round after round, in graph order within each round; a node
after the loop follows its last round.  A disabled node, or one not run in a
round, passes its parents on to its children.  The graph is acyclic (the
designer refuses cycles); a loop is the only repetition.

  ndm_pipeline.py plan FILE          the steps as JSON (one object per line):
      key, node, type, params [[name, value], ...], round, rows, context,
      base ("-" the session, "current", or the lineage codes the plan has
      reached: e, es1 -- see assign_bases), deps [keys], loop
  ndm_pipeline.py check FILE         the problems found, one per line (exit 1 if any)
  ndm_pipeline.py emit FILE DIR      for ndm_start: each step's parameters to
      DIR/<n>.params ("program: <type>", then "<name><TAB><value>" per line;
      NDM_NODE_PARAMS), and one tab-separated line per step on stdout:
      key, type, round, base, params file, deps (comma-separated), loop,
      digest (step_digest: what the step does; ndm_start re-runs a step done
      before when it changed)
"""
import json
import os
import re
import sys

ROOT_TYPE = "ndm_start"

# Steps that work on the recording's signal: they run on the signal base the
# plan has reached at that point (the session, then rat01-e, rat01-es1, ...),
# unless their node says otherwise (base: root | current | a lineage).  Every
# other step runs on the session itself.
SIGNAL_STEPS = frozenset("""
    ndm_hipass ndm_bandpass ndm_detectspikes ndm_extractspikes ndm_extractspikes_sdiff
    ndm_extractspikes_stderiv ndm_alignspikes ndm_spikecleaner ndm_denoiseuniform ndm_pca
    ndm_pca_stderiv ndm_pca_multichannel ndm_refeaturize ndm_klustakwik ndm_fiber-kit ndm_autoklusta
    ndm_reextractspikes ndm_subcluster_unmatched ndm_stripdat ndm_redetectspikes
    ndm_decomposecollisions ndm_localise ndm_lfp ndm_slicebinary ndm_gate
    ndm_estimatedrift ndm_applydrift ndm_driftcorrect ndm_drifttracker
""".split())
# Steps that run on the session whatever the plan has reached: conversion, the
# wide-band preparation before any cleaning, channel grouping (the session
# file), ndm_extractemg (which starts the lineage) and ndm_clean.  Every
# palette entry is in one of the two sets (test_pipeline_designer_defs.py), so
# a new plugin is placed on purpose.
SESSION_STEPS = frozenset("""
    ndm_start ndm_ncs2dat ndm_smr2dat ndm_aom2dat ndm_plx2dat ndm_edf2lfp ndm_nev2evt ndm_smr2evt
    ndm_nvt2spots ndm_tsp2sts ndm_smi2sts ndm_transcodevideo ndm_extractleds ndm_extractchannels
    ndm_reorderchannels ndm_mergedat ndm_resample ndm_concatenate ndm_extractemg ndm_setupgroups
    ndm_spikegrouper ndm_estimategeometry ndm_clean
""".split())


def produced_code(step, codes):
    """The lineage code a step adds to the signal base (ndm_lineage), or None:
    ndm_extractemg adds e, ndm_stripdat s<round> (its round, else 1 + the
    highest in the base) -- unless their naming is legacy."""
    p = dict(step["params"])
    if p.get("naming", "lineage") == "legacy":
        return None
    if step["type"] == "ndm_extractemg" and p.get("emgClean", "yes") != "no":
        return "e"
    if step["type"] == "ndm_stripdat":
        r = p.get("round", "")
        done = [int(c[1:]) for c in codes if c.startswith("s")]
        return f"s{int(r) if r.isdigit() else max(done, default=0) + 1}"
    return None


def assign_bases(steps):
    """Each step's base, from the plan itself: the lineage the steps before it
    produce (not what is on disk when it runs, so a re-run of round 1 still
    runs on round 1's recording).  "-" = the session, "current" = the newest
    on disk at run time (base: current), else the lineage codes ("e", "es1")."""
    codes = []
    for st in steps:
        explicit = st["base"]
        if explicit == "root":
            st["base"] = "-"
        elif explicit == "current":
            pass
        elif explicit:
            st["base"] = explicit
        else:
            st["base"] = ("".join(codes) or "-") if st["type"] in SIGNAL_STEPS else "-"
        c = produced_code(st, codes)
        if c:
            codes.append(c)
    return steps


class PipelineError(Exception):
    pass


def load(path):
    import yaml
    with open(path, encoding="utf-8") as fh:
        doc = yaml.safe_load(fh) or {}
    if not isinstance(doc, dict):
        raise PipelineError(f"{path}: not a mapping")

    def s(v):
        return "" if v is None else str(v)

    def whole(v, where):
        try:
            return int(str(v).strip())
        except ValueError:
            raise PipelineError(f"{where}: {v!r} is not a whole number") from None

    nodes = []
    for n in doc.get("nodes") or []:
        if not isinstance(n, dict) or not n.get("id"):
            continue
        params = n.get("params") or {}
        rows = n.get("rows") or []
        rounds = n.get("rounds")
        if rounds in (None, ""):
            rset = None
        else:
            rset = {whole(x, f"node {s(n['id'])}: rounds") for x in re.split(r"[ ,]+", str(rounds).strip()) if x}
        nodes.append({
            "id": s(n["id"]), "type": s(n.get("type")),
            "enabled": bool(n.get("enabled", True)),
            "params": [[s(k), s(v)] for k, v in (params.items() if isinstance(params, dict) else [])],
            "rows": [{s(k): s(v) for k, v in r.items()} for r in rows if isinstance(r, dict)],
            "rounds": rset,
            "base": s(n.get("base")),
        })
    ids = {n["id"] for n in nodes}
    edges = []
    for e in doc.get("edges") or []:
        if isinstance(e, dict) and e.get("from") in ids and e.get("to") in ids:
            row = e.get("row")
            edges.append({"from": s(e["from"]), "to": s(e["to"]),
                          "row": whole(row, f"edge {s(e['from'])} -> {s(e['to'])}: row")
                          if row not in (None, "") else None})
    loops = []
    for lp in doc.get("loops") or []:
        if not isinstance(lp, dict):
            continue
        members = [s(x) for x in (lp.get("nodes") or []) if s(x) in ids]
        table = {}
        for k, v in (lp.get("table") or {}).items():
            vals = v if isinstance(v, list) else [v]
            table[s(k)] = [s(x) for x in vals]
        lid = s(lp.get("id") or f"L{len(loops) + 1}")
        loops.append({"id": lid, "rounds": whole(lp.get("rounds") or 1, f"loop {lid}: rounds"),
                      "nodes": members, "table": table})
    return nodes, edges, loops


def check(nodes, edges, loops):
    problems = []
    by = {n["id"]: n for n in nodes}
    seen = {}
    for lp in loops:
        if lp["rounds"] < 1:
            problems.append(f"loop {lp['id']}: rounds must be at least 1")
        for m in lp["nodes"]:
            if m in seen:
                problems.append(f"node {m} is in loops {seen[m]} and {lp['id']}")
            seen[m] = lp["id"]
            if by[m]["type"] == ROOT_TYPE:
                problems.append(f"loop {lp['id']}: the root node cannot be in a loop")
        for k, vals in lp["table"].items():
            node, _, param = k.partition(".")
            if node not in lp["nodes"] or not param:
                problems.append(f"loop {lp['id']}: table entry {k!r} is not <node in the loop>.<param>")
            elif len(vals) != lp["rounds"]:
                problems.append(f"loop {lp['id']}: {k} has {len(vals)} value(s) for {lp['rounds']} round(s)")
    for e in edges:
        if e["row"] is not None:
            k = len(by[e["from"]]["rows"])
            if not 1 <= e["row"] <= max(k, 1) or k == 0:
                problems.append(f"edge {e['from']} -> {e['to']}: row {e['row']} but {e['from']} has {k} row(s)")
    # a loop must be convex: no path leaves it and comes back
    adj = {}
    for e in edges:
        adj.setdefault(e["from"], []).append(e["to"])
    for lp in loops:
        inside = set(lp["nodes"])
        outside_reach = set()
        stack = [t for m in inside for t in adj.get(m, []) if t not in inside]
        while stack:
            x = stack.pop()
            if x in outside_reach:
                continue
            outside_reach.add(x)
            for t in adj.get(x, []):
                if t in inside:
                    problems.append(f"loop {lp['id']}: the path through {x} leaves the loop and comes back")
                else:
                    stack.append(t)
    return problems


def _topo(ids, edges, order):
    """Kahn's algorithm over ids, ties in `order` (file order)."""
    pos = {n: i for i, n in enumerate(order)}
    indeg = {n: 0 for n in ids}
    adj = {n: [] for n in ids}
    for a, b in edges:
        if a in indeg and b in indeg and a != b:
            adj[a].append(b)
            indeg[b] += 1
    queue = sorted([n for n in ids if indeg[n] == 0], key=pos.get)
    out = []
    while queue:
        n = queue.pop(0)
        out.append(n)
        for m in adj[n]:
            indeg[m] -= 1
            if indeg[m] == 0:
                queue.append(m)
                queue.sort(key=pos.get)
    if len(out) != len(ids):
        raise PipelineError("the graph has a cycle")
    return out


RUNTIME = {"base"}                     # ${...} the step itself replaces (ndm_gate)
SUB_RE = re.compile(r"\$\{([A-Za-z_][A-Za-z0-9_]*)\}")


def plan(nodes, edges, loops):
    problems = check(nodes, edges, loops)
    if problems:
        raise PipelineError("; ".join(problems))
    by = {n["id"]: n for n in nodes}
    order = [n["id"] for n in nodes]
    loop_of = {m: lp for lp in loops for m in lp["nodes"]}
    group = {n: (loop_of[n]["id"] if n in loop_of else n) for n in order}
    gorder = []
    for n in order:
        if group[n] not in gorder:
            gorder.append(group[n])
    gedges = {(group[e["from"]], group[e["to"]]) for e in edges if group[e["from"]] != group[e["to"]]}
    groups = _topo(gorder, gedges, gorder)
    parents = {n: [] for n in order}
    for e in edges:
        parents[e["to"]].append(e)

    inst = {n: [] for n in order}          # node -> its instances in the latest round it ran
    steps = []

    def parent_instances(e, rnd, lp):
        """The instances of e's source this node hangs on (through skipped nodes)."""
        src = e["from"]
        got = inst_round.get((src, rnd)) if (lp is not None and src in lp["nodes"]) else None
        if got is None:
            got = inst[src]
        if e["row"] is not None:
            got = [i for i in got if i["own_row"] == e["row"]]
        return got

    inst_round = {}

    def instantiate(nid, rnd, lp):
        node = by[nid]
        plist = []
        for e in parents[nid]:
            plist.append(parent_instances(e, rnd, lp))
        runs = node["enabled"] and node["type"] != ROOT_TYPE and \
            (lp is None or node["rounds"] is None or rnd in node["rounds"])
        if not runs:
            # pass the parents through: the children hang on them
            through = [i for pl in plist for i in pl]
            res = through
        else:
            # one run per instance of the first parent that has several (a
            # multi-node's rows fan out); every other parent's instances are deps
            mi = next((k for k, pl in enumerate(plist) if len(pl) > 1), None)
            others = {i["key"] for k, pl in enumerate(plist) if k != mi for i in pl}
            if lp is not None and rnd > 1 and not any(e["from"] in lp["nodes"] for e in parents[nid]):
                # a round starts after the round before it
                others |= {i["key"] for m in lp["nodes"] for i in inst_round.get((m, rnd - 1), [])}
            if mi is not None:
                contexts = [(dict(i["context"], _rows=i["rows"]), sorted(others | {i["key"]}))
                            for i in plist[mi]]
            else:
                first = next((pl[0] for pl in plist if pl), None)
                contexts = [(dict(first["context"] if first else {}, _rows=first["rows"] if first else []),
                             sorted(others))]
            rows = node["rows"] or [{}]
            res = []
            for ctx, deps in contexts:
                for k, row in enumerate(rows, 1):
                    c = {kk: vv for kk, vv in ctx.items() if kk != "_rows"}
                    c.update(row)
                    if lp is not None:
                        c["round"] = str(rnd)
                    # the row path names an instance only where the node fans
                    # out over its parent's rows: a node on one row (or after
                    # a single node) keys as itself, n11@r1, not n11@r1#2
                    rpath = (list(ctx["_rows"]) if len(contexts) > 1 else []) + ([k] if node["rows"] else [])
                    key = nid + (f"@r{rnd}" if lp is not None else "") + \
                        ("#" + ".".join(map(str, rpath)) if rpath else "")
                    params = []
                    for name, val in node["params"]:
                        if name in row:
                            val = row[name]
                        if lp is not None and f"{nid}.{name}" in lp["table"]:
                            val = lp["table"][f"{nid}.{name}"][rnd - 1]
                        val = SUB_RE.sub(lambda m: c.get(m.group(1), m.group(0) if m.group(1) in RUNTIME else ""), val)
                        params.append([name, val])
                    for name, val in row.items():          # row values the node does not list
                        if name not in {p[0] for p in params}:
                            params.append([name, val])
                    if lp is not None:                     # and the loop table's
                        for tk, vals in lp["table"].items():
                            tn, _, name = tk.partition(".")
                            if tn == nid and name not in {p[0] for p in params}:
                                params.append([name, vals[rnd - 1]])
                    i = {"key": key, "node": nid, "type": node["type"], "params": params,
                         "round": rnd if lp is not None else 0, "rows": rpath,
                         "own_row": k if node["rows"] else None,
                         "context": c, "base": node["base"], "deps": deps,
                         "loop": lp["id"] if lp is not None else ""}
                    res.append(i)
                    steps.append(i)
        inst[nid] = res
        if lp is not None:
            inst_round[(nid, rnd)] = res

    for g in groups:
        lp = next((x for x in loops if x["id"] == g), None)
        if lp is None:
            instantiate(g, 0, None)
            continue
        inner = _topo(lp["nodes"], [(e["from"], e["to"]) for e in edges], order)
        for rnd in range(1, lp["rounds"] + 1):
            for nid in inner:
                instantiate(nid, rnd, lp)
    for s in steps:
        s.pop("own_row", None)
    return assign_bases(steps)


def step_digest(st):
    """12 hex digits naming what a step does: its type, base and parameters.  A
    step recorded as done under another digest has changed since it ran."""
    import hashlib
    text = json.dumps([st["type"], st["base"], st["params"]], ensure_ascii=True)
    return hashlib.sha1(text.encode()).hexdigest()[:12]


def chain_digests(steps):
    """{key: 12 hex digits} naming a step together with every step before it: its
    own digest and the chain digests of the steps it depends on.  A done step
    whose chain digest changed is stale: something before it ran differently."""
    import hashlib
    chain = {}
    for st in steps:                       # plan order: a step's deps come before it
        # a gate makes nothing: its own parameters (the waiting rule, the note) do
        # not make the steps after it stale
        own = "" if st["type"] == "ndm_gate" else step_digest(st)
        text = own + "".join(sorted(chain.get(d, d) for d in st["deps"]))
        chain[st["key"]] = hashlib.sha1(text.encode()).hexdigest()[:12]
    return chain


def emit(steps, outdir, out=sys.stdout):
    os.makedirs(outdir, exist_ok=True)
    chain = chain_digests(steps)
    for k, st in enumerate(steps, 1):
        pf = os.path.join(outdir, f"{k}.params")
        with open(pf, "w", encoding="utf-8") as fh:
            fh.write(f"program: {st['type']}\n")
            for name, val in st["params"]:
                fh.write(f"{name}\t{val.replace(chr(10), ' ').replace(chr(9), ' ')}\n")
        out.write("\t".join([st["key"], st["type"], str(st["round"]), st["base"] or "-", pf,
                              ",".join(st["deps"]) or "-", st["loop"] or "-", step_digest(st),
                              chain[st["key"]]]) + "\n")


def main(argv):
    if len(argv) < 2 or argv[0] not in ("plan", "check", "emit"):
        sys.stdout.write(__doc__)
        return 2
    import yaml
    try:
        nodes, edges, loops = load(argv[1])
        if argv[0] == "check":
            p = check(nodes, edges, loops)
            for x in p:
                print(x)
            return 1 if p else 0
        steps = plan(nodes, edges, loops)
        if argv[0] == "emit":
            emit(steps, argv[2])
            return 0
        for s in steps:
            print(json.dumps(s))
    except (PipelineError, OSError, yaml.YAMLError) as exc:
        sys.stderr.write(f"ndm_pipeline.py: {exc}\n")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
