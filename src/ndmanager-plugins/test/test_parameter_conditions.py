#!/usr/bin/env python3
"""Parameters that depend on other parameters (tools/parameter_conditions.yaml).

  - the conditions name plugins and parameters that exist, a deciding
    parameter with an assumed default is looked at by a condition, nothing
    depends on itself, and the generated files (pipelinescriptdefs.inc,
    doc/ndmanager/parameter-conditions.md) are up to date;
  - the grammar: values, wildcards, lists, != and "not set", > 0 / <= 0,
    && before ||, text that is not a condition is refused;
  - a parameter is not shown when the parameter that decides it is not;
  - the Pipeline tab agrees: for every plugin with conditions, and every
    value its conditions mention for each deciding parameter, ndmanager
    --pipeline-check brackets exactly the parameters the Python evaluation
    says are not read (needs ndmanager; skipped without it);
  - NEGATIVE CONTROLS: a deciding value changes what is shown; a parameter
    without a condition is shown whatever the others say.

Exits nonzero on failure (repo test convention).
"""
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
TOOLS = os.path.join(ROOT, "src", "ndmanager", "tools")
sys.path.insert(0, TOOLS)
import parameter_conditions as pc      # noqa: E402
import pipeline_script_defs as gen     # noqa: E402

fails = 0


def check(name, cond, detail=""):
    global fails
    if not cond:
        fails += 1
    print(f"  [{'PASS' if cond else 'FAIL'}] {name}{'' if cond else ': ' + str(detail)}")


def refused(text):
    try:
        pc.parse(text)
    except ValueError:
        return True
    return False


