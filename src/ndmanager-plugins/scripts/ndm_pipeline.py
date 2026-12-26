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
    connectors: vertical              # optional, for ndmanager's drawing only:
                                      # the graph runs downwards (not read here)

A child of a multi-node inherits the row it hangs on as its context: a
parameter value ${name} is replaced by the context's value (by nothing where
the context has no such name; ${base} is left for the step, which knows its
signal base).  ${round} is the loop round.  An empty value
stays empty: the plugin's default.  A step's key is <node>[@r<round>], with
#<row path> where the node fans out over a multi-node's rows (n6#1, n6#2) or
has rows of its own; a node on one row keys as itself (n7@r1).
Nodes of a loop run round after round, in graph order within each round; a node
after the loop follows its last round.  A disabled node, or one not run in a
round, passes its parents on to its children, each parent as a dependency of
its own: a child behind such a node with two parents runs once and waits for
both; only the rows of one multi-node run a child once per row.  Every step
has a key of its own (unique_keys).  The graph is acyclic (the
designer refuses cycles); a loop is the only repetition.

  ndm_pipeline.py plan FILE          the steps as JSON (one object per line):
      key, node, type, params [[name, value], ...], round, rows, context,
      base ("-" the session, "current", or the lineage codes the plan has
      reached: e, es1 -- see assign_bases), deps [keys], loop
  ndm_pipeline.py check FILE         the problems found, one per line (exit 1 if any)
  ndm_pipeline.py emit FILE DIR      for ndm_start: each step's parameters to
      DIR/<n>.params ("program: <type>", then "<name><TAB><value>" per line;
      NDM_NODE_PARAMS), the parameters of the steps before it to
      DIR/<n>.upstream (one such section per step type; upstream_params;
      NDM_UPSTREAM_PARAMS), and one tab-separated line per step on stdout:
      key, type, round, base, params file, deps (comma-separated), loop,
      digest (step_digest: what the step does; ndm_start re-runs a step done
      before when it changed), chain digest (chain_digests)
  ndm_pipeline.py params TYPE SESSION [LINEAGE]   what the session's pipeline file
      gives the step TYPE on the signal base SESSION-LINEAGE (without one: the
      session itself), for a step that is not run by ndm_start: "program: TYPE", then "<name><TAB><value>" per
      line, then "node<TAB><key><TAB><file>" on stderr (step_settings).  Exit 3
      when there is no pipeline file, or no such step in it for this base.
      The pipeline file is only read, never written.
  ndm_pipeline.py status [--pipeline NAME] [--short | --json] [SESSION [DIR ...]]
      where the run is, from the plan and the run's .state and .gates files
      (`ndm status`; see STATUS_HELP)
