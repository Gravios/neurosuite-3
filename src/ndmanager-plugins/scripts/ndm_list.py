#!/usr/bin/env python3
"""
ndm_list.py — what a session holds, for `ndm list`

  ndm_list.py probes [session]       probes: entries, the file each one resolves to,
                                     its model, shanks and sites, and the groups on it
  ndm_list.py spikegroups [session]  spike groups: channels, window, features, the
                                     probe and shank, and where the site positions
                                     come from
  ndm_list.py programs [session]     the steps under programs:, with the values set
  ndm_list.py clusters [session]     the sorts on disk (.clu): their spikes and clusters;
                                     with -g GROUP, --stage STAGE or --method METHOD
                                     naming one sort, the spikes of each of its clusters
  ndm_list.py groupids [session]     one line per spike group, "<number><TAB><channels>",
                                     for ndm's tab completion
  --json                             probes, spikegroups, programs, clusters as a JSON list (cli-lexicon)
  -s, --session SESSION              the session, as the positional argument

The session is the YAML given (with or without its extension), or else the one
named after the current folder, as for every ndm_* step.  Probe files are found
the way ndm_setupgroups finds them (session folder, probes/, probeLibraryPath,
$NEUROSUITE_PROBE_PATH, the data directories).

copyright (C) 2026 neurosuite-3 contributors  GPL-3.0-or-later
"""

from __future__ import annotations

import glob
import json
import os
import re
import signal
import sys
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import probe_geometry
from process_setupgroups import find_probe_file, probe_search_dirs

import yaml


def die(msg: str, code: int = 2) -> None:
    print(f"ndm list: {msg}", file=sys.stderr)
    sys.exit(code)


def session_file(arg: str | None) -> Path:
    """ndm_resolve_session: the YAML given, a folder's (in it, or beside it), else <folder>/<folder>.yaml."""
    if arg:
        base = arg
        for ext in (".yaml", ".yml", ".xml"):
            if base.endswith(ext):
                base = base[: -len(ext)]
        if os.path.isdir(arg):
            base = os.path.join(arg, os.path.basename(os.path.abspath(arg)))
        beside = os.path.abspath(arg) if os.path.isdir(arg) else base        # rat01/ and rat01.yaml side by side
        for stem in (base, beside):
            for ext in (".yaml", ".yml"):
                if os.path.isfile(stem + ext):
                    return Path(stem + ext)
        if os.path.isfile(base + ".xml"):
            die(f"{base}.xml is a legacy XML parameter file: convert it with ndm xml2yaml")
        die(f"no {base}.yaml")
    folder = os.path.basename(os.getcwd())
    for ext in (".yaml", ".yml"):
        if os.path.isfile(folder + ext):
            return Path(folder + ext)
    die(f"no session given and no {folder}.yaml in this folder")
    raise AssertionError


def ranges(chans: list[int]) -> str:
    """0,1,2,3,7 -> 0-3,7"""
    out, i = [], 0
    while i < len(chans):
        j = i
        while j + 1 < len(chans) and chans[j + 1] == chans[j] + 1:
            j += 1
        out.append(str(chans[i]) if j == i else f"{chans[i]}-{chans[j]}")
        i = j + 1
    return ",".join(out)


def table(rows: list[list[str]], head: list[str]) -> str:
    w = [max(len(str(r[k])) for r in [head, *rows]) for k in range(len(head))]
    def fmt(r):
        return "  " + "  ".join(str(c).ljust(w[k]) for k, c in enumerate(r)).rstrip()
    return "\n".join([fmt(head), fmt(["-" * x for x in w]), *map(fmt, rows)])


def load(path: Path) -> dict:
    try:
        with open(path) as fh:
            return yaml.safe_load(fh) or {}
    except yaml.YAMLError as e:
        die(f"{path}: not valid YAML ({e})", 1)
        raise


