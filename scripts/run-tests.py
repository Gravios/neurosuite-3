#!/usr/bin/env python3
"""run-tests.py -- the whole test suite on every core, with a report to send back.

    scripts/run-tests.py [BUILD]              # every registered test (default BUILD: ./build)
    scripts/run-tests.py build -j 8           # 8 at a time (default: the cores)
    scripts/run-tests.py build -R klusters    # only the tests whose name matches (ctest -R)
    scripts/run-tests.py build -L selftest    # only a label (ctest -L)
    scripts/run-tests.py build --failed       # only what did not pass last time (ctest --rerun-failed)

The build must be configured with -DNS_BUILD_TESTS=ON and built (tests/README.md).  The tests run
under ctest, which already keeps them apart (a process and a work folder each); this script adds the
REPORT, in --report DIR (default <BUILD>/test-report):

  * report.txt   the machine and versions, the counts, and for each failure its KIND, the lines
                 that name what failed and the end of its output -- made to be pasted; the skipped
                 tests with their reason;
  * report.json  the same, for a program;
  * logs/<test>.log  the whole output of every test that did not pass.

The kinds: `check failed` (a test's own FAIL lines), `exception: <Type>` (a Python traceback),
`missing package: <name>`, `timeout`, `crash (<signal>)`, `sanitizer: <kind>`, `assertion`,
`not built` (a registered test whose program is not in the build: build everything first),
`not run: <why>`, `failed` (anything else).

Exit code: 0 all passed, 1 a test failed, 2 the build has no tests or ctest could not run.
"""
import argparse
import glob
import json
import os
import platform
import re
import shutil
import subprocess
import sys
import time
import xml.etree.ElementTree as ET

TAIL = 25                     # lines of a failed test's output in report.txt (all of it is in logs/)
FAIL_LINE = re.compile(r"^\s*(FAIL\b|FAILED\b|not ok\b|\[FAIL\]|FAIL!)")


def classify(message, out):
    """The KIND of a failure, most specific first: ctest's own word for it, then the output."""
    m = (message or "").strip()
    low = m.lower()
    if "timeout" in low:
        return "timeout"
    for sig in ("SEGFAULT", "ILLEGAL", "INTERRUPT", "NUMERICAL", "BUS", "ABORT", "Subprocess aborted", "Child aborted"):
        if sig.lower() in low:
            return f"crash ({m})"
    found = re.findall(r"^(?:ModuleNotFoundError: No module named|ImportError: cannot import name) ['\"]?([\w.]+)", out, re.M)
    if found:
        return f"missing package: {found[-1]}"
    san = re.search(r"ERROR: (AddressSanitizer|ThreadSanitizer|LeakSanitizer|UndefinedBehaviorSanitizer)(?:: ([\w-]+))?", out)
    if san:
        return f"sanitizer: {san.group(1)}" + (f" {san.group(2)}" if san.group(2) else "")
    if any(FAIL_LINE.match(ln) for ln in out.splitlines()):
        return "check failed"
    found = re.findall(r"^([A-Za-z_][\w.]*(?:Error|Exception|Exit|Interrupt)):? ", out, re.M)
    if found and "Traceback (most recent call last)" in out:
        return f"exception: {found[-1].split('.')[-1]}"
    if re.search(r"Assertion .* failed|ASSERT: |terminate called", out):
        return "assertion"
    if "not run" in low or "not found" in low or "unable to find" in low:
        return f"not run: {m}"
    return "failed" if low in ("", "failed") else f"failed ({m})"


def detail_of(out, root):
    """The lines of a failed test's output that name what failed."""
    lines = [ln.rstrip() for ln in out.splitlines() if ln.strip()]
    keep = [ln.strip() for ln in lines if FAIL_LINE.match(ln) or ln.lstrip().startswith(("ERROR", "QFATAL", "==ERROR"))][:12]
    if "Traceback (most recent call last)" in out:
        tb = lines[max(i for i, ln in enumerate(lines) if ln.startswith("Traceback")):]
        keep += [ln.strip() for ln in tb if ln.lstrip().startswith("File ") and root in ln][-2:] + [tb[-1].strip()]
    return keep