"""
import json
import os
import re
import sys
from pathlib import Path

ROOT_TYPE = "ndm_start"

# Steps that work on the recording's signal: they run on the signal base the
# plan has reached at that point (the session, then rat01-e, rat01-es1, ...),
# unless their node says otherwise (base: root | current | a lineage).  Every
# other step runs on the session itself.
SIGNAL_STEPS = frozenset(["ndm_hipass", "ndm_bandpass", "ndm_detectspikes", "ndm_extractspikes", "ndm_extractspikes_sdiff", "ndm_extractspikes_stderiv", "ndm_alignspikes", "ndm_spikecleaner", "ndm_denoiseuniform", "ndm_pca", "ndm_pca_stderiv", "ndm_pca_multichannel", "ndm_refeaturize", "ndm_klustakwik", "ndm_fiber-kit", "ndm_autoklusta", "ndm_reextractspikes", "ndm_subcluster_unmatched", "ndm_stripdat", "ndm_redetectspikes", "ndm_decomposecollisions", "ndm_localise", "ndm_lfp", "ndm_slicebinary", "ndm_gate", "ndm_estimatedrift", "ndm_applydrift", "ndm_driftcorrect", "ndm_drifttracker"])
# Steps that run on the session whatever the plan has reached: conversion, the
# wide-band preparation before any cleaning, channel grouping (the session
# file), ndm_extractemg (which starts the lineage) and ndm_clean.  Every
# palette entry is in one of the two sets (test_pipeline_designer_defs.py), so
# a new plugin is placed on purpose.
SESSION_STEPS = frozenset(["ndm_start", "ndm_ncs2dat", "ndm_smr2dat", "ndm_aom2dat", "ndm_plx2dat", "ndm_edf2lfp", "ndm_nev2evt", "ndm_smr2evt", "ndm_nvt2spots", "ndm_tsp2sts", "ndm_smi2sts", "ndm_transcodevideo", "ndm_extractleds", "ndm_extractchannels", "ndm_reorderchannels", "ndm_mergedat", "ndm_resample", "ndm_concatenate", "ndm_extractemg", "ndm_setupgroups", "ndm_spikegrouper", "ndm_estimategeometry", "ndm_clean"])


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
    indeg = dict.fromkeys(ids, 0)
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


def unique_keys(steps):
    """The steps, when each has a key of its own.  A key names a step's state, its gate and what it
    writes; two steps under one key would run twice and be recorded once."""
    seen = set()
    for st in steps:
        if st["key"] in seen:
            raise PipelineError(f"two steps of the plan are both {st['key']} (node {st['node']}): "
                                f"the pipeline cannot be run as it is")
        seen.add(st["key"])
    return steps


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
    # node -> what its children hang on, as groups: [its own instances] for a
    # node that runs; for one that does not (disabled, the root, left out of
    # this round) the groups of its parents, each kept apart.  A group of
    # several instances is always one node's rows, which a child fans out
    # over; two parents seen through a node that does not run are two groups,
    # each a dependency, not a fan of two.
    groups_of = {n: [] for n in order}
    steps = []

    def parent_groups(e, rnd, lp):
        """The groups of instances this node hangs on through edge e (through skipped nodes)."""
        src = e["from"]
        got = groups_round.get((src, rnd)) if (lp is not None and src in lp["nodes"]) else None
        if got is None:
            got = groups_of[src]
        if e["row"] is not None:
            got = [[i for i in g if i["own_row"] == e["row"]] for g in got]
        return got

    inst_round = {}
    groups_round = {}

    def instantiate(nid, rnd, lp):
        node = by[nid]
        plist, seen = [], set()
        for e in parents[nid]:
            for g in parent_groups(e, rnd, lp):
                sig = tuple(i["key"] for i in g)
                if sig not in seen:                # the same instances by another path count once
                    seen.add(sig)
                    plist.append(g)
        runs = node["enabled"] and node["type"] != ROOT_TYPE and \
            (lp is None or node["rounds"] is None or rnd in node["rounds"])
        if not runs:
            # pass the parents through: the children hang on them, group by group
            res, had = [], set()
            for g in plist:
                for i in g:
                    if i["key"] not in had:
                        had.add(i["key"])
                        res.append(i)
            mine = [g for g in plist if g]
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
                        val = SUB_RE.sub(lambda m, c=c: c.get(m.group(1), m.group(0) if m.group(1) in RUNTIME else ""), val)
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
            mine = [res]
        inst[nid] = res
        groups_of[nid] = mine
        if lp is not None:
            inst_round[(nid, rnd)] = res
            groups_round[(nid, rnd)] = mine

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
    return assign_bases(unique_keys(steps))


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


def upstream_params(steps):
    """{key: {type: [[name, value], ...]}}: for each step, the parameters the
    steps before it were given, by step type -- what a step sees when it asks
    for another step's parameter (ndm_extractspikes asks ndm_detectspikes for
    its method, to name the .res).  For each type, the nearest steps before it
    (fewest edges back) count; where several are equally near, a parameter
    counts only when they all set it to one value.  Values that are not set
    (empty) are left out: the session file's entry answers, as it does for a
    type with no step before.  The step's own type is not listed."""
    by = {st["key"]: st for st in steps}
    out = {}
    for st in steps:
        found, seen, level = {}, {st["key"]}, [d for d in st["deps"] if d in by]
        while level:
            here, nxt = {}, []
            for k in level:
                if k in seen:
                    continue
                seen.add(k)
                here.setdefault(by[k]["type"], []).append(by[k])
                nxt.extend(d for d in by[k]["deps"] if d in by)
            for typ, group in here.items():
                if typ in found or typ == st["type"]:
                    continue
                sets = [{n: v for n, v in g["params"] if v != ""} for g in group]
                found[typ] = [[n, v] for n, v in sets[0].items()
                              if all(s.get(n) == v for s in sets[1:])]
            level = nxt
        out[st["key"]] = {t: p for t, p in found.items() if p}
    return out