def probe_entries(doc: dict, sdir: Path) -> list[dict]:
    dirs = probe_search_dirs(None, sdir, doc.get("probeLibraryPath"))
    out = []
    for pe in doc.get("probes") or []:
        pid = pe.get("probeId", pe.get("id"))
        rel = str(pe.get("probeFile") or "")
        path = find_probe_file(rel, dirs) if rel else None
        probe = None
        if path is not None:
            try:
                probe = (yaml.safe_load(Path(path).read_text()) or {}).get("probeFile")
            except (OSError, yaml.YAMLError):
                probe = None
        out.append(dict(id=pid, rel=rel, path=path, probe=probe, offset=int(pe.get("channelOffset", 0) or 0),
                        label=pe.get("label"), anat=pe.get("anatomicalGroups") or []))
    return out


def kind(probe: dict | None, shank: int) -> str:
    if not probe:
        return ""
    est = probe.get("estimate") or {}
    if isinstance(est, dict) and (shank in est or str(shank) in est):
        e = est.get(shank) or est.get(str(shank)) or {}
        return f"estimated {e.get('date', '')}".strip()
    if ((probe.get("substrate") or {}).get("material")) == "wire-bundle" and probe.get("vendor") != "estimated":
        return "template"
    return ""


def groups_of(doc: dict) -> list[dict]:
    return ((doc.get("spikeDetection") or {}).get("channelGroups")) or []


def list_probes(doc: dict, sfile: Path, as_json: bool = False) -> None:
    entries = probe_entries(doc, sfile.parent)
    if as_json:
        print(json.dumps(probe_records(doc, sfile, entries), indent=1))
        return
    if not entries:
        print(f"{sfile.name}: no probes: entries"
              + (" (groups set by hand)" if groups_of(doc) else ""))
        return
    users: dict = {}
    for gi, g in enumerate(groups_of(doc), 1):
        if g.get("probeId") is not None:
            users.setdefault(g.get("probeId"), []).append(f"{gi}" + (f"/{g.get('shankIndex', 0)}"))
    rows = []
    for e in entries:
        pr = e["probe"] or {}
        model = " ".join(str(x) for x in (pr.get("vendor"), pr.get("model")) if x) or "-"
        nsh = int(((pr.get("shanks") or {}).get("count")) or 1) if pr else 0
        nsites = sum(probe_geometry.shank_counts(pr)) if pr else 0
        sites = pr.get("sites") or {}
        status = "not found" if e["path"] is None else ("unreadable" if not pr else "")
        flags = [k for k in {kind(pr, s) for s in range(nsh)} if k]
        if "geometry_backup" in sites:
            flags.append("geometry_backup")
        rows.append([str(e["id"]), e["rel"] or "-", str(e["offset"]),
                     status or os.path.relpath(e["path"], sfile.parent) if e["path"] else status,
                     model, str(nsh) if pr else "-", str(nsites) if pr else "-",
                     str(sites.get("layout") or "-"), str(((pr.get("substrate") or {}).get("material")) or "-"),
                     ", ".join(users.get(e["id"], []))
                     or ("anatomical " + ranges(sorted(int(a) for a in e["anat"])) if e["anat"] else "-"),
                     "; ".join(flags)])
    print(f"{sfile.name}: {len(entries)} probe(s)\n")
    print(table(rows, ["id", "probeFile", "offset", "found at", "model", "shanks", "sites", "layout",
                       "material", "groups/shank", "notes"]))


def probe_records(doc: dict, sfile: Path, entries: list[dict]) -> list[dict]:
    users: dict = {}
    for gi, g in enumerate(groups_of(doc), 1):
        if g.get("probeId") is not None:
            users.setdefault(g.get("probeId"), []).append({"group": gi, "shank": int(g.get("shankIndex", 0) or 0)})
    out = []
    for e in entries:
        pr = e["probe"] or {}
        sites = pr.get("sites") or {}
        out.append({"id": e["id"], "probe_file": e["rel"], "offset": e["offset"],
                    "found_at": str(e["path"]) if e["path"] else None, "readable": bool(pr),
                    "vendor": pr.get("vendor"), "model": pr.get("model"),
                    "shanks": int(((pr.get("shanks") or {}).get("count")) or 1) if pr else None,
                    "sites": sum(probe_geometry.shank_counts(pr)) if pr else None, "layout": sites.get("layout"),
                    "material": (pr.get("substrate") or {}).get("material"), "groups": users.get(e["id"], []),
                    "anatomical": sorted(int(a) for a in e["anat"]) if e["anat"] else []})
    return out


