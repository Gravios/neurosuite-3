#!/usr/bin/env python3
"""No ndm_* script passes a step's name to read_script_parameter as a parameter name.

read_script_parameter [-s script] [-a alt] SESSION name… tries each name in
turn in the script's own program block.  `read_script_parameter $session
ndm_x param` therefore first looks up a parameter called `ndm_x` (one YAML
read wasted per call, and a wrong value should a block ever hold a parameter
of that name); the block is chosen by $program, or by -s.

Exits nonzero on failure (repo test convention).
"""
import glob
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.join(HERE, "..", "scripts")
CALL = re.compile(r"read_script_parameter((?:\s+-[sa]\s+\S+)*)\s+(\S+)((?:\s+[^\s)|;`]+)*)")

bad = []
for path in sorted(glob.glob(os.path.join(SCRIPTS, "ndm_*"))):
    with open(path, encoding="utf-8", errors="replace") as fh:
        for no, line in enumerate(fh, 1):
            if line.lstrip().startswith("#") or "read_script_parameter()" in line:
                continue
            for m in CALL.finditer(line):
                names = m.group(3).split()
                if any(n.startswith("ndm_") for n in names):
                    bad.append(f"{os.path.basename(path)}:{no}: {m.group(0).strip()}")

for b in bad:
    print(f"  [FAIL] step name passed as a parameter name: {b}")
print(f"  [{'PASS' if not bad else 'FAIL'}] read_script_parameter gets parameter names only")
print("OK (0 failures)" if not bad else f"FAILED ({len(bad)} failures)")
sys.exit(1 if bad else 0)
