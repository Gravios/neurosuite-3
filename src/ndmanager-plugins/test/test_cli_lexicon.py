#!/usr/bin/env python3
"""ndm keeps the shared command-line lexicon (cli-lexicon; cli-lexicon.toml at the top of the tree).

  - every command the manifest in cli-lexicon.toml names is one ndm knows: it is in `ndm help`, and each of
    its long options is in `ndm help` or the command's own --help (the manifest describes the script, it is
    not a wish list);
  - `cli-lexicon check` on that manifest has no error: the checker of the submodule external/cli-lexicon
    when it is checked out, else an installed cli-lexicon (SKIPPED with neither);
  - control: a manifest naming a command ndm does not have fails the first check.
"""
import os
import subprocess
import sys

try:
    import tomllib
except ImportError:              # Python < 3.11: the tomli backport (a cli-lexicon dependency there)
    try:
        import tomli as tomllib
    except ImportError:
        tomllib = None

HERE = os.path.dirname(os.path.abspath(__file__))
TOP = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
SUBMODULE = os.path.join(TOP, "external", "cli-lexicon", "src")
if os.path.isdir(os.path.join(SUBMODULE, "cli_lexicon")):
    sys.path.insert(0, SUBMODULE)          # the checker of the commit neurosuite-3 records
NDM = os.path.join(HERE, "..", "scripts", "ndm")
fails = 0


def check(cond, what):
    global fails
    print(f"  [{'PASS' if cond else 'FAIL'}] {what}")
    if not cond:
        fails += 1


def ndm(*args):
    r = subprocess.run(["bash", NDM, *args], capture_output=True, text=True, cwd=HERE)
    return r.returncode, r.stdout + r.stderr


def described(doc, overview):
    """[(command, problem)] of a manifest against the script."""
    bad = []
    for name, spec in (doc.get("commands") or {}).items():
        if f"ndm {name}" not in overview:
            bad.append((name, "not in ndm help"))
            continue
        rc, own = ndm(name, "--help")
        for o in spec.get("options", []):
            for flag in o.split("=")[0].split("/"):
                if flag.startswith("--") and flag not in overview and flag not in own:
                    bad.append((name, f"{flag} not in its help"))
    return bad


def main():
    if tomllib is None:
        print("SKIP test_cli_lexicon: no TOML reader (Python < 3.11 without tomli)")
        return
    with open(os.path.join(TOP, "cli-lexicon.toml"), "rb") as fh:
        doc = tomllib.load(fh)
    rc, overview = ndm("help")
    check(rc == 0 and "usage: ndm" in overview, "ndm help")
    bad = described(doc, overview)
    check(not bad, f"the manifest describes the script ({bad[:4]})")
    fake = dict(doc, commands=dict(doc["commands"], frobnicate={"help": "x"}))
    check(("frobnicate", "not in ndm help") in described(fake, overview), "control: a command ndm lacks is caught")
    try:
        from cli_lexicon import load, check as chk, model
    except ImportError:
        print("SKIPPED: cli-lexicon is neither checked out (git submodule update --init external/cli-lexicon) "
              "nor installed (the checker part)")
        return
    import cli_lexicon
    print(f"  cli-lexicon {cli_lexicon.__version__} from {os.path.dirname(cli_lexicon.__file__)}")
    root = model.from_manifest(doc, "ndm")
    f = chk.check(root, load(), doc)
    errors = [(x.rule, x.where, x.spelling) for x in f if x.level == "error" and not x.exempt]
    check(not errors, f"cli-lexicon check: no error ({errors[:4]})")


if __name__ == "__main__":
    main()
    if fails:
        print(f"FAILED ({fails})")
        sys.exit(1)
    print("OK (0 failures)")