def versions(root, build):
    v = {"python": platform.python_version(), "platform": platform.platform(), "cores": os.cpu_count()}
    for key, cmd in (("neurosuite-3", ["git", "-C", root, "describe", "--always", "--dirty"]),
                     ("cmake", ["cmake", "--version"]), ("ctest", ["ctest", "--version"])):
        try:
            got = subprocess.run(cmd, capture_output=True, text=True, timeout=20).stdout.strip().splitlines()
            v[key] = got[0].replace("cmake version ", "").replace("ctest version ", "") if got else "-"
        except (OSError, subprocess.TimeoutExpired):
            v[key] = "-"
    try:
        with open(os.path.join(build, "CMakeCache.txt"), encoding="utf-8", errors="replace") as fh:
            cache = fh.read()
        for key, name in (("compiler", "CMAKE_CXX_COMPILER"), ("build type", "CMAKE_BUILD_TYPE"), ("Qt", "Qt6_DIR")):
            m = re.search(rf"^{name}:[A-Z]+=(.*)$", cache, re.M)
            v[key] = (m.group(1) or "-") if m else "-"
    except OSError:
        pass
    for mod in ("numpy", "scipy", "yaml"):
        try:
            v[mod] = __import__(mod).__version__
        except Exception:                       # noqa: BLE001 - absent or broken: the report says which
            v[mod] = "-"
    return v


def read_junit(path, root):
    out = []
    for case in ET.parse(path).getroot().iter("testcase"):
        text = (case.findtext("system-out") or "")
        fail, skip = case.find("failure"), case.find("skipped")
        status = "FAIL" if fail is not None or case.get("status") == "fail" else "skip" if skip is not None or case.get("status") in ("notrun", "disabled") else "ok"
        lines = [ln for ln in text.splitlines() if ln.strip()]
        labels = [p.get("value", "") for p in case.iter("property") if p.get("name") == "cmake_labels"]
        r = dict(name=case.get("name", "?"), status=status, seconds=float(case.get("time") or 0), labels=labels,
                 last=lines[-1].strip()[:300] if lines else "", kind="", detail=[], output=text)
        if skip is not None and "find executable" in (skip.get("message") or "").lower():
            # registered, but its program is not in the build: nothing was tested
            r["status"], r["kind"], status = "FAIL", "not built", "not built"
        if status == "FAIL":
            r["kind"] = classify(fail.get("message") if fail is not None else "", text)
            r["detail"] = detail_of(text, root)
        elif status == "skip":
            r["kind"] = "skipped"
        out.append(r)
    return out