def emit(steps, outdir, out=sys.stdout):
    os.makedirs(outdir, exist_ok=True)
    chain = chain_digests(steps)
    upstream = upstream_params(steps)
    def clean(v):
        return v.replace(chr(10), ' ').replace(chr(9), ' ')
    for k, st in enumerate(steps, 1):
        pf = os.path.join(outdir, f"{k}.params")
        with open(pf, "w", encoding="utf-8") as fh:
            fh.write(f"program: {st['type']}\n")
            for name, val in st["params"]:
                fh.write(f"{name}\t{clean(val)}\n")
        with open(os.path.join(outdir, f"{k}.upstream"), "w", encoding="utf-8") as fh:
            for typ, params in upstream[st["key"]].items():
                fh.write(f"program: {typ}\n")
                for name, val in params:
                    fh.write(f"{name}\t{clean(val)}\n")
        out.write("\t".join([st["key"], st["type"], str(st["round"]), st["base"] or "-", pf,
                              ",".join(st["deps"]) or "-", st["loop"] or "-", step_digest(st),
                              chain[st["key"]]]) + "\n")


def pipeline_file(root, name=None):
    """The pipeline file of the session <root> (<dir>/<session>): beside the
    parameter file, which is beside the session directory or in it, as ndm_start
    looks for it.  NAME: $NDM_PIPELINE, or default.  None when there is none."""
    name = name or os.environ.get("NDM_PIPELINE") or "default"
    d, s = os.path.split(os.path.abspath(root))
    for home in ([os.path.dirname(d)] if os.path.basename(d) == s else []) + [d]:
        f = os.path.join(home, f"{s}.ndm.{name}.pipeline")
        if os.path.isfile(f):
            return f
    return None


def step_settings(steps, typ, lineage):
    """(key, [[name, value], ...]) of the last step TYP the plan runs on the base
    with this lineage ("" = the session itself).  When the plan has none there,
    the parameters all steps TYP agree on -- a base the plan does not reach is
    given what every other base gets -- or None when they differ or there is no
    such step.  Values that are not set (empty) are left out."""
    of = [st for st in steps if st["type"] == typ]
    here = [st for st in of if st["base"] == (lineage or "-")]
    given = [[[n, v] for n, v in st["params"] if v != ""] for st in of]
    if here:
        return here[-1]["key"], given[of.index(here[-1])]
    if of and all(sorted(g) == sorted(given[0]) for g in given[1:]):
        return of[-1]["key"], given[-1]
    return None


def params_main(argv):
    if len(argv) not in (2, 3):
        sys.stderr.write("usage: ndm_pipeline.py params TYPE SESSION [LINEAGE]\n")
        return 2
    typ, root = argv[:2]
    f = pipeline_file(root)
    if f is None:
        return 3
    import yaml
    try:
        steps = plan(*load(f))
        found = step_settings(steps, typ, argv[2] if len(argv) == 3 else "")
    except (PipelineError, OSError, yaml.YAMLError) as exc:
        sys.stderr.write(f"{f}: {exc}\n")
        return 1
    if found is None:
        if any(st["type"] == typ for st in steps):
            sys.stderr.write(f"the {typ} nodes of {os.path.basename(f)} differ, and none runs on "
                             f"{'-'.join([os.path.basename(root)] + argv[2:])}\n")
        return 3
    key, params = found
    sys.stdout.write(f"program: {typ}\n")
    for n, v in params:
        sys.stdout.write(f"{n}\t{v.replace(chr(10), ' ').replace(chr(9), ' ')}\n")
    sys.stderr.write(f"node\t{key}\t{f}\n")
    return 0


# ── status: where a run is ────────────────────────────────────────────────────

def _per_session_plugins():
    """The plugins ndm_start runs once per session file, outside the plan (its
    PER_SESSION_PLUGINS, read from the ndm_start beside this script)."""
    try:
        text = Path(os.path.join(os.path.dirname(os.path.abspath(__file__)), "ndm_start")).read_text(encoding="utf-8")
        m = re.search(r"^PER_SESSION_PLUGINS=\((.*?)^\)", text, re.S | re.M)
        return frozenset(m.group(1).split()) if m else frozenset()
    except OSError:
        return frozenset()


def _last_lines(path, ncol):
    """{key: fields of its last line} and, per key, every line, of a tab-separated run file."""
    last, every = {}, {}
    try:
        with open(path, encoding="utf-8") as fh:
            for line in fh:
                f = line.rstrip("\n").split("\t")
                if len(f) < 2:
                    continue
                f += [""] * (ncol - len(f))
                last[f[0]] = f
                every.setdefault(f[0], []).append(f)
    except OSError:
        pass
    return last, every


