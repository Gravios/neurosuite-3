#!/usr/bin/env python3
"""The choices of a parameter in the Pipeline tab's inspector
(src/ndmanager/tools/parameter_choices.yaml; ndmanager --pipeline-links FILE
choices:<node>.<param> | pick:<node>.<param>=<value> ...).

  - the generated list and doc are current, and every entry names a plugin and
    a parameter of the palette;
  - the fiber-kit node's profile field offers fiber-kit's profiles as the
    installed fiber-kit lists them (`fk list profiles --names`): the listed
    order first, then what fiber-kit adds;
  - NEGATIVE CONTROL: without `fk` on PATH, the values of the file;
  - an entry chosen is the node's value, one edit of the plan, undone by Undo;
  - NEGATIVE CONTROL: a value the list does not offer cannot be picked, and a
    parameter without a list has none;
  - a path typed in the field is taken as it is;
  - while the pipeline runs, a pick is refused like any edit.

Needs the ndmanager binary (NDMANAGER_BIN, set by ctest, else on PATH) and
Qt's offscreen platform for the inspector's part; SKIPPED without them.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
TOOLS = os.path.join(ROOT, "src", "ndmanager", "tools")
SCRIPTS = os.path.abspath(os.path.join(HERE, "..", "scripts"))
fails = 0
YAML = "generalInfo:\n  date: ~\nacquisitionSystem: {nBits: 16, nChannels: 4, samplingRate: 20000}\nprograms: []\n"
PIPELINE = ("nodes:\n  - {id: n1, type: ndm_start, pos: [40, 40]}\n"
            "  - {id: n2, type: ndm_hipass, pos: [300, 40]}\n"
            "  - {id: n3, type: ndm_fiber-kit, pos: [560, 40], params: {profile: klusters}}\n"
            "edges:\n  - {from: n1, to: n2}\n  - {from: n2, to: n3}\n")
FAKE_FK = """#!/usr/bin/env bash
[ "$*" = "list profiles --names" ] && sleep "${FK_SLOW:-0}" && printf 'base\\nexp\\nklusters\\ncluster\\nnewone\\n' && exit 0
exit 2
"""
STEP = """#!/usr/bin/env bash
[ "$(basename "$0")" = ndm_hipass ] && sleep "${HIPASS_SLEEP:-0}"
exit 0
"""


def check(what, ok, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    if not ok and detail:
        print("        " + str(detail)[-1500:].replace("\n", "\n        "))
    fails += not ok


def main():
    r = subprocess.run([sys.executable, os.path.join(TOOLS, "pipeline_script_defs.py"), "--check"],
                       capture_output=True, text=True)
    check("parameterchoices.inc and doc/ndmanager/parameter-choices.md are current", r.returncode == 0, r.stdout + r.stderr)
    sys.path.insert(0, TOOLS)
    import parameter_choices as pch
    bad = pch.problems({"ndm_x": {"p": {"values": ["a"], "from": [], "about": "", "describe": {"b": "x"}}}},
                       {"ndm_x": ["p"]})
    check("a described value that is not one of the values is a problem",
          any("describe names 'b'" in b for b in bad), str(bad))
    found = pch.load()
    d = found["ndm_stripdat"]["subtractionMode"]["describe"]
    check("parameter_choices.yaml describes each subtractionMode value",
          set(d) == {"raw", "model", "knn", "botm"} and all(d.values()), str(d))
    inc = Path(os.path.join(ROOT, "src", "ndmanager", "src", "parameterchoices.inc")).read_text(encoding="utf-8")
    check("the generated .inc carries the descriptions",
          '{ "knn", "each spike\'s template is the median' in inc, inc[:400])
    about = Path(os.path.join(ROOT, "src", "ndmanager", "src", "programabout.inc")).read_text(encoding="utf-8")
    check("programabout.inc has each plugin's opening paragraph (ndm_hipass)",
          '{ "ndm_hipass", "High-pass filter a .dat file' in about, about[:400])
    bad = pch.problems({"ndm_x": {"p": {"values": [], "from": ["a;b"], "about": ""}}}, {"ndm_x": ["q"]})
    check("NEGATIVE CONTROL: the check finds an unknown parameter, no values and a shell command",
          len(bad) == 3, bad)

    nd = os.environ.get("NDMANAGER_BIN") or shutil.which("ndmanager")
    if not nd or not os.path.isfile(nd):
        print("test_parameter_choices: the inspector's part SKIPPED (ndmanager not found)")
        print("OK (0 failures)" if not fails else f"FAILED ({fails} failures)")
        return 1 if fails else 0
    with tempfile.TemporaryDirectory() as d:
        fake, nofk, steps = (os.path.join(d, x) for x in ("fake", "nofk", "steps"))
        for x in (fake, nofk, steps):
            os.mkdir(x)
        Path(os.path.join(fake, "fk")).write_text(FAKE_FK)
        os.chmod(os.path.join(fake, "fk"), 0o755)
        for name in ("ndm_hipass", "ndm_fiber-kit"):
            Path(os.path.join(steps, name)).write_text(STEP)
            os.chmod(os.path.join(steps, name), 0o755)
        # PATH without any fk: the system directories only, and the steps
        bare = os.pathsep.join([steps, SCRIPTS, "/usr/bin", "/bin"])
        count = [0]

        def tab(*ops, path, env=None):
            count[0] += 1
            s = os.path.join(d, "s%d" % count[0], "rat01")
            os.makedirs(s)
            Path(os.path.join(s, "rat01.yaml")).write_text(YAML)
            Path(os.path.join(s, "rat01.ndm.default.pipeline")).write_text(PIPELINE)
            out = os.path.join(s, "saved.pipeline")
            r = subprocess.run([nd, "--pipeline-links", "rat01.ndm.default.pipeline", *ops, "save:" + out],
                               capture_output=True, text=True, cwd=s, timeout=240,
                               env=dict(os.environ, QT_QPA_PLATFORM="offscreen", HOME=d, PATH=path, **(env or {})))
            text = Path(out).read_text() if os.path.exists(out) else ""
            m = re.search(r"type: ndm_fiber-kit.*?profile: '?([^'\n]*)'?\n", text, re.S)
            return {"rc": r.returncode, "out": r.stdout + r.stderr, "profile": m.group(1) if m else None,
                    "choices": [x[9:] for x in r.stdout.splitlines() if x.startswith("choices: ")]}

        t = tab("choices:n3.profile", path=os.pathsep.join([fake, bare]))
        check("the profile field offers what the installed fiber-kit lists: the file's order first, then its own",
              t["choices"] == ["klusters exp base cluster newone (asked)"], t["out"])
        import time
        t0 = time.monotonic()
        t = tab("inspect:n3", "model", path=os.pathsep.join([fake, bare]), env={"FK_SLOW": "8"})
        took = time.monotonic() - t0
        check("a slow fiber-kit does not hold the window up: the node is shown at once, fk asked in the background",
              t["rc"] == 0 and took < 7, f"{took:.1f} s " + t["out"])
        t = tab("choices:n3.profile", path=os.pathsep.join([fake, bare]), env={"FK_SLOW": "3"})
        check("... and its answer is used once it comes (a headless command waits for it)",
              t["choices"] == ["klusters exp base cluster newone (asked)"], t["out"])
        t = tab("choices:n3.profile", path=bare)
        check("NEGATIVE CONTROL: without fk on PATH, the values of the file",
              t["choices"] == ["klusters best exp base cluster rounds klusters-manifold morpho cluster-morpho cluster-gates (listed)"],
              t["out"])

        t = tab("pick:n3.profile=cluster", "model", "undo", path=bare)
        model = [x for x in t["out"].splitlines() if x.startswith("model: ")]
        check("an entry chosen is the node's value: one edit of the plan, asked about (Undo takes it back)",
              model and "plan=1" in model[0] and "unannounced=0" in model[0] and t["profile"] == "klusters", t["out"])
        t = tab("pick:n3.profile=cluster", path=bare)
        check("and is saved with the node", t["profile"] == "cluster", t["out"])
        t = tab("pick:n3.profile=nosuch", path=bare)
        check("NEGATIVE CONTROL: a value the list does not offer cannot be picked",
              t["rc"] == 1 and "not a value of the field's list" in t["out"], t["out"])
        t = tab("choices:n2.highPassHz", path=bare)
        check("NEGATIVE CONTROL: a parameter without a list has none",
              t["rc"] == 1 and "the field has no list" in t["out"], t["out"])
        t = tab("type:n3.profile=/data/my-profile.yaml", path=bare)
        check("a path typed in the field is taken as it is", t["profile"] == "/data/my-profile.yaml", t["out"])

        t = tab("save:rat01.ndm.default.pipeline", "run:nowait", "pick:n3.profile=cluster", "stop", path=bare,
                env={"HIPASS_SLEEP": "60"})
        check("while the pipeline runs a pick is refused, like any edit",
              t["profile"] == "klusters" and "is running" in t["out"], t["out"])

    print("OK (0 failures)" if not fails else f"FAILED ({fails} failures)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
