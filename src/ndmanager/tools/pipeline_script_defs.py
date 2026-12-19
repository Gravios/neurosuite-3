#!/usr/bin/env python3
"""
pipeline_script_defs.py — regenerate src/ndmanager/src/pipelinescriptdefs.inc,
src/ndmanager/src/parametercatalog.inc, src/ndmanager/src/parameterlinks.inc,
src/ndmanager/src/parameterprofiles.inc, src/ndmanager/src/parameterchoices.inc,
doc/ndmanager/parameter-conditions.md, doc/ndmanager/parameter-links.md,
doc/ndmanager/parameter-profiles.md and doc/ndmanager/parameter-choices.md

The Pipeline designer (pipelinedefs.cpp) lists every ndm_* plugin it
can place, with the parameters a newly placed node starts with.  Those
parameters come from templates/template.yaml — its parameter entries, in
template order, with the template's value and status — so the designer and
the template cannot disagree.  This file adds what the template does not
say: the palette label, tooltip and category of each plugin, in palette
order.  A node offers every parameter of its block: those the template sets,
with its value, and those it only mentions (commented out), empty -- the
plugin's default -- unless META names one to start with the template's value.

parametercatalog.inc is the parameter catalog the Plugins pages offer when a
parameter is added: every parameter of every program block of the template,
the commented-out ones included, with the template's value and status, whether
the template sets it (or only mentions it, commented out), and its section of
the block's help text (`# name`, up to the next heading; for the blocks in
HELP_FROM, another block's section when it has none).

parameter_conditions.yaml (beside this file) says which parameters a plugin
reads only under a setting of another of its parameters.  The conditions go
into pipelinescriptdefs.inc with the parameters, for the inspector, and into
doc/ndmanager/parameter-conditions.md as a table.

parameter_links.yaml (beside this file) says which parameters name what an
earlier step of the pipeline wrote, and so follow that step's parameter.  The
links go into parameterlinks.inc, for the Pipeline tab, and into
doc/ndmanager/parameter-links.md as a table.

parameter_profiles.yaml (beside this file) names sets of values for
parameters of a plugin that belong together.  The profiles go into
parameterprofiles.inc, for the inspector's drop-down, and into
doc/ndmanager/parameter-profiles.md as a table.

Plugins that are aliases of others (ndm_extractspikes_sdiff /
_stderiv, ndm_pca_stderiv) stay placeable so existing pipelines load, but
carry no parameters of their own: they read ndm_detectspikes /
ndm_extractspikes / ndm_pca.

Usage:
    pipeline_script_defs.py            write the files
    pipeline_script_defs.py --check    exit 1 if one is out of date

copyright (C) 2026 neurosuite-3 contributors  GPL-3.0-or-later
"""

from __future__ import annotations

import argparse
import os
import re
import sys
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
TEMPLATE = os.path.join(ROOT, "templates", "template.yaml")
OUT = os.path.join(ROOT, "src", "ndmanager", "src", "pipelinescriptdefs.inc")
CONDITIONS_DOC = os.path.join(ROOT, "doc", "ndmanager", "parameter-conditions.md")
LINKS_INC = os.path.join(ROOT, "src", "ndmanager", "src", "parameterlinks.inc")
LINKS_DOC = os.path.join(ROOT, "doc", "ndmanager", "parameter-links.md")
PROFILES_INC = os.path.join(ROOT, "src", "ndmanager", "src", "parameterprofiles.inc")
CHOICES_INC = os.path.join(ROOT, "src", "ndmanager", "src", "parameterchoices.inc")
CHOICES_DOC = os.path.join(ROOT, "doc", "ndmanager", "parameter-choices.md")
PROFILES_DOC = os.path.join(ROOT, "doc", "ndmanager", "parameter-profiles.md")
CATALOG = os.path.join(ROOT, "src", "ndmanager", "src", "parametercatalog.inc")
ABOUT_INC = os.path.join(ROOT, "src", "ndmanager", "src", "programabout.inc")

