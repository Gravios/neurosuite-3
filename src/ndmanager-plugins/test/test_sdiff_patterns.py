#!/usr/bin/env python3
"""The Spike Groups page's ready-made difference patterns (ndmanager --sdiff-pattern).

For every kind and group size: one expression per channel, each a site minus
the mean of its references, the references those of the kind's rule (worked
out here independently), none of them the site itself; the pattern is an
expression pattern (order 6) for ndm_custody's ndm_sdiff_pattern_order, the
function the steps name the method token from; its numbers agree with a direct
evaluation.  A group too small for a kind, and an unknown kind, give nothing
and exit 1 (NEGATIVE CONTROL).

Needs ndmanager (NDMANAGER_BIN or on PATH); skipped without it.
Exits nonzero on failure (repo test convention).
"""
import os
import re
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.join(HERE, "..", "scripts")
fails = 0


def check(name, cond, detail=""):
    global fails
    if not cond:
        fails += 1
    print(f"  [{'PASS' if cond else 'FAIL'}] {name}{'' if cond else ': ' + str(detail)}")


def step_refs(i, n, step):
    refs = [j for j in (i - step, i + step) if 0 <= j < n]
    if len(refs) == 1:
        further = i - 2 * step if refs[0] < i else i + 2 * step
        if 0 <= further < n:
            refs.append(further)
    return sorted(refs)


RULES = {
    "nearest": lambda i, n: step_refs(i, n, 1),
    "second": lambda i, n: step_refs(i, n, 2),
    "far": lambda i, n: [j for j in range(n) if abs(j - i) >= 2],
    "others": lambda i, n: [j for j in range(n) if j != i],
}


def main():
    nd = os.environ.get("NDMANAGER_BIN") or shutil.which("ndmanager")
    if not nd or not os.path.isfile(nd):
        print("test_sdiff_patterns: SKIPPED (ndmanager not found)")
        return 0
    env = dict(os.environ, QT_QPA_PLATFORM="offscreen")

    def run(*args):
        r = subprocess.run([nd, "--sdiff-pattern", *args], capture_output=True, text=True, env=env, timeout=60)
        return r.returncode, r.stdout.strip()

    rc, listed = run("list")
    kinds = [ln.split("\t")[0] for ln in listed.split("\n") if ln]
    check("the kinds are listed with their menu text", rc == 0 and sorted(kinds) == sorted(RULES)
          and all("\t" in ln for ln in listed.split("\n")), listed)

    wrong, refused, patterns = [], [], {}
    for kind, rule in RULES.items():
        for n in list(range(1, 17)) + [32, 64]:
            rc, text = run(kind, str(n))
            want = [rule(i, n) for i in range(n)]
            if any(not r for r in want):                     # a site with no reference: no pattern
                if rc != 1 or text:
                    wrong.append((kind, n, "should give nothing", text[:40]))
                refused.append((kind, n))
                continue
            elements = text.split(", ")
            got = []
            for i, el in enumerate(elements):
                m = re.fullmatch(rf"c{i} - (?:c(\d+)|\((c\d+(?: \+ c\d+)+)\)/(\d+))", el)
                if not m:
                    got.append(None)
                    continue
                refs = [int(m.group(1))] if m.group(1) else [int(x[1:]) for x in m.group(2).split(" + ")]
                if m.group(3) and int(m.group(3)) != len(refs):
                    got.append(None)
                    continue
                got.append(refs)
            if rc != 0 or len(elements) != n or got != want:
                wrong.append((kind, n, text[:80]))
            patterns[kind, n] = text
    check(f"every kind, 1 to 64 channels: each site minus the mean of the rule's references ({len(patterns)} patterns)",
          not wrong, wrong[:3])
    check("NEGATIVE CONTROL: a group too small for a kind gives nothing, exit 1",
          {("far", 3), ("second", 3), ("nearest", 1), ("others", 1)} <= set(refused) and ("others", 2) not in refused, refused)
    rc, text = run("nosuch", "8")
    check("NEGATIVE CONTROL: an unknown kind gives nothing, exit 1", rc == 1 and not text, (rc, text))

    # the steps read it as an expression pattern (order 6)
    orders = set()
    for (kind, n), text in patterns.items():
        if n not in (2, 4, 8, 16):
            continue
        r = subprocess.run(["bash", "-c", '. "$1/ndm_custody"; ndm_sdiff_pattern_order "$2"', "x", SCRIPTS, text],
                           capture_output=True, text=True)
        orders.add(r.stdout.strip())
    check("the steps read each as an expression pattern (ndm_sdiff_pattern_order 6)", orders == {"6"}, orders)

    # the numbers: on a signal common to all sites every output is 0, and a unit on
    # one site comes out as 1 there and -1/k on the sites it is a reference of
    bad = []
    for (kind, n), text in patterns.items():
        if n > 16:
            continue
        ev = lambda x: [eval(el, {"__builtins__": {}}, {f"c{j}": x[j] for j in range(n)}) for el in text.split(", ")]
        if any(abs(v) > 1e-12 for v in ev([7.0] * n)):
            bad.append((kind, n, "common signal"))
        out = ev([1.0] + [0.0] * (n - 1))
        want = [1.0] + [-1.0 / len(RULES[kind](i, n)) if 0 in RULES[kind](i, n) else 0.0 for i in range(1, n)]
        if any(abs(a - b) > 1e-12 for a, b in zip(out, want)):
            bad.append((kind, n, "unit on c0"))
    check("evaluated: a signal common to all sites gives 0; a unit on c0 gives 1 there and -1/k where it is a reference",
          not bad, bad[:3])

    print("OK (0 failures)" if not fails else f"FAILED ({fails} failures)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
