#!/usr/bin/env python3
"""The ThreadSanitizer reports of a test run (scripts/tsan/run-ctest.sh), grouped.

    scripts/tsan/summarize.py <log dir> [-x N] [--check]

A report is ours when the top frame of both of its accesses is in our code: in one of our
binaries (a Qt or standard-library header inlined there counts) and, at its first frame with a
source path, in this repository's src/.  Those are grouped by kind and the two places, most
frequent first; -x N prints the N-th group's first report.  The rest are counted, as are the
runtime failures ("CHECK failed": the process ended there, with the run's exitcode).
With --check the exit status is 3 when there is a report in our code or a runtime failure
(what the CI job fails on), else 0.
"""
import collections
import glob
import os
import re
import sys
from pathlib import Path

SRC = os.path.realpath(os.path.join(os.path.dirname(__file__), "..", "..", "src")) + "/"
SYSTEM = re.compile(r"\((?:libQt6|libc\.so|libstdc\+\+|libclang_rt|libtsan|libomp|libgomp|libarcher|libglib"
                    r"|libgobject|libfontconfig|libfreetype|libgcc|libm\.so|ld-linux|libdbus|libpthread)")
FRAME = re.compile(r"\s+#\d+ (\S+) (\S+)")


def place(section):
    """'function file:line' of an access whose top frame is ours, else None."""
    frames = [line for line in section.split("\n") if FRAME.match(line)]
    if not frames or SYSTEM.search(frames[0]):
        return None
    for line in frames:
        fn, where = FRAME.match(line).groups()
        if where.startswith(SRC):
            return f"{fn} src/{where[len(SRC):]}"
    return None


def main():
    args = sys.argv[1:]
    show = None
    check = "--check" in args
    if check:
        args.remove("--check")
    if "-x" in args:
        i = args.index("-x")
        show = int(args[i + 1])
        del args[i:i + 2]
    if len(args) != 1:
        sys.exit(__doc__)
    groups = collections.OrderedDict()
    other = 0
    checks = collections.Counter()
    for path in sorted(glob.glob(os.path.join(args[0], "*"))):
        text = Path(path).read_text(errors="replace")
        for m in re.finditer(r"ThreadSanitizer: CHECK failed: (\S+)", text):
            checks[f"{m.group(1)} ({os.path.basename(path).split('.')[-2] or '?'})"] += 1
        for rep in text.split("==================")[1:]:
            m = re.search(r"WARNING: ThreadSanitizer: ([^(\n]+)", rep)
            if not m:
                continue
            accesses = [s for s in re.split(r"\n\n", rep)
                        if re.search(r"^\s+(Read|Write|Atomic|Previous)", s, re.M)][:2]
            places = [place(s) for s in accesses]
            if len(places) < 2 or not all(places):
                other += 1
                continue
            g = groups.setdefault((m.group(1).strip(),) + tuple(places), {"n": 0, "report": rep})
            g["n"] += 1
    ranked = sorted(groups.items(), key=lambda kv: -kv[1]["n"])
    print(f"ours: {sum(g['n'] for _, g in ranked)} reports in {len(ranked)} pairs; "
          f"elsewhere: {other}; runtime failures: {sum(checks.values())}")
    for what, n in checks.most_common():
        print(f"    CHECK failed {what}: {n}")
    for i, (key, g) in enumerate(ranked):
        print(f"{i:3} [{g['n']:4}] {key[0]}\n      {key[1]}\n      {key[2]}")
    if show is not None:
        report = ranked[show][1]["report"]
        print(re.sub(r" \(BuildId: \w+\)", "", report.replace(SRC, "src/")))
    if check and (ranked or checks):
        sys.exit(3)


if __name__ == "__main__":
    main()