def list_spikegroups(doc: dict, sfile: Path, as_json: bool = False) -> None:
    gs = groups_of(doc)
    if as_json:
        recs = []
        for gi, g in enumerate(gs, 1):
            recs.append({"group": gi, "channels": probe_geometry.group_channels(doc, gi),
                         "n_samples": g.get("nSamples"), "peak": g.get("peakSampleIndex"),
                         "n_features": g.get("nFeatures"), "probe": g.get("probeId"),
                         "shank": int(g.get("shankIndex", 0) or 0),
                         "skipped": [c["id"] for c in (g.get("channels") or []) if isinstance(c, dict) and c.get("skip")]})
        print(json.dumps(recs, indent=1))
        return
    if not gs:
        print(f"{sfile.name}: no spike groups (spikeDetection.channelGroups); ndm setupgroups builds them")
        return
    probes = {e["id"]: e for e in probe_entries(doc, sfile.parent)}
    rows = []
    for gi, g in enumerate(gs, 1):
        chans = probe_geometry.group_channels(doc, gi)
        pid, sh = g.get("probeId"), int(g.get("shankIndex", 0) or 0)
        inline = g.get("sitePositions_um")
        e = probes.get(pid) if pid is not None else None
        if inline and all(p is not None for p in inline) and len(inline) == len(chans):
            geom = "sitePositions_um"
        elif e is None:
            geom = "none" if pid is None else f"probeId {pid} not in probes:"
        elif e["probe"] is None:
            geom = f"{e['rel']} not found"
        else:
            pos = probe_geometry.positions_for_channels(e["probe"], e["offset"], chans)
            missing = sum(p is None for p in pos)
            geom = "probe file" if not missing else f"probe file, {missing} channel(s) without a site"
        k = kind(e["probe"], sh) if e else ""
        if k:
            geom += f" ({k})"
        skip = [c["id"] for c in (g.get("channels") or []) if isinstance(c, dict) and c.get("skip")]
        rows.append([str(gi), ranges(chans), str(len(chans)), str(g.get("nSamples", "-")),
                     str(g.get("peakSampleIndex", "-")), str(g.get("nFeatures", "-")),
                     "-" if pid is None else f"{pid}/{sh}", geom,
                     ",".join(map(str, skip)) or "-"])
    print(f"{sfile.name}: {len(gs)} spike group(s)\n")
    print(table(rows, ["group", "channels", "n", "nSamples", "peak", "nFeatures", "probe/shank",
                       "site positions", "skipped"]))


def list_groupids(doc: dict, sfile: Path, as_json: bool = False) -> None:
    """Machine form for tab completion: the group number (as the steps take
    it, 1-based) and its channels, tab-separated."""
    for gi in range(1, len(groups_of(doc)) + 1):
        print(f"{gi}\t{ranges(probe_geometry.group_channels(doc, gi))}")


def list_programs(doc: dict, sfile: Path, as_json: bool = False) -> None:
    progs = doc.get("programs") or []
    if as_json:
        print(json.dumps([{"name": p.get("name"),
                           "parameters": {q.get("name"): q.get("value") for q in (p.get("parameters") or [])
                                          if isinstance(q, dict)}} for p in progs], indent=1, default=str))
        return
    if not progs:
        print(f"{sfile.name}: no programs: entries")
        return
    print(f"{sfile.name}: {len(progs)} step(s) under programs:\n")
    for p in progs:
        name = p.get("name", "?")
        params = [(q.get("name"), q.get("value")) for q in (p.get("parameters") or []) if isinstance(q, dict)]
        set_ = [(n, v) for n, v in params if v not in (None, "", "~")]
        print(f"  {name}" + (f"  ({len(set_)} of {len(params)} parameters set)" if params else ""))
        for n, v in set_:
            v = str(v).replace("\n", " ")
            print(f"      {n} = {v if len(v) <= 70 else v[:67] + '...'}")


