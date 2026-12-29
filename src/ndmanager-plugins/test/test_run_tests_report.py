#!/usr/bin/env python3
"""scripts/run-tests.py: the KIND it gives a failed test, and the report it writes from ctest's results.

  * classify(): ctest's own word (Timeout, SEGFAULT), a missing package, a sanitizer, a test's FAIL
    lines, a Python traceback, an assertion; NEGATIVE CONTROL: plain output is just `failed`;
  * read_junit(): a passed, a failed and a skipped test of a ctest result file, and one whose program
    is not in the build (`not built`, a failure: nothing was tested);
  * write_report(): report.txt names each failure under its kind with the lines that say what failed,
    lists the skipped with their reason, and logs/ holds the failed tests' output only.
"""
import importlib.util
import json
import os
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
spec = importlib.util.spec_from_file_location("run_tests", os.path.join(ROOT, "scripts", "run-tests.py"))
rt = importlib.util.module_from_spec(spec)
spec.loader.exec_module(rt)

fails = 0


def check(cond, name, detail=""):
    global fails
    print(("  ok:   " if cond else "  FAIL: ") + name + ("" if cond else f"  [{detail}]"))
    fails += not cond


JUNIT = """<?xml version="1.0" encoding="UTF-8"?>
<testsuite name="(empty)" tests="4" failures="1" disabled="0" skipped="2" hostname="" time="3" timestamp="2026-12-29T10:25:06">
 <testcase name="core_test_a" classname="core_test_a" time="0.03" status="run"><properties/><system-out>OK: 49 checks, 0 failed
</system-out></testcase>
 <testcase name="selftest_b" classname="selftest_b" time="0.3" status="notrun"><skipped message="SKIP_RETURN_CODE=77"/>
  <properties><property name="cmake_labels" value="selftest"/></properties><system-out>test_b: SKIP (no KiloKlustaKwik_cpu)
</system-out></testcase>
 <testcase name="selftest_c" classname="selftest_c" time="3.4" status="fail"><failure message="Failed"/>
  <properties><property name="cmake_labels" value="selftest"/></properties><system-out>  ok:   one
  FAIL: the session opened and every step ran
FAILED (1 failure(s))
</system-out></testcase>
 <testcase name="klusters_test_d" classname="klusters_test_d" time="0" status="notrun"><skipped message="Unable to find executable"/>
  <properties/><system-out>Unable to find executable: /b/klusters_test_d</system-out></testcase>
</testsuite>
"""


def main():
    tb = "Traceback (most recent call last):\n  File \"t.py\", line 3, in <module>\n    d['a']\nKeyError: 'a'\n"
    cases = [("Timeout", "", "timeout"), ("SEGFAULT", "", "crash (SEGFAULT)"), ("Subprocess aborted", "", "crash (Subprocess aborted)"),
             ("Failed", tb.replace("KeyError: 'a'", "ModuleNotFoundError: No module named 'yaml'"), "missing package: yaml"),
             ("Failed", "==1==ERROR: AddressSanitizer: heap-use-after-free on address 0x1\n", "sanitizer: AddressSanitizer heap-use-after-free"),
             ("Failed", "  ok:   a\n  FAIL: b\n", "check failed"), ("Failed", "not ok 3 - c\n", "check failed"),
             ("Failed", tb, "exception: KeyError"), ("Failed", "t: t.cpp:9: int main(): Assertion `x' failed.\n", "assertion"),
             ("Failed", "something went wrong\n", "failed")]
    for message, out, want in cases:
        got = rt.classify(message, out)
        check(got == want, f"classify: {want}", got)
    with tempfile.TemporaryDirectory() as d:
        path = os.path.join(d, "j.xml")
        with open(path, "w", encoding="utf-8") as fh:
            fh.write(JUNIT)
        res = {r["name"]: r for r in rt.read_junit(path, ROOT)}
        check([res[k]["status"] for k in ("core_test_a", "selftest_b", "selftest_c", "klusters_test_d")] == ["ok", "skip", "FAIL", "FAIL"],
              "a passed, a skipped, a failed test; one whose program is not built counts as failed", str({k: v["status"] for k, v in res.items()}))
        check(res["selftest_c"]["kind"] == "check failed" and res["selftest_c"]["detail"][0] == "FAIL: the session opened and every step ran"
              and res["selftest_c"]["labels"] == ["selftest"], "the failed one: its kind, the line that names what failed, its label")
        check(res["klusters_test_d"]["kind"] == "not built" and res["selftest_b"]["kind"] == "skipped" and not res["core_test_a"]["kind"],
              "`not built` and `skipped` are told apart, NEGATIVE CONTROL: a passed test has no kind")
        rep = os.path.join(d, "rep")
        txt = rt.write_report(rep, list(res.values()), {"python": "3.x"}, 3.0, ["build"])
        with open(txt, encoding="utf-8") as fh:
            text = fh.read()
        check("1 of 4 passed, 2 failed, 1 skipped" in text and "check failed (1): selftest_c" in text and "not built (1): klusters_test_d" in text
              and "=== selftest_c  [check failed]" in text and "=== klusters_test_d" not in text
              and "selftest_b: test_b: SKIP (no KiloKlustaKwik_cpu)" in text,
              "report.txt: the counts, the failures by kind, the failed test's lines, the skipped with their reason", text[:600])
        with open(os.path.join(rep, "report.json"), encoding="utf-8") as fh:
            js = json.load(fh)
        check(len(js["tests"]) == 4 and all("output" not in t for t in js["tests"]), "report.json: every test, without its output")
        check(sorted(os.listdir(os.path.join(rep, "logs"))) == ["klusters_test_d.log", "selftest_c.log"],
              "logs/: the output of what did not pass, NEGATIVE CONTROL: none for the passed and the skipped")
    print(f"test_run_tests_report: {'PASS' if not fails else 'FAIL'} ({fails} failed)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