def _alive(where):
    """A step recorded as running by <pid>@<host>: True running, False not, None unknown (another host)."""
    import socket
    pid, _, host = where.partition("@")
    if not pid.isdigit():
        return None
    if host and host != socket.gethostname():
        return None
    try:
        os.kill(int(pid), 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    return True


def lock_status(lock_dir):
    """The run lock of a session (ndm_start: SESSION.ndm.lock), or None when there is none:
    {state: alive | step | stale | other-host | making, pid, host, since, pipeline[, pgid, key]}."""
    import socket
    import subprocess
    try:
        f = (Path(os.path.join(lock_dir, "owner")).read_text(encoding="utf-8").splitlines(keepends=True) or [""])[0].rstrip("\n").split("\t")
    except OSError:
        # made, its owner not written yet: a run is taking it this instant
        return {"state": "making", "pid": "", "host": "", "since": "", "pipeline": ""} if os.path.isdir(lock_dir) else None
    f += [""] * (5 - len(f))
    lock = {"state": "stale", "pid": f[0], "host": f[1], "since": f[3], "pipeline": f[4]}
    if f[1] != socket.gethostname():
        lock["state"] = "other-host"
        return lock
    if f[0].isdigit():
        started = subprocess.run(["ps", "-o", "lstart=", "-p", f[0]], capture_output=True, text=True,
                                 env=dict(os.environ, LC_ALL="C")).stdout
        if started.strip() and " ".join(started.split()) == f[2]:
            lock["state"] = "alive"
            return lock
    try:
        pgid, key = (Path(os.path.join(lock_dir, "step")).read_text(encoding="utf-8").splitlines(keepends=True) or [""])[0].rstrip("\n").split("\t")[:2]
        # a process of the step's group that runs (not one that is over and not yet collected)
        groups = subprocess.run(["ps", "-A", "-o", "pgid=", "-o", "stat="], capture_output=True, text=True,
                                env=dict(os.environ, LC_ALL="C")).stdout.split("\n")
        if any(g.split()[:1] == [str(int(pgid))] and not g.split()[1].startswith("Z") for g in groups if len(g.split()) > 1):
            lock.update(state="step", pgid=pgid, key=key)
    except (OSError, ValueError):
        pass
    return lock


def _file_stamp(path):
    """"<size>:<mtime>" as ndm_start records it for a step's recording; "" when the file is not there."""
    try:
        st = os.stat(path)
        return f"{st.st_size}:{int(st.st_mtime)}"
    except OSError:
        return ""


def run_status(steps, loops, state_file, gates_file, directory="", session=""):
    """Each step of the plan with what the run files say of it, as ndm_start will
    treat it in its next run, and the stage the run is at.

    A step's status: done | stale (done, from what a step before it gave before
    that changed) | changed (done with other parameters: runs again) | running |
    interrupted (recorded as running, its ndm_start is gone: runs again) |
    waiting (a gate not released) | released (a gate released, not passed yet) |
    failed | missing (its inputs) | blocked (a step it needs did not complete) |
    pending.  A conversion step (ndm_start's per-session plugins) also carries
    `pieces`: its raw pieces, each done | running | interrupted | failed | missing
    (no input of this kind for the piece, which does not fail the step)."""
    last, every = _last_lines(state_file, 10)
    gates, _ = _last_lines(gates_file, 4)
    chain = chain_digests(steps)
    per_session = _per_session_plugins()
    rounds = {lp["id"]: lp["rounds"] for lp in loops}
    out, status = [], {}
    for st in steps:
        key, rec = st["key"], last.get(st["key"])
        row = {"key": key, "node": st["node"], "type": st["type"], "round": st["round"],
               "rounds": rounds.get(st["loop"], 0), "loop": st["loop"], "base": st["base"],
               "status": "pending", "time": rec[2] if rec else "", "note": "",
               "deps": list(st["deps"])}
        bad = [d for d in st["deps"] if status.get(d) in ("failed", "missing", "blocked")]
        if bad:
            row["status"], row["note"] = "blocked", f"{bad[0]} did not complete"
        elif rec is None:
            pass
        elif rec[1] == "done":
            dig = rec[3] or "?"
            if dig not in ("?", step_digest(st)):
                row["status"], row["note"] = "changed", "its parameters or base changed since it ran: runs again"
            else:
                up = next((d for d in st["deps"] if status.get(d) in ("changed", "stale", "interrupted")), "")
                if not up and rec[4] not in ("", "?", chain[key]):
                    up = "a step before it"
                # what it was made from (ndm_start: "What a done step was made from"): a step
                # it depends on has run again since, or its recording was replaced or changed
                if not up:
                    for pair in filter(None, rec[8].split(",")):
                        d, _, token = pair.partition("=")
                        dep = last.get(d)
                        if dep and dep[1] == "done" and dep[7] and dep[7] != token:
                            up = f"{d} ran again since"
                            break
                changed = ""
                if not up and rec[9] and st["base"] != "current" and directory:
                    name = _base_name(session, st["base"]) + ".dat"
                    now = _file_stamp(os.path.join(directory, name))
                    if now and now != rec[9]:
                        up = changed = name
                if up:
                    row["status"] = "stale"
                    row["note"] = (f"what it let pass has changed ({up}): the gate closes again" if st["type"] == "ndm_gate"
                                   else f"done on {changed} as it was before it was replaced or changed (NDM_RERUN=1 runs all)"
                                   if changed
                                   else f"done before {up} (NDM_RERUN=1 runs all)" if up.endswith("ran again since")
                                   else f"done from what {up} gave before that changed (NDM_RERUN=1 runs all)")
                else:
                    row["status"] = "done"
        elif rec[1] == "paused":
            g = gates.get(key)
            row["status"] = "released" if g and g[1] == "released" else "waiting"
            if g:
                row["time"] = g[2]
        elif rec[1] == "running":
            alive = _alive(rec[5])
            row["status"] = "interrupted" if alive is False else "running"
            if alive is None and rec[5]:
                row["note"] = f"started by {rec[5]}"
        elif rec[1] in ("failed", "missing"):
            row["status"] = rec[1]
        elif rec[1] == "partial":
            # exit 13: part made, part failed; the steps after it ran; run again to retry
            row["status"] = "partial"
            row["note"] = "partly done: the next run retries what failed"
        # how long it took: from its last "running" line to the "done" after it
        lines = every.get(key, [])
        if row["status"] == "done" and len(lines) >= 2 and lines[-2][1] == "running":
            row["seconds"] = _seconds(lines[-2][2], lines[-1][2])
        # a conversion step runs once per raw piece of the session, each with a state
        # line <key>/<piece>; the step's own line holds the outcome over all of them
        if st["type"] in per_session:
            row["pieces"] = [{"name": k[len(key) + 1:], "status": ("interrupted" if f[1] == "running" and _alive(f[5]) is False else f[1]),
                              "time": f[2]} for k, f in last.items() if k.startswith(key + "/")]
            if not row["pieces"] and row["status"] == "pending":
                row["note"] = "once per raw piece of the session"
            elif not row["pieces"] and row["status"] == "done":
                row["note"] = "no raw pieces: nothing to convert"
        par = dict(st["params"])
        if st["type"] == "ndm_gate":
            row["gate_note"] = par.get("note", "")
            row["gate_waits"] = par.get("waitFor", "") or "manual"
        # what tells two steps of one plugin apart: the method, or the profile and what it overrides
        row["detail"] = " ".join(v for v in (par.get("method", ""), par.get("profile", ""),
                                             par.get("profileOverrides", "")) if v)
        status[key] = row["status"]
        out.append(row)

    live = out
    def count(*names):
        return sum(r["status"] in names for r in live)
    def first(*names):
        return next((r for r in live if r["status"] in names), None)
    nxt = first("pending", "changed", "interrupted", "released", "waiting", "failed", "missing", "partial")
    stage = {"done": count("done"), "steps": len(live), "state": "", "step": None, "next": nxt and nxt["key"]}
    if first("running"):
        stage["state"], stage["step"] = "running", first("running")
    elif first("waiting"):
        stage["state"], stage["step"] = "paused", first("waiting")
    elif first("failed", "missing"):
        stage["state"], stage["step"] = "failed", first("failed", "missing")
    elif first("released"):
        stage["state"], stage["step"] = "released", first("released")
        after = next((r for r in live[live.index(stage["step"]) + 1:] if r["status"] != "done"), None)
        stage["next"] = after and after["key"]
    elif not last:
        stage["state"], stage["step"] = "not started", nxt
    elif nxt is None and not count("stale", "blocked"):
        stage["state"] = "finished"
    elif nxt is None:
        stage["state"], stage["step"] = "finished, with stale steps", first("stale")
    else:
        stage["state"], stage["step"] = "stopped", nxt
    return out, stage


def _seconds(a, b):
    from datetime import datetime
    try:
        return max(0, int((datetime.fromisoformat(b) - datetime.fromisoformat(a)).total_seconds()))
    except ValueError:
        return None


def _span(sec):
    if sec is None:
        return ""
    if sec < 90:
        return f"{sec} s"
    if sec < 5400:
        return f"{sec / 60:.0f} min"
    return f"{sec / 3600:.1f} h"


def _when(iso):
    return iso[:16].replace("T", " ") if iso else ""


def _base_name(session, base):
    return session if base in ("-", "") else ("(current)" if base == "current" else f"{session}-{base}")


def print_status(session, directory, template, home, pipeline, pipeline_file, rows, stage, out=sys.stdout, short=False,
                 lock=None):
    w = out.write
    s = stage["step"]

    def name(r):
        text = f"{r['key']} ({r['type'][4:]}"
        if r["round"]:
            text += f", round {r['round']} of {r['rounds']}"
        return text + f") on {_base_name(session, r['base'])}"
    where = name(s) if s else ""
    # the commands as they are typed where ndm_start is run (the directory of the parameter file)
    there = "" if os.path.abspath(home) == os.getcwd() else f"   (in {os.path.relpath(home)}/)"
    start = f"ndm_start {template}" + ("" if session == template else f" {session}")
    w(f"{session}: pipeline {pipeline} ({os.path.relpath(pipeline_file)})\n")
    state = stage["state"]
    if state == "running":
        w(f"Stage:    running {where}, since {_when(s['time'])}\n")
    elif state == "paused":
        w(f"Stage:    paused at gate {where}, since {_when(s['time'])}\n")
        if s.get("gate_note"):
            w(f"          {s['gate_note']}\n")
        if s.get("gate_waits", "manual").startswith("newer:"):
            pattern = s["gate_waits"][6:].replace("${base}", _base_name(session, s["base"])).replace("${round}", str(s["round"] or ""))
            w(f"Go on:    save a file matching {pattern} (the gate then opens by itself), or\n"
              f"          ndm_gate --release '{s['key']}' {session}; then {start}{there}\n")
        else:
            w(f"Go on:    ndm_gate --release '{s['key']}' {session}, then {start}{there}\n")
    elif state == "failed":
        what = "lacked its inputs" if s["status"] == "missing" else "failed"
        w(f"Stage:    stopped: {where} {what}, {_when(s['time'])}\n")
        w(f"Go on:    see the log, fix it, then {start}{there}   (the steps done are not run again)\n")
    elif state == "not started":
        w(f"Stage:    not started; the first step is {where}\n")
        w(f"Go on:    {start}{there}\n")
    elif state == "released":
        nxt = next((r for r in rows if r["key"] == stage["next"]), None)
        w(f"Stage:    gate {s['key']} is released" + (f"; next is {name(nxt)}" if nxt else "") + "\n")
        w(f"Go on:    {start}{there}\n")
    elif state == "finished":
        w("Stage:    finished\n")
    elif state == "finished, with stale steps":
        w(f"Stage:    finished, but {where} and others are stale (NDM_RERUN=1 runs all again)\n")
    else:
        why = {"interrupted": "it was interrupted", "changed": "its parameters changed"}.get(s["status"], "not run yet")
        w(f"Stage:    stopped before {where}: {why}\n")
        w(f"Go on:    {start}{there}\n")
    # the run lock, when it is what holds the next run back
    if lock and lock["state"] == "other-host":
        w(f"Lock:     held by an ndm_start on {lock['host']} (process {lock['pid']}) since {_when(lock['since'])}; "
          f"if that run is over: ndm_start --unlock {session}\n")
    elif lock and lock["state"] == "step":
        w(f"Lock:     an ndm_start that is gone left step {lock['key']} running (process group {lock['pgid']}); "
          f"wait for it, or: kill -- -{lock['pgid']}\n")
    elif lock and lock["state"] == "stale" and stage["state"] != "running":
        w("Lock:     left by an ndm_start that is gone; the next run removes it\n")
    # what the next run will replace
    n_changed = sum(r["status"] == "changed" for r in rows)
    if n_changed:
        w(f"Warning:  the next run runs {n_changed} changed step(s) again and replaces their outputs: files that can be "
          f"made again are removed, a sort (.clu) is kept as <file>.prev\n")
    w(f"Progress: {stage['done']} of {stage['steps']} steps done")
    extra = [f"{sum(r['status'] == n for r in rows)} {n}" for n in ("stale", "changed", "failed", "missing", "blocked")
             if any(r["status"] == n for r in rows)]
    w((" (" + ", ".join(extra) + ")" if extra else "") + "\n")
    if short:
        return
    w("\n")
    width = max(len(r["key"]) for r in rows) if rows else 4
    for r in rows:
        d = r.get("detail", "")
        r["_what"] = r["type"][4:] + (f" [{d if len(d) <= 30 else d[:29] + '…'}]" if d else "")
    tw = max(len(r["_what"]) for r in rows) if rows else 4
    bw = max(len(_base_name(session, r["base"])) for r in rows) if rows else 4
    group = None
    for r in rows:
        g = (r["loop"], r["round"])
        if g != group:
            group = g
            w(f"  {r['loop']} round {r['round']} of {r['rounds']}\n" if r["round"] else
              ("  before the loop\n" if not any(x["round"] for x in rows[:rows.index(r)]) and any(x["round"] for x in rows)
               else ("  after the loop\n" if any(x["round"] for x in rows) else "")))
        mark = {"done": "+", "running": ">", "waiting": "|", "released": "|", "failed": "x", "missing": "x", "partial": "%",
                "blocked": "x", "stale": "~", "changed": "~", "interrupted": "~", "session": " "}.get(r["status"], ".")
        tail = _when(r["time"]) if r["status"] not in ("pending", "session", "blocked") else ""
        if r.get("seconds") is not None:
            tail += f"  {_span(r['seconds'])}"
        if r["note"]:
            tail += ("  " if tail else "") + r["note"]
        w(f"    {mark} {r['key']:<{width}}  {r['_what']:<{tw}}  {_base_name(session, r['base']):<{bw}}  "
          f"{r['status']:<11}  {tail}".rstrip() + "\n")
        for pc in r.get("pieces", []):
            pm = {"done": "+", "running": ">", "failed": "x", "missing": "-", "interrupted": "~"}.get(pc["status"], ".")
            what = "no input of this kind" if pc["status"] == "missing" else pc["status"]
            w(f"        {pm} {pc['name']:<{max(width + tw - 2, 8)}}  {what:<21}  {_when(pc['time'])}".rstrip() + "\n")


def status_main(argv):
    """ndm status [--pipeline NAME] [--short | --json] [SESSION [DIRECTORY ...]]"""
    name = os.environ.get("NDM_PIPELINE") or "default"
    as_json = short = False
    args = []
    it = iter(argv)
    for a in it:
        if a == "--pipeline":
            name = next(it, "")
            if not name:
                sys.stderr.write("ndm status: --pipeline needs a name\n")
                return 2
        elif a.startswith("--pipeline="):
            name = a.split("=", 1)[1]
        elif a == "--json":
            as_json = True
        elif a == "--short":
            short = True
        elif a in ("-h", "--help"):
            sys.stdout.write(STATUS_HELP)
            return 0
        elif a.startswith("-"):
            sys.stderr.write(f"ndm status: unknown option {a}\n{STATUS_HELP}")
            return 2
        else:
            args.append(a)
    # The session as ndm_start takes it: a parameter file (or its name) in this
    # directory with the session directories beside it, or -- inside a session
    # directory -- nothing: the session named after the directory.
    cwd = os.getcwd()
    if args:
        template = re.sub(r"\.(ya?ml|xml)$", "", os.path.basename(args[0].rstrip("/")))
        home = os.path.dirname(os.path.abspath(args[0].rstrip("/")))
        dirs = args[1:] or [template]
        # a batch, no directory named: every directory beside the parameter file that a run
        # of this pipeline has left its state in
        if not args[1:] and not os.path.isdir(os.path.join(home, template)) and os.path.basename(cwd) != template:
            ran = sorted(d for d in os.listdir(home)
                         if os.path.isfile(os.path.join(home, d, f"{d}.ndm.{name}.state")))
            if ran:
                dirs = ran
        if not args[1:] and not os.path.isdir(os.path.join(home, template)) and os.path.basename(cwd) == template:
            home, dirs = os.path.dirname(cwd), [template]         # named from inside its directory
    else:
        template, home, dirs = os.path.basename(cwd), os.path.dirname(cwd), [os.path.basename(cwd)]
    pfile = next((p for p in (os.path.join(home, f"{template}.ndm.{name}.pipeline"),
                              os.path.join(home, template, f"{template}.ndm.{name}.pipeline"))
                  if os.path.isfile(p)), None)
    inside = os.path.join(home, template, f"{template}.ndm.{name}.pipeline")
    if pfile and pfile != inside and os.path.isfile(inside) and Path(pfile).read_bytes() != Path(inside).read_bytes():
        sys.stderr.write(f"ndm status: two pipeline files differ: {os.path.relpath(pfile)} (used, as by ndm_start) "
                         f"and {os.path.relpath(inside)} (not used)\n")
    if pfile is None:
        sys.stderr.write(f"ndm status: no pipeline file {template}.ndm.{name}.pipeline in {os.path.relpath(home)}/ "
                         f"(or in {template}/); ndm_start keeps a run's state only for a pipeline file\n")
        return 1
    import yaml
    try:
        nodes, edges, loops = load(pfile)
        steps = plan(nodes, edges, loops)
    except (PipelineError, OSError, yaml.YAMLError) as exc:
        sys.stderr.write(f"ndm status: {exc}\n")
        return 1
    result, rc = [], 0
    for k, d in enumerate(dirs):
        directory = os.path.join(home, d.rstrip("/"))
        session = os.path.basename(directory)
        if not os.path.isdir(directory):
            sys.stderr.write(f"ndm status: no session directory {os.path.relpath(directory)}\n")
            rc = 1
            continue
        stem = os.path.join(directory, f"{session}.ndm.{name}")
        rows, stage = run_status(steps, loops, stem + ".state", stem + ".gates", directory, session)
        lock = lock_status(os.path.join(directory, f"{session}.ndm.lock"))
        for r in rows:
            r["base_name"] = _base_name(session, r["base"])
        if as_json:
            import io
            head = io.StringIO()         # the stage as the text report words it (for a display)
            print_status(session, directory, template, home, name, pfile, [dict(r) for r in rows], stage,
                         out=head, short=True, lock=lock)
            lines = head.getvalue().splitlines()[1:]
            text = {"stage": "", "go_on": "", "progress": "", "lock": "", "warning": ""}
            cur = None
            for ln in lines:
                label, rest = ln[:10].strip(), ln[10:]
                cur = {"Stage:": "stage", "Go on:": "go_on", "Progress:": "progress", "Lock:": "lock",
                       "Warning:": "warning"}.get(label, cur)
                if cur:
                    text[cur] += ("\n" if text[cur] else "") + rest.strip()
            result.append({"session": session, "directory": directory, "pipeline": name, "file": pfile,
                           "stage": stage, "text": text, "lock": lock, "steps": rows})
        else:
            if k:
                sys.stdout.write("\n")
            print_status(session, directory, template, home, name, pfile, rows, stage, short=short, lock=lock)
    if as_json:
        json.dump(result, sys.stdout, indent=1)
        sys.stdout.write("\n")
    return rc


STATUS_HELP = """usage: ndm status [--pipeline NAME] [--short | --json] [SESSION [DIRECTORY ...]]

Where the run of a pipeline file is: the stage (running, paused at a gate,
stopped, failed, finished), how to go on, and every step with its status.

  SESSION      as for ndm_start: the parameter file (or its name) in this
               directory, the session directories beside it.  Without it: the
               session named after the current directory.
  DIRECTORY    the session directories of a batch (default: SESSION)
  --pipeline   <SESSION>.ndm.NAME.pipeline (default: $NDM_PIPELINE, or default)
  --short      the stage and the progress only
  --json       everything, for a program

Statuses: done, running, waiting / released (a gate), pending, failed, missing
(its inputs), blocked (a step it needs did not complete), stale (done from what
a step before it gave before that changed), changed (its parameters changed:
runs again), interrupted (runs again).  A conversion step lists its raw pieces
under it.  Nothing is changed by this command.
"""


def main(argv):
    if argv and argv[0] == "status":
        return status_main(argv[1:])
    if argv and argv[0] == "params":
        return params_main(argv[1:])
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