# Plugins deliberately not in the palette, with the reason (checked by
# src/ndmanager-plugins/test/test_pipeline_designer_defs.py).
NOT_IN_PALETTE = {
    "ndm_xml2yaml": "converts a legacy XML parameter file; not a processing step",
    "ndm_recolorchannels": "edits display colours in the parameter file",
}

# (type, label, tooltip, category, startFlag, extra commented-out template
#  parameters that start with a value — a name (the template's commented
#  value), or (name, value) — every other commented-out one starts empty;
#  alias?)  — palette order within each
#  category.
META = [
    # ── Orchestrator (root) ──
    ("ndm_start", "ndm_start ★", "Runs the pipeline (root node; no parameters)", "orchestrator", "",
     [], False),
    # ── Control ──
    ("ndm_gate", "Gate ⏸", "Stop point: pause the run until curation is done (ndm_gate --release)",
     "control", "", [], False),
    # ── Conversion ──
    ("ndm_ncs2dat", "NCS → DAT", "Neuralynx .ncs to .dat", "conversion", "wideband", [], False),
    ("ndm_smr2dat", "SMR → DAT", "CED .smr to .dat", "conversion", "wideband", [], False),
    ("ndm_aom2dat", "AOM → DAT", "AlphaOmega .mat to .dat", "conversion", "wideband", [], False),
    ("ndm_plx2dat", "PLX → DAT", "Plexon .plx/.pl2 to .dat + .evt + header metadata",
     "conversion", "wideband", [], False),
    ("ndm_edf2lfp", "EDF → LFP", "EDF/EDF+ (EEG) to .lfp + .evt + header metadata",
     "conversion", "lfp", [], False),
    ("ndm_nev2evt", "NEV → EVT", "Neuralynx .nev events to .evt", "conversion", "events", [], False),
    ("ndm_smr2evt", "SMR → EVT", "CED .smr events to .evt", "conversion", "events", [], False),
    ("ndm_nvt2spots", "NVT → Spots", "Neuralynx .nvt tracking to spots", "conversion", "video", [], False),
    ("ndm_tsp2sts", "TSP → STS", "Amplipex .tsp/.meta spot timestamps", "conversion", "video", [], False),
    ("ndm_smi2sts", "SMI → STS", "Neuralynx .smi spot timestamps", "conversion", "video", [], False),
    ("ndm_transcodevideo", "Transcode Video", "Convert a video to another codec", "conversion", "video", [], False),
    ("ndm_extractleds", "Extract LEDs", "Bright-spot (LED) tracking from video", "conversion", "video", [], False),
    # ── Preparation ──
    ("ndm_extractchannels", "Extract Channels", "Strip channels from .dat", "preparation", "wideband", [], False),
    ("ndm_reorderchannels", "Reorder Channels", "Reorder the channels of .dat", "preparation", "wideband", [], False),
    ("ndm_mergedat", "Merge DATs", "Merge multiple .dat files", "preparation", "wideband", [], False),
    ("ndm_resample", "Resample", "Resample to common rate", "preparation", "wideband", [], False),
    ("ndm_concatenate", "Concatenate", "Concatenate sessions", "preparation", "concatenation", [], False),
    ("ndm_extractemg", "Extract EMG", "EMG removal → the signal base -e (-e.dat) + EMG events",
     "preparation", "", [], False),
    ("ndm_hipass", "High-pass Filter", ".dat → .fil (Butterworth or median)", "preparation", "spikes",
     ["windowHalfLength", "inputExtension"], False),
    # Alternative to ndm_hipass, not an addition to it: both write .fil, and
    # the second to run refuses because the output already exists.
    ("ndm_bandpass", "Band-pass Filter", "Median + FIR → .fil (instead of High-pass)", "preparation", "spikes",
     ["inputExtension"], False),
    ("ndm_denoiseuniform", "Denoise Uniform", "Remove uniform-noise events", "preparation", "spikes", [], False),
    ("ndm_spikecleaner", "Spike Cleaner", "Remove dropout/flat waveforms", "preparation", "spikes", [], False),
    # ── Grouping ──
    ("ndm_setupgroups", "Setup Groups", "Build groups from probe file", "grouping", "spikes", [], False),
    ("ndm_spikegrouper", "Spike Grouper", "Auto-discover channel groups", "grouping", "spikes", [], False),
    ("ndm_estimategeometry", "Estimate Bundle Geometry", "Wire-bundle site layout from channel coherence",
     "grouping", "spikes", ["inputExtension"], False),
    # ── Detection ──
    ("ndm_detectspikes", "Detect Spikes", ".fil → .res (threshold detection)", "detection", "spikes",
     ["inputExtension"], False),
    # Extraction is a second pass: it reads the .res written by
    # ndm_detectspikes, so it carries no threshold/window parameters.
    ("ndm_extractspikes", "Extract Spikes", ".res + .fil → .spk (after Detect Spikes)", "detection", "spikes",
     ["inputExtension"], False),
    ("ndm_extractspikes_sdiff", "Extract Spikes (SDiff)",
     "Detect + Extract with method sdiff (alias; set parameters on Detect / Extract Spikes)",
     "detection", "spikes", [], True),
    ("ndm_extractspikes_stderiv", "Extract Spikes (StDeriv)",
     "Detect + Extract with method stderiv (alias; set parameters on Detect / Extract Spikes)",
     "detection", "spikes", [], True),
    # ── Alignment ──
    ("ndm_alignspikes", "Align Spikes ★", "Peak-align snippets before PCA", "alignment", "spikes", [], False),
    # ── Features ──
    ("ndm_pca", "PCA", ".spk → .fet", "features", "spikes", [], False),
    ("ndm_refeaturize", "Re-featurize", ".spk + .pca → .fet (no PCA refit)", "features", "spikes", [], False),
    ("ndm_pca_stderiv", "PCA (StDeriv)", "PCA with method stderiv (alias; set parameters on PCA)",
     "features", "spikes", [], True),
    # ── Sorting ──
    ("ndm_klustakwik", "KiloKlustaKwik", ".fet → .clu (CEM clustering)", "sorting", "spikes", [], False),
    ("ndm_autoklusta", "Auto-curate", "Learned merge/split curation of .clu", "sorting", "spikes", [], False),
    ("ndm_fiber-kit", "fiber-kit", "External fiber-kit sorter (ndm_fiber-kit must be on PATH)",
     "sorting", "spikes", [], False),
    # ── Post-sort ──
    ("ndm_reextractspikes", "Reextract Spikes", "2nd-pass detection + shadow clustering", "postprocess", "spikes", [], False),
    ("ndm_subcluster_unmatched", "Subcluster Unmatched", "Re-cluster the unmatched bin", "postprocess", "spikes", [], False),
    ("ndm_stripdat", "Strip DAT", "Remove sorted spikes: the signal base + s<round>", "postprocess", "spikes", [], False),
    ("ndm_redetectspikes", "Redetect Spikes", "2nd-round detection on the stripped .dat",
     "postprocess", "spikes", [], False),
    # ── Analysis ──
    ("ndm_estimatedrift", "Estimate Drift", "Compute probe drift from sorted units", "analysis", "", [], False),
    ("ndm_driftcorrect", "Drift Correct", ".spk → .spkC (waveforms at the reference position)",
     "analysis", "", [], False),
    ("ndm_applydrift", "Apply Drift", "Generate drift-adaptive chunk files", "analysis", "", [], False),
    ("ndm_drifttracker", "Drift Tracker", "Merge clusters along drift trajectories → .clu.N.drift",
     "analysis", "", [], False),
    ("ndm_decomposecollisions", "Decompose Collisions", "Separate collision waveforms", "analysis", "", [], False),
    ("ndm_localise", "Localise", "Spike source positions relative to the shank", "analysis", "", [], False),
    # ── LFP ──
    ("ndm_lfp", "LFP", ".dat → .lfp (downsampled)", "lfp", "lfp", ["inputExtension"], False),
    # Channel-subset excerpt of an existing binary.  Filed under lfp because
    # that is the usual source, but inputExtension points it at any of them
    # and the output extension follows the input.
    ("ndm_slicebinary", "Slice Binary", ".lfp/.dat → .<ext>.slice.<tag> (channel subset)", "lfp", "lfp",
     [("timeRange", ""), "inputExtension"], False),   # template value is an example
    # ── Output ──
    ("ndm_clean", "Clean", "Remove intermediate files", "output", "",
     ["hipass", "wideband", "parameterFiles", "pos", "spots"], False),
]