def clu_labels(path: Path):
    """The clusters of a .clu's spikes.  The file is a count of clusters, then a cluster per spike: int32,
    little-endian, or the old text form, a number per line."""
    import numpy as np
    raw = path.read_bytes()
    if raw and all(b in b"0123456789 \t\r\n-" for b in raw[:4096]):
        return np.array(raw.split(), np.int64)[1:]
    if len(raw) % 4:
        raise ValueError("neither int32 nor text")
    return np.frombuffer(raw, "<i4").astype(np.int64)[1:]


def session_dirs(base: Path) -> list[Path]:
    """Where a session's group files may be: beside the parameter file, in the session's own folder, and the
    spike groups' folders of a databank layout under either."""
    out = []
    for d in (base.parent, base):
        if d.is_dir():
            out += [d, *sorted(d.glob("units/probe_*/spk_group_*"))]
    return out


def sorts_of(sfile: Path, group: int | None, method: str | None, stage: str | None) -> list[dict]:
    """Every <session>[-<lineage>].clu[.<method>].<group>[.<stage>] of the session."""
    base = sfile.with_suffix("")
    pat = re.compile(re.escape(base.name) + r"(?P<lin>-(?:e|s\d+|es?\d+|e?(?:s\d+)+))?\.clu(?:\.(?P<m>[A-Za-z]\w*))?"
                     r"\.(?P<g>\d+)(?:\.(?P<s>[^.]+))?$")
    out = []
    for d in session_dirs(base):
        for p in d.iterdir():
            q = pat.match(p.name)
            if not q or q["s"] in ("prev", "autosave", "pending", "bak"):
                continue
            if (group is not None and int(q["g"]) != group) or (method is not None and (q["m"] or "") != method) \
                    or (stage is not None and (q["s"] or "") != stage):
                continue
            out.append(dict(path=p, base=base.name + (q["lin"] or ""), method=q["m"] or "", group=int(q["g"]),
                            stage=q["s"] or ""))
    return sorted(out, key=lambda r: (r["base"], r["group"], r["method"], r["path"].stat().st_mtime, r["stage"]))


def list_clusters(doc: dict, sfile: Path, as_json: bool = False, group: int | None = None,
                  stage: str | None = None, method: str | None = None) -> None:
    import datetime
    import numpy as np
    sorts = sorts_of(sfile, group, method, stage)
    rate = float((doc.get("acquisitionSystem") or {}).get("samplingRate") or 0)
    recs = []
    for r in sorts:
        try:
            lab = clu_labels(r["path"])
        except (OSError, ValueError) as e:
            print(f"ndm list: {r['path'].name}: not read ({e})", file=sys.stderr)
            continue
        ids, n = np.unique(lab, return_counts=True)
        recs.append(dict(r, spikes=len(lab), ids=ids.tolist(), n=n.tolist(),
                         date=datetime.datetime.fromtimestamp(r["path"].stat().st_mtime).strftime("%Y-%m-%d %H:%M")))
    one = len(recs) == 1 and (group is not None or stage is not None or method is not None)
    seconds = None
    if one and rate > 0:                                 # the .res gives the recorded time, for the rates
        seconds = recorded_seconds(recs[0], rate)
    if as_json:
        print(json.dumps([{"session": r["base"], "group": r["group"], "method": r["method"], "stage": r["stage"],
                           "file": str(r["path"]), "date": r["date"], "spikes": r["spikes"],
                           "clusters": [{"cluster": i, "spikes": k} for i, k in zip(r["ids"], r["n"])]}
                          for r in recs], indent=1))
        return
    if not recs:
        what = "".join(f" {k} {v}" for k, v in (("group", group), ("method", method), ("stage", stage)) if v is not None)
        print(f"{sfile.name}: no .clu found" + (f" for{what}" if what else ""))
        return
    if not one:
        rows = []
        for r in recs:
            size = dict(zip(r["ids"], r["n"]))
            real = [k for i, k in size.items() if i > 1]
            rows.append([r["base"], str(r["group"]), r["method"] or "-", r["stage"] or "-", f"{r['spikes']:,}",
                         str(len(real)), f"{size.get(0, 0):,}", f"{size.get(1, 0):,}",
                         f"{int(np.median(real)):,}" if real else "-", r["date"]])
        print(f"{sfile.name}: {len(recs)} sort(s); ndm list clusters -g GROUP --stage STAGE lists one sort's clusters\n")
        print(table(rows, ["session", "group", "method", "stage", "spikes", "clusters", "in 0", "in 1",
                           "median size", "written"]))
        return
    r = recs[0]
    rows = []
    for i, k in zip(r["ids"], r["n"]):
        rows.append([str(i), f"{k:,}", f"{100 * k / max(1, r['spikes']):.1f}"]
                    + ([f"{k / seconds:.2f}"] if seconds else []) + ["artifacts" if i == 0 else "noise" if i == 1 else ""])
    print(f"{r['path'].name}: {r['spikes']:,} spikes, {sum(i > 1 for i in r['ids'])} clusters, {r['date']}\n")
    print(table(rows, ["cluster", "spikes", "%", *(["Hz"] if seconds else []), ""]))