def main():
    r = subprocess.run([sys.executable, os.path.join(TOOLS, "pipeline_script_defs.py"), "--check"],
                       capture_output=True, text=True)
    check("the generated files are up to date", r.returncode == 0, r.stdout.strip())
    cond = pc.load()
    tpl = gen.template_entries()
    params = {m[0]: [n for n, *_ in tpl.get(m[0], [])] for m in gen.META if not m[6]}
    bad = pc.problems(cond, params)
    check("the conditions name plugins and parameters that exist", not bad, "; ".join(bad))
    looped = pc.problems({"p": {"assume": {}, "when": {"a": "b = 1", "b": "a = 1"}, "rules": []}}, {"p": ["a", "b"]})
    check("NEGATIVE CONTROL: a parameter that depends on itself is reported", any("itself" in b for b in looped), looped)
    unknown = pc.problems({"p": {"assume": {"z": "1"}, "when": {"a": "q = 1"}, "rules": []}}, {"p": ["a"]})
    check("NEGATIVE CONTROL: an unknown deciding parameter and an unused assumption are reported",
          len(unknown) == 2, unknown)

    def v(d):
        return (lambda n: d.get(n, ""))
    cases = [
        ("filter = butterworth", {"filter": "butterworth"}, True),
        ("filter = butterworth", {"filter": "median"}, False),
        ("method = stderiv*|cmstd", {"method": "stderiv_C5_D34"}, True),
        ("method = stderiv*|cmstd", {"method": "cmstd"}, True),
        ("method = stderiv*|cmstd", {"method": "standard"}, False),
        ("method = stderiv*|cmstd", {"method": "xstderiv"}, False),
        ("method = sdiff*", {"method": "standard, sdiff"}, True),
        ("method != standard*", {"method": "standard,stderiv_C5"}, False),
        ("method != standard*", {"method": "stderiv_C5"}, True),
        ("gate !=", {"gate": ""}, False),
        ("gate !=", {"gate": "dip"}, True),
        ("n > 0", {"n": "0.5"}, True), ("n > 0", {"n": "0.0"}, False), ("n > 0", {"n": ""}, False),
        ("n > 0", {"n": "abc"}, False), ("n <= 0", {"n": "0"}, True), ("n <= 0", {"n": "-1"}, True),
        ("n <= 0", {"n": "3"}, False),
        ("a = 1 && b = 2 || c = 3", {"a": "1", "b": "2"}, True),
        ("a = 1 && b = 2 || c = 3", {"a": "1", "c": "3"}, True),
        ("a = 1 && b = 2 || c = 3", {"a": "1", "b": "9"}, False),
        ("m = *_U?", {"m": "standard_U4"}, True), ("m = *_U?", {"m": "standard_U"}, False),
    ]
    wrong = [(c, d) for c, d, want in cases if pc.holds(c, v(d)) != want]
    check(f"the grammar: {len(cases)} cases", not wrong, wrong)
    check("text that is not a condition is refused",
          all(refused(t) for t in ("filter", "a > 1", "a = ", "= b", "a ~ b")) and not refused("a !="))

    strip = cond["ndm_stripdat"]
    def shown(p, d):
        return pc.applies(strip, p, v(d))
    check("a parameter is not shown when the one that decides it is not (pairMaxLag under pairFit under model)",
          shown("pairMaxLag", {"subtractionMode": "model", "pairFit": "yes"})
          and not shown("pairMaxLag", {"subtractionMode": "raw", "pairFit": "yes"})
          and not shown("pairMaxLag", {"subtractionMode": "model"}))
    check("an empty deciding parameter is the plugin's default (retireFil: inPlace auto, naming lineage)",
          shown("retireFil", {}) and not shown("retireFil", {"naming": "legacy"})
          and not shown("retireFil", {"inPlace": "no"}))
    check("NEGATIVE CONTROL: a parameter without a condition is shown whatever the others say",
          shown("overwrite", {"subtractionMode": "botm", "naming": "legacy"}))

    # ── the Pipeline tab agrees ──
    nd = os.environ.get("NDMANAGER_BIN") or shutil.which("ndmanager")
    if not nd or not os.path.isfile(nd):
        print("  [SKIP] the Pipeline tab's evaluation (ndmanager not found)")
    else:
        variants = []        # (plugin, {deciding parameter: value})
        for plugin, body in cond.items():
            variants.append((plugin, {}))
            for c in dict.fromkeys(body["when"].values()):
                for terms in pc.parse(c):
                    for name, _op, values in terms:
                        tries = [x.replace("*", "_C5").replace("?", "4") for x in values if x] \
                                + ["0", "1", "2", "0.5", "no", "other", "standard,stderiv_C5,sdiff"]
                        for t in dict.fromkeys(tries):
                            variants.append((plugin, {name: t}))
            # two deciding parameters at once, for the chains
            names = list(dict.fromkeys(n for c in body["when"].values() for n in pc.names(c)))
            for a in names:
                for b in names:
                    if a < b:
                        for c in body["when"].values():
                            for terms in pc.parse(c):
                                for name, _op, values in terms:
                                    if name == a and values and values[0]:
                                        variants.append((plugin, {a: values[0].replace("*", ""), b: "yes"}))
                                        variants.append((plugin, {a: values[0].replace("*", ""), b: "1"}))
        lines = ["nodes:", "  - {id: n0, type: ndm_start}"]
        for k, (plugin, vals) in enumerate(variants, 1):
            ps = ", ".join(f"{yaml_key(n)}: '{x}'" for n, x in vals.items())
            lines.append(f"  - {{id: n{k}, type: {plugin}, params: {{{ps}}}}}")
        lines += ["edges: []", "loops: []"]
        with tempfile.TemporaryDirectory() as d:
            src, out = os.path.join(d, "in.pipeline"), os.path.join(d, "out.pipeline")
            Path(src).write_text("\n".join(lines) + "\n")
            r = subprocess.run([nd, "--pipeline-check", src, out], capture_output=True, text=True,
                               env=dict(os.environ, QT_QPA_PLATFORM="offscreen"), timeout=300)
        got = {}
        for ln in r.stdout.split("\n"):
            head, sep, rest = ln.partition(": ")
            if sep and head.split()[0][1:].isdigit():
                got[int(head.split()[0][1:])] = rest.split()
        differ, changed = [], 0
        for k, (plugin, vals) in enumerate(variants, 1):
            listed = got.get(k)
            if listed is None:
                differ.append((plugin, vals, "node not printed"))
                continue
            hidden_cpp = {p[1:-1].split("=")[0] for p in listed if p.startswith("(")}
            names = [p.strip("()").split("=")[0] for p in listed]
            hidden_py = {p for p in names if not pc.applies(cond[plugin], p, v(vals))}
            if hidden_cpp != hidden_py:
                differ.append((plugin, vals, sorted(hidden_cpp ^ hidden_py)))
            base = {p for p in names if not pc.applies(cond[plugin], p, v({}))}
            changed += hidden_py != base
        check(f"the Pipeline tab hides the same parameters as the map says ({len(variants)} nodes, {len(cond)} plugins)",
              r.returncode == 0 and not differ, (r.stderr[-300:], differ[:4]))
        check(f"NEGATIVE CONTROL: the deciding values change what is shown ({changed} of the nodes differ from their plugin's default)",
              changed > len(cond))

    print("OK (0 failures)" if not fails else f"FAILED ({fails} failures)")
    return 1 if fails else 0


def yaml_key(name):
    return f"'{name}'" if "." in name else name


if __name__ == "__main__":
    sys.exit(main())