def template_entries() -> dict[str, list[tuple[str, str, str, bool]]]:
    """{program: [(name, value, status, commented)]} in template order, values
    as written (quotes stripped)."""
    out: dict = {}
    cur = None
    with open(TEMPLATE, encoding="utf-8") as fh:
        lines = fh.read().split("\n")
    i = 0
    while i < len(lines):
        ln = lines[i]
        m = re.match(r"^  - name: (\S+)\s*$", ln)
        if m:
            cur = m.group(1)
            out.setdefault(cur, [])
            i += 1
            continue
        if ln.startswith("    help:"):
            cur = None
        m = re.match(r"^      (#\s*)?- name: (\S+)\s*$", ln)
        if cur and m:
            commented = bool(m.group(1))
            name, value, status = m.group(2), "", "Optional"
            j = i + 1
            while j < len(lines):
                f = re.match(r"^      (?:#\s*)?  (value|status):\s*(.*?)\s*$", lines[j])
                if not f:
                    break
                if f.group(1) == "value":
                    value = f.group(2)
                else:
                    status = f.group(2)
                j += 1
            if len(value) >= 2 and value[0] == value[-1] and value[0] in "'\"":
                value = value[1:-1]
            out[cur].append((name, value, status, commented))
            i = j
            continue
        i += 1
    return out


