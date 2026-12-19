#!/usr/bin/env python3
"""No program of the plugins exists twice under one name.

The scripts (src/ndmanager-plugins/scripts) and the compiled programs
(src/ndmanager-plugins/src/<name>) are installed into the same directory, so a
script named like a compiled program is one file replacing the other, by the
order of the install - and, before the install, whichever PATH finds first.
(process_spikegrouper was both until 2026-12-11: a Python script that did not
take the arguments ndm_spikegrouper passes, beside the C++ program that does.)

  - no file in scripts/ has the name of a compiled program;
  - NEGATIVE CONTROL: the check finds one that has.
"""
import os
import re
import sys
import tempfile
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, ".."))


def compiled(src):
    names = set()
    for d in sorted(os.listdir(src)):
        cm = os.path.join(src, d, "CMakeLists.txt")
        if os.path.isfile(cm):
            names |= set(re.findall(r"add_executable\(\s*([\w.-]+)", Path(cm).read_text(encoding="utf-8")))
    return names


def twice(scripts, src):
    # by the name it is installed under: process_x.py is not process_x
    return sorted(set(os.listdir(scripts)) & compiled(src))


def main():
    fails = 0
    both = twice(os.path.join(ROOT, "scripts"), os.path.join(ROOT, "src"))
    n = len(compiled(os.path.join(ROOT, "src")))
    ok = n > 20 and not both
    print(("  ok:   " if ok else "  FAIL: ") + "no file in scripts/ has the name of a compiled program (%d programs)" % n
          + ("" if ok else ": " + ", ".join(both)))
    fails += not ok
    with tempfile.TemporaryDirectory() as d:
        os.makedirs(os.path.join(d, "src", "process_x"))
        os.mkdir(os.path.join(d, "scripts"))
        Path(os.path.join(d, "src", "process_x", "CMakeLists.txt")).write_text("add_executable(process_x a.cpp)\n")
        Path(os.path.join(d, "scripts", "process_x")).write_text("#!/usr/bin/env python3\n")
        Path(os.path.join(d, "scripts", "process_y")).write_text("#!/usr/bin/env python3\n")
        found = twice(os.path.join(d, "scripts"), os.path.join(d, "src"))
    ok = found == ["process_x"]
    print(("  ok:   " if ok else "  FAIL: ") + "NEGATIVE CONTROL: the check finds one that has" + ("" if ok else ": %s" % found))
    fails += not ok
    print("OK (0 failures)" if not fails else f"FAILED ({fails} failures)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