def recorded_seconds(rec: dict, rate: float) -> float | None:
    """From the group's first to its last spike, when a binary .res beside the .clu has the sort's row count (or
    is the group's, of a stage with rows of its own)."""
    import numpy as np
    for p in sorted(rec["path"].parent.glob(f"{glob.escape(rec['base'])}.res*.{rec['group']}")):
        size = p.stat().st_size
        if size < 16 or size % 8:
            continue
        t = np.memmap(p, "<i8", mode="r")
        if len(t) <= rec["spikes"] and 0 <= int(t[0]) < int(t[-1]) < 2 ** 48:
            return (int(t[-1]) - int(t[0])) / rate
    return None


def main(argv: list[str]) -> int:
    if hasattr(signal, "SIGPIPE"):                       # quiet under `| head`
        signal.signal(signal.SIGPIPE, signal.SIG_DFL)
    if not argv or argv[0] in ("-h", "--help"):
        print(__doc__.split("copyright")[0].rstrip())
        return 0
    what, rest, as_json, session = argv[0], [], False, None
    pick: dict = {}
    names = {"-g": "group", "--group": "group", "--stage": "stage", "-m": "method", "--method": "method"} \
        if what == "clusters" else {}
    more = " [-g GROUP] [--stage STAGE] [-m METHOD]" if names else ""
    i = 1
    while i < len(argv):
        a = argv[i]
        if a == "--json":
            as_json = True
        elif a in ("-s", "--session"):
            if i + 1 >= len(argv):
                die(f"{a} needs a session")
            session = argv[i + 1]
            i += 1
        elif a.startswith("--session="):
            session = a.split("=", 1)[1]
        elif a.split("=", 1)[0] in names:
            key, eq, value = a.partition("=")
            if not eq:
                if i + 1 >= len(argv):
                    die(f"{a} needs a value")
                value = argv[i + 1]
                i += 1
            if names[key] == "group":
                if not value.isdigit():
                    die(f"{key} {value}: a spike group is a number (ndm list spikegroups)")
                pick["group"] = int(value)
            else:
                pick[names[key]] = value
        elif a.startswith("-"):
            die(f"unknown option: {a} (usage: ndm list {what} [-s SESSION | SESSION]{more} [--json])")
        else:
            rest.append(a)
        i += 1
    if len(rest) > 1 or (rest and session):
        die(f"usage: ndm list {what} [-s SESSION | SESSION]{more} [--json]")
    sfile = session_file(session or (rest[0] if rest else None))
    doc = load(sfile)
    if what == "clusters":
        list_clusters(doc, sfile, as_json, **pick)
        return 0
    {"probes": list_probes, "spikegroups": list_spikegroups, "programs": list_programs,
     "groupids": list_groupids}.get(
        what, lambda d, f, j: die(f"cannot list '{what}': probes, spikegroups, programs, clusters or steps"))(doc, sfile, as_json)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