def _c(s: str) -> str:
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") + '"'


def conditions() -> dict:
    """parameter_conditions.yaml, checked against the palette's parameters."""
    sys.path.insert(0, HERE)
    import parameter_conditions as pc
    tpl = template_entries()
    cond = pc.load()
    bad = pc.problems(cond, {m[0]: [n for n, *_ in tpl.get(m[0], [])] for m in META if not m[6]})
    if bad:
        raise SystemExit("parameter_conditions.yaml:\n  " + "\n  ".join(bad))
    return cond


def render() -> str:
    tpl = template_entries()
    cond = conditions()
    rows = []
    rows.append("// Generated by src/ndmanager/tools/pipeline_script_defs.py from")
    rows.append("// templates/template.yaml — edit those, then regenerate.  Included by")
    rows.append("// pipelinedefs.cpp inside the ndmScriptDefs() initializer.")
    cat = None
    for typ, label, brief, category, flag, extra, alias in META:
        if typ not in tpl and not alias:
            raise SystemExit(f"{typ}: no program block in templates/template.yaml")
        if category != cat:
            rows.append(f"// ── {category} ──")
            cat = category
        params = []
        shown = {(e if isinstance(e, str) else e[0]): (None if isinstance(e, str) else e[1])
                 for e in extra}
        if not alias:
            for name, value, status, commented in tpl[typ]:
                if commented:
                    # commented out in the template: the node offers it too.
                    # Named in META, with the template's value (or META's);
                    # otherwise empty, which is the plugin's default -- the
                    # commented value is often an example, not the default.
                    if name not in shown:
                        value = ""
                    elif shown[name] is not None:
                        value = shown[name]
                when = cond.get(typ, {}).get("when", {}).get(name)
                params.append(f"{{ {_c(name)}, {_c(value)}, {_c(status)}"
                              + (f", {_c(when)}" if when else "") + " }")
            missing = set(shown) - {n for n, *_ in tpl[typ]}
            if missing:
                raise SystemExit(f"{typ}: {sorted(missing)} not in the template")
        head = f"{{ {_c(typ)}, {_c(label)}, {_c(brief)}, {_c(category)}, {_c(flag)},"
        # what an empty value of a deciding parameter means (the plugin's default)
        assume = cond.get(typ, {}).get("assume", {})
        tail = ("},\n    {" + ", ".join(f"{{ {_c(k)}, {_c(v)} }}" for k, v in assume.items()) + "} },"
                if assume else "} },")
        if not params:
            rows.append(head + " {} },")
        else:
            rows.append(head)
            for k, p in enumerate(params):
                pre = "  {" if k == 0 else "   "
                post = tail if k == len(params) - 1 else ","
                rows.append(f"  {pre}{p}{post}")
    return "\n".join(rows) + "\n"