def write_report(folder, results, info, seconds, argv):
    logs = os.path.join(folder, "logs")
    os.makedirs(logs, exist_ok=True)
    for f in glob.glob(os.path.join(logs, "*.log")):       # the last run's
        os.remove(f)
    bad = [r for r in results if r["status"] == "FAIL"]
    skipped = [r for r in results if r["status"] == "skip"]
    for r in bad:
        with open(os.path.join(logs, re.sub(r"[^A-Za-z0-9_.-]+", "_", r["name"]) + ".log"), "w", encoding="utf-8") as fh:
            fh.write(r["output"])
    with open(os.path.join(folder, "report.json"), "w", encoding="utf-8") as fh:
        json.dump(dict(info=info, argv=argv, seconds=round(seconds, 1),
                       tests=[{k: (round(v, 2) if k == "seconds" else v) for k, v in r.items() if k != "output"} for r in results]),
                  fh, indent=1)
    kinds = {}
    for r in bad:
        kinds.setdefault(r["kind"], []).append(r["name"])
    path = os.path.join(folder, "report.txt")
    with open(path, "w", encoding="utf-8") as fh:
        fh.write("neurosuite-3 test report\n" + "  ".join(f"{k} {v}" for k, v in info.items()) + "\n")
        fh.write(f"run-tests.py {' '.join(argv)}: {len(results) - len(bad) - len(skipped)} of {len(results)} passed, "
                 f"{len(bad)} failed, {len(skipped)} skipped, {seconds:.0f} s\n")
        for kind, names in sorted(kinds.items()):
            fh.write(f"\n{kind} ({len(names)}): {' '.join(names)}\n")
        for r in bad:
            if r["kind"] == "not built":
                continue                                   # named in the line of its kind
            fh.write(f"\n=== {r['name']}  [{r['kind']}]  {r['seconds']:.1f} s\n")
            for ln in r["detail"]:
                fh.write(f"  {ln[:300]}\n")
            tail = [ln for ln in r["output"].rstrip().splitlines() if ln.strip()][-TAIL:]
            fh.write(f"  --- the last {len(tail)} lines ---\n" + "".join(f"  | {ln[:300]}\n" for ln in tail))
        if skipped:
            fh.write(f"\nskipped ({len(skipped)}):\n" + "".join(f"  {r['name']}: {r['last'][:200]}\n" for r in skipped))
    return path


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    ap = argparse.ArgumentParser(prog="run-tests.py", description="Run the registered tests side by side and write a report "
                                 "of what failed and how (report.txt, report.json, logs/).")
    ap.add_argument("build", nargs="?", default="build", help="the build folder (default: build)")
    ap.add_argument("-j", "--jobs", type=int, default=os.cpu_count() or 1, help="tests at a time (default: the cores)")
    ap.add_argument("-R", dest="regex", default=None, metavar="REGEX", help="only the tests whose name matches")
    ap.add_argument("-E", dest="exclude", default=None, metavar="REGEX", help="not the tests whose name matches")
    ap.add_argument("-L", dest="label", default=None, metavar="LABEL", help="only the tests with this label (selftest, ndmanager-plugins, ...)")
    ap.add_argument("--failed", action="store_true", help="only the tests that did not pass last time")
    ap.add_argument("--timeout", type=int, default=1500, help="seconds one test may take (default 1500)")
    ap.add_argument("--report", default=None, metavar="DIR", help="where the report goes (default: <BUILD>/test-report)")
    a = ap.parse_args()
    if a.jobs < 1 or a.timeout < 1:
        ap.error("-j and --timeout are 1 or more")
    build = os.path.abspath(a.build)
    if not os.path.isfile(os.path.join(build, "CMakeCache.txt")):
        print(f"run-tests.py: {build} is not a build folder (no CMakeCache.txt); configure with -DNS_BUILD_TESTS=ON", file=sys.stderr)
        return 2
    if not shutil.which("ctest"):
        print("run-tests.py: ctest is not on the PATH (it comes with CMake)", file=sys.stderr)
        return 2
    folder = os.path.abspath(a.report or os.path.join(build, "test-report"))
    os.makedirs(folder, exist_ok=True)
    junit = os.path.join(folder, "ctest-junit.xml")
    if os.path.exists(junit):
        os.remove(junit)
    cmd = ["ctest", "--test-dir", build, "-j", str(a.jobs), "--timeout", str(a.timeout), "--output-junit", junit]
    for flag, value in (("-R", a.regex), ("-E", a.exclude), ("-L", a.label)):
        if value:
            cmd += [flag, value]
    if a.failed:
        cmd.append("--rerun-failed")
    env = dict(os.environ)
    if not env.get("DISPLAY") and not env.get("WAYLAND_DISPLAY"):
        env.setdefault("QT_QPA_PLATFORM", "offscreen")       # the Qt tests need no screen
    t0 = time.time()
    rc = subprocess.run(cmd, env=env).returncode
    wall = time.time() - t0
    if not os.path.isfile(junit):
        print(f"run-tests.py: ctest wrote no results (exit {rc}); CMake 3.21 or newer is needed for --output-junit", file=sys.stderr)
        return 2
    results = read_junit(junit, root)
    if not results:
        print("run-tests.py: no test ran" + (" (the build was configured without -DNS_BUILD_TESTS=ON?)" if not a.failed else
                                             " (nothing failed last time)"), file=sys.stderr)
        return 0 if a.failed else 2
    path = write_report(folder, results, versions(root, build), wall, sys.argv[1:])
    bad = [r for r in results if r["status"] == "FAIL"]
    print()
    unbuilt = sum(r["kind"] == "not built" for r in bad)
    if unbuilt:
        print(f"  {unbuilt} tests are not built: cmake --build {a.build} --parallel")
    for r in bad:
        if r["kind"] == "not built":
            continue
        print(f"  {r['name']}  [{r['kind']}]")
        for ln in r["detail"][:6]:
            print(f"      {ln[:110]}")
    print(f"{len(results) - len(bad) - sum(r['status'] == 'skip' for r in results)} of {len(results)} passed, {len(bad)} failed, "
          f"{sum(r['status'] == 'skip' for r in results)} skipped in {wall:.0f} s, {a.jobs} at a time")
    print(f"report: {path}" + (" (send this file; the whole outputs are in logs/ beside it)" if bad else ""))
    return 1 if bad else 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        print("\ninterrupted", file=sys.stderr)
        sys.exit(130)