def _words(condition: str) -> str:
    """A condition in words, as the inspector's tooltip says it."""
    sys.path.insert(0, HERE)
    import parameter_conditions as pc
    alts = []
    for terms in pc.parse(condition):
        t = []
        for name, op, values in terms:
            shown = " or ".join(f"`{v}`" if v else "empty" for v in values)
            t.append({"=": f"`{name}` is {shown}", "!=": f"`{name}` is not {shown}",
                      ">0": f"`{name}` is over 0", "<=0": f"`{name}` is 0"}[op])
        alts.append(" and ".join(t))
    return "; or ".join(alts)


def render_conditions_doc() -> str:
    cond = conditions()
    label = {m[0]: m[1] for m in META}
    out = ["# Parameters that depend on other parameters", "",
           "<!-- Generated by src/ndmanager/tools/pipeline_script_defs.py from",
           "     src/ndmanager/tools/parameter_conditions.yaml: edit that, then regenerate. -->", "",
           "Some parameters of a plugin are read only under a setting of another one: the",
           "Butterworth corner frequencies when `filter` is `butterworth`, the re-centring",
           "options when the detection `method` is a stderiv one.  The Pipeline tab's inspector",
           "shows such a parameter only while its condition holds, and follows the deciding",
           "parameter as it is typed ([Pipeline tab](README.md#parameters-that-depend-on-others)).",
           "", "- A deciding parameter that is empty counts as the plugin's default (the *Empty means*",
           "  column).  The session file's own entry for the plugin is not looked at.",
           "- `*` in a value stands for anything: `stderiv*` is `stderiv`, `stderiv_C5`,",
           "  `stderiv_C5_D34`.  A list (`method: stderiv_C5,standard`) counts when one of its items does.",
           "- A parameter whose deciding parameter is itself not shown is not shown either.",
           "- Only what a script or its help text states is listed; every other parameter is always shown.",
           ""]
    for typ in [m[0] for m in META if m[0] in cond]:
        body = cond[typ]
        out += [f"## {label[typ].replace(' ★', '')} (`{typ}`)", "",
                "| Parameters | Shown when | Empty means |", "|---|---|---|"]
        for rule in body["rules"]:
            c = " ".join(str(rule["when"]).split())
            sys.path.insert(0, HERE)
            import parameter_conditions as pc
            assumed = "; ".join(f"`{n}` = `{body['assume'][n]}`" for n in pc.names(c) if n in body["assume"])
            out.append(f"| {', '.join('`' + p + '`' for p in rule['params'])} | {_words(c)} | {assumed} |")
        out.append("")
    return "\n".join(out)



def links() -> list:
    """parameter_links.yaml, checked against the palette's parameters."""
    sys.path.insert(0, HERE)
    import parameter_links as pl
    tpl = template_entries()
    found = pl.load()
    bad = pl.problems(found, {m[0]: [n for n, *_ in tpl.get(m[0], [])] for m in META if not m[6]},
                      aliases=[m[0] for m in META if m[6]])
    if bad:
        raise SystemExit("parameter_links.yaml:\n  " + "\n  ".join(bad))
    return found


def render_links() -> str:
    rows = ["// Generated by src/ndmanager/tools/pipeline_script_defs.py from",
            "// src/ndmanager/tools/parameter_links.yaml — edit that, then regenerate.",
            "// Included by pipelinedefs.cpp inside the ndmParamLinks() initializer.",
            "// { plugin, parameter, {{ source plugin, its parameter, constant, suffix parameter, suffix text }} }"]
    for l in links():
        rows.append(f"{{ {_c(l['plugin'])}, {_c(l['param'])}, {{")
        for s in l["sources"]:
            rows.append(f"    {{ {_c(s['plugin'])}, {_c(s['param'])}, {_c(s['constant'])}, "
                        f"{_c(s['suffixParam'])}, {_c(s['suffixText'])} }},")
        rows.append("  } },")
    return "\n".join(rows) + "\n"


def render_links_doc() -> str:
    import yaml
    links()                                   # checked
    with open(os.path.join(HERE, "parameter_links.yaml"), encoding="utf-8") as fh:
        groups = (yaml.safe_load(fh) or {}).get("links", [])
    label = {m[0]: m[1] for m in META}
    def step(p):
        return f"{label.get(p, p)} (`{p}`)"
    out = ["# Parameters that follow an earlier step", "",
           "<!-- Generated by src/ndmanager/tools/pipeline_script_defs.py from",
           "     src/ndmanager/tools/parameter_links.yaml: edit that, then regenerate. -->", "",
           "A parameter in this table names what an earlier step of the pipeline wrote.",
           "The Pipeline tab keeps it in step with that step: see",
           "[Parameters that follow the steps before](README.md#parameters-that-follow-the-steps-before).",
           "The nearest step is the one the fewest connections back.", ""]
    for g in groups:
        out += [f"## `{g['param']}`", ""]
        if "same" in g:
            starts = list(g.get("starts") or [])
            out += ["One value along the pipeline: each of these steps follows the nearest step of this list before it.", ""]
            out += [f"- {step(p)}: where the value is chosen; it follows nothing" for p in starts]
            out += [f"- {step(p)}" for p in g["same"]]
        else:
            out += [f"{step(g['to'])} follows the nearest of:", ""]
            out += [f"- {step(q.split('.', 1)[0])}, its `{q.split('.', 1)[1]}`" for q in g["from"]]
        for p, v in (g.get("gives") or {}).items():
            out.append(f"- {step(p)} has no such parameter and stands for `{v}`")
        for p in g.get("stops") or []:
            out.append(f"- {step(p)}: the value is not followed through this step")
        for p, sfx in (g.get("suffix") or {}).items():
            out += ["", f"While `{sfx['param']}` of {step(p)} is 2 or more, the steps after it follow "
                        f"its `{g['param']}` with `{sfx['text']}<{sfx['param']}>` appended."]
        out += ["", "Why: " + " ".join(str(g["why"]).split()), ""]
    return "\n".join(out).rstrip("\n") + "\n"



def profiles() -> dict:
    """parameter_profiles.yaml, checked against the palette's parameters."""
    sys.path.insert(0, HERE)
    import parameter_profiles as pp
    tpl = template_entries()
    found = pp.load()
    bad = pp.problems(found, {m[0]: [n for n, *_ in tpl.get(m[0], [])] for m in META if not m[6]})
    if bad:
        raise SystemExit("parameter_profiles.yaml:\n  " + "\n  ".join(bad))
    return found


def render_profiles() -> str:
    rows = ["// Generated by src/ndmanager/tools/pipeline_script_defs.py from",
            "// src/ndmanager/tools/parameter_profiles.yaml — edit that, then regenerate.",
            "// Included by pipelinedefs.cpp inside the ndmParamProfiles() initializer.",
            "// { plugin, profile, about, {{ parameter, value }} }"]
    for plugin, plist in profiles().items():
        for p in plist:
            rows.append(f"{{ {_c(plugin)}, {_c(p['name'])}, {_c(p['about'])},")
            rows.append("    {" + ", ".join(f"{{ {_c(k)}, {_c(v)} }}" for k, v in p["set"].items()) + "} },")
    return "\n".join(rows) + "\n"


def render_profiles_doc() -> str:
    label = {m[0]: m[1] for m in META}
    out = ["# Parameter profiles", "",
           "<!-- Generated by src/ndmanager/tools/pipeline_script_defs.py from",
           "     src/ndmanager/tools/parameter_profiles.yaml: edit that, then regenerate. -->", "",
           "A profile is a named set of values for parameters of a step that belong together. The",
           "Pipeline tab offers them in the **Profile** drop-down of a node: see",
           "[Profiles](README.md#profiles). An empty cell leaves the parameter to the plugin.", ""]
    for plugin, plist in profiles().items():
        keys = list(plist[0]["set"])
        out += [f"## {label.get(plugin, plugin)} (`{plugin}`)", ""]
        out += [f"- **{p['name']}**: {p['about']}" for p in plist]
        out += ["", "| Parameter | " + " | ".join(p["name"] for p in plist) + " |",
                "|---|" + "---|" * len(plist)]
        for k in keys:
            out.append(f"| `{k}` | " + " | ".join((f"`{p['set'][k]}`" if p["set"][k] else "") for p in plist) + " |")
        out.append("")
    return "\n".join(out).rstrip("\n") + "\n"

def template_help() -> dict[str, str]:
    """{program: help text} from the template's program blocks."""
    import yaml
    with open(TEMPLATE, encoding="utf-8") as fh:
        doc = yaml.safe_load(fh) or {}
    return {p["name"]: (p.get("help") or "") for p in doc.get("programs") or []}


HELP_HEADING = re.compile(r"^# (\S.*?)\s*$")
HELP_CAPS = re.compile(r"^[A-Z][A-Z0-9 /()-]+$")


def help_sections(text: str) -> dict[str, str]:
    """{parameter: its section of a help text}.  A section starts at a line
    `# name` (or `# a / b`, `# a, b` for several names sharing it) and runs
    to the next such line or ALL-CAPS heading; its paragraphs are kept, each
    joined into one line."""
    out: dict[str, str] = {}
    names: list[str] = []
    body: list[str] = []

    def flush():
        if names:
            paras = [" ".join(p.split()) for p in "\n".join(body).split("\n\n")]
            joined = "\n\n".join(p for p in paras if p)
            for n in names:
                out.setdefault(n, joined)

    for ln in text.split("\n"):
        m = HELP_HEADING.match(ln)
        if m and not ln.startswith("# -"):
            flush()
            heading = m.group(1).split(":")[0]     # "# mergeThresh: 30.0 (vs 42.0 ...)"
            names = [n for n in re.split(r"\s*[/,]\s*", heading)
                     if re.fullmatch(r"[A-Za-z][\w.]*", n)]
            body = []
        elif HELP_CAPS.match(ln.strip()) and ln == ln.lstrip():
            flush()
            names, body = [], []
        else:
            body.append(ln)
    flush()
    return out


# Blocks whose parameters are another block's, passed on: a parameter with
# no section of its own takes that block's section.
HELP_FROM = {
    # read_kk_param -b: the sub-clustering's KiloKlustaKwik options
    "ndm_subcluster_unmatched": ("ndm_klustakwik", "As for ndm_klustakwik, for the sub-clustering: "),
}


def choices() -> dict:
    """parameter_choices.yaml, checked against the palette's parameters."""
    sys.path.insert(0, HERE)
    import parameter_choices as pch
    tpl = template_entries()
    found = pch.load()
    bad = pch.problems(found, {m[0]: [n for n, *_ in tpl.get(m[0], [])] for m in META if not m[6]})
    if bad:
        raise SystemExit("parameter_choices.yaml:\n  " + "\n  ".join(bad))
    return found


def render_choices() -> str:
    rows = ["// Generated by src/ndmanager/tools/pipeline_script_defs.py from",
            "// src/ndmanager/tools/parameter_choices.yaml — edit that, then regenerate.",
            "// Included by pipelinedefs.cpp inside the ndmParamChoices() initializer.",
            "// { plugin, parameter, {values}, {command}, about, {{value, what it does}, ...} }"]
    for plugin, params in choices().items():
        for name, c in params.items():
            rows.append(f"{{ {_c(plugin)}, {_c(name)},")
            rows.append("    {" + ", ".join(_c(v) for v in c["values"]) + "},")
            rows.append("    {" + ", ".join(_c(w) for w in c["from"]) + "},")
            rows.append(f"    {_c(c['about'])},")
            rows.append("    {" + ", ".join(f"{{ {_c(v)}, {_c(t)} }}" for v, t in c["describe"].items()) + "} },")
    return "\n".join(rows) + "\n"


def render_choices_doc() -> str:
    out = ["# Parameter choices",
           "",
           "<!-- Generated by src/ndmanager/tools/pipeline_script_defs.py from",
           "     src/ndmanager/tools/parameter_choices.yaml; edit that, then regenerate. -->",
           "",
           "In the Pipeline tab's inspector, a parameter with choices has a list button in its field (and",
           "typing completes them). Another value can still be typed. Where a command is named, the list is",
           "what it prints, asked when the list is first opened; the values below stand when it cannot run.",
           "",
           "| Plugin | Parameter | Values | Asked from | What |",
           "|---|---|---|---|---|"]
    for plugin, params in choices().items():
        for name, c in params.items():
            out.append(f"| `{plugin}` | `{name}` | " + ", ".join(f"`{v}`" if v else "(empty)" for v in c["values"])
                       + " | " + (f"`{' '.join(c['from'])}`" if c["from"] else "—") + f" | {c['about']} |")
    out += ["", "## What each value does", "",
            "Shown in the hover help of a node in the Pipeline tab, for the value set (the plugin's default when",
            "the field is empty) of every parameter that applies with the node's other values.", ""]
    for plugin, params in choices().items():
        for name, c in params.items():
            for v, t in c["describe"].items():
                out.append(f"- `{plugin}` `{name}` = `{v}`: {t}")
    return "\n".join(out) + "\n"


def program_about(text: str) -> str:
    """The opening paragraph of a program's help: what it does, for a node's hover help."""
    lines = []
    for ln in text.split("\n"):
        if HELP_HEADING.match(ln) or (HELP_CAPS.match(ln.strip()) and ln == ln.lstrip()):
            break
        lines.append(ln)
    paras = [" ".join(p.split()) for p in "\n".join(lines).split("\n\n")]
    return next((p for p in paras if p), "")


def render_about() -> str:
    """programabout.inc: { program, the opening paragraph of its help } for every palette plugin."""
    helps = template_help()
    rows = ["// Generated by src/ndmanager/tools/pipeline_script_defs.py from",
            "// templates/template.yaml (the opening paragraph of each program's help) — edit",
            "// that, then regenerate.  Included by pipelinedefs.cpp inside ndmProgramAbout().",
            "// { program, what it does }"]
    for m in META:
        text = program_about(helps.get(m[0], ""))
        if text:
            rows.append(f"{{ {_c(m[0])}, {_c(text)} }},")
    return "\n".join(rows) + "\n"


def render_catalog() -> str:
    tpl = template_entries()
    helps = template_help()
    rows = [
        "// Generated by src/ndmanager/tools/pipeline_script_defs.py from",
        "// templates/template.yaml — edit that, then regenerate.  Included by",
        "// parametercatalog.cpp: { program, name, template value, status,",
        "// set in the template (false: commented out there), help }.",
    ]
    for prog in sorted(tpl):
        sections = help_sections(helps.get(prog, ""))
        if prog in HELP_FROM:
            other, prefix = HELP_FROM[prog]
            for name, text in help_sections(helps.get(other, "")).items():
                sections.setdefault(name, prefix + text)
        for name, value, status, commented in tpl[prog]:
            rows.append(f"{{ {_c(prog)}, {_c(name)}, {_c(value)}, {_c(status)}, "
                        f"{'false' if commented else 'true'},")
            rows.append(f"  {_c(sections.get(name, ''))} }},")
    return "\n".join(rows) + "\n"


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--check", action="store_true")
    a = ap.parse_args(argv)
    outputs = [(OUT, render()), (CATALOG, render_catalog()), (CONDITIONS_DOC, render_conditions_doc()),
               (LINKS_INC, render_links()), (LINKS_DOC, render_links_doc()),
               (PROFILES_INC, render_profiles()), (PROFILES_DOC, render_profiles_doc()),
               (CHOICES_INC, render_choices()), (CHOICES_DOC, render_choices_doc()),
               (ABOUT_INC, render_about())]
    if a.check:
        stale = []
        for path, text in outputs:
            try:
                same = Path(path).read_text(encoding="utf-8") == text
            except OSError:
                same = False
            if not same:
                stale.append(path)
                print(f"out of date: {path} (run {os.path.relpath(__file__, ROOT)})")
        return 1 if stale else 0
    for path, text in outputs:
        with open(path, "w", encoding="utf-8") as fh:
            fh.write(text)
        print(f"wrote {path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
