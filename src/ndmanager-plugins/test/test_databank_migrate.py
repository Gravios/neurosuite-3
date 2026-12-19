#!/usr/bin/env python3
"""ndm_databank moves a session between databank layouts, and says where its files are.

A flat session: .dat .fil .nrs and the YAML, groups 1 and 2 in spikeDetection (group 2 on
probeId 1), each with .res .spk .clu .fet, a stage of group 2 (.clu.standard.2.fc_unmix), an
untagged .spk of a group 3 the YAML does not list, files of types custody does not resolve
(.shadowmark, .wti, .eap, .strip: they move with their group), the session's own files that look
numbered (.dat.drift.1, .probe.0.probe, .evt.1, ndm_extractemg's per-probe .emg.1 .res.emg.1
.spk.emg.0: they stay), and another session's .clu beside them.

  * show: the layout and each group with its file count;
  * --dry-run lists the moves and moves nothing;
  * migrate: every group file into units/probe_<id+1>/spk_group_<g>/ (group 2 into probe_0002;
    group 3, no probe, into probe_0001), the session-wide files and the other session's file
    where they were, and the YAML gains one line, databank: {layout: units, version: 1};
    a moved file then locates as a units session;
  * NEGATIVE CONTROLS: a group with a Klusters working copy (.pending) or a destination that
    exists already: nothing moved, exit 1;
  * a move that fails half-way (a probe directory that is a file) puts back what it moved and
    leaves the YAML as it was;
  * migrate --to flat: back to the files and names it started with, the units tree gone;
  * a block-form key is replaced, not doubled.
"""
import os
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.normpath(os.path.join(HERE, "..", "scripts"))
TOOL = os.path.join(SCRIPTS, "ndm_databank")
sys.path.insert(0, SCRIPTS)
import ndm_resolve_io as nio  # noqa: E402

fails = 0


def check(ok, what, detail=""):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what + ("" if ok else "\n        " + str(detail)))
    fails += not ok


YAML = """parameters:
  version: '1.0'
  creator: test
acquisitionSystem: {nBits: 16, nChannels: 8, samplingRate: 20000}
spikeDetection:
  channelGroups:
    - channels: [0, 1, 2, 3]
      nSamples: 32
    - channels: [4, 5, 6, 7]
      nSamples: 32
      probeId: 1
"""

PROBES = """probes:
  - probeId: 0
    channelOffset: 0
  - probeId: 1
    channelOffset: 4
anatomicalDescription:
  channelGroups:
    - channels: [{id: 0, skip: 0}, {id: 1, skip: 0}, {id: 2, skip: 0}, {id: 3, skip: 0}]
      probeId: 0
    - channels: [{id: 4, skip: 0}, {id: 5, skip: 0}, {id: 6, skip: 0}, {id: 7, skip: 0}]
      probeId: 1
"""

WIDE = ["s.dat", "s.fil", "s.nrs", "t.clu.standard.1", "s.dat.drift.1", "s.probe.0.probe", "s.evt.1",
        "s.emg.1", "s.res.emg.1", "s.spk.emg.0"]                                   # EMG: named by probe
GROUP = ["s.%s.standard.%d" % (t, g) for g in (1, 2) for t in ("res", "spk", "clu", "fet")] + \
        ["s.clu.standard.2.fc_unmix", "s.spk.3",
         "s.shadowmark.standard.2", "s.wti.1", "s.eap.2.fc_unmix", "s.strip.1"]     # the writers' own types


def run(*args):
    return subprocess.run([sys.executable, TOOL] + list(args), capture_output=True, text=True)


def make(d):
    with open(os.path.join(d, "s.yaml"), "w") as fh:
        fh.write(YAML)
    for n in WIDE + GROUP:
        with open(os.path.join(d, n), "w") as fh:
            fh.write(n)                      # each file holds its own name: a move keeps its content


def tree(d):
    out = set()
    for root, _, files in os.walk(d):
        for f in files:
            out.add(os.path.relpath(os.path.join(root, f), d))
    return out


def where(name):
    g = nio.group_of_file(name, "s")
    probe = {1: 1, 2: 2}.get(g, 1)
    return "units/probe_%04d/spk_group_%04d/%s" % (probe, g, name)


def main():
    with tempfile.TemporaryDirectory() as d:
        make(d)
        base = os.path.join(d, "s")
        r = run("show", base)
        check(r.returncode == 0 and "layout flat, version 1" in r.stdout and "group 1: .  (6 files)" in r.stdout
              and "group 2: .  (7 files)" in r.stdout and "group 3: .  (1 file)" in r.stdout,
              "show: a flat session, its groups and their files", r.stdout + r.stderr)

        before = tree(d)
        r = run("migrate", base, "--dry-run")
        check(r.returncode == 0 and tree(d) == before and r.stdout.count(" -> ") == len(GROUP)
              and "s.clu.standard.2 -> units/probe_0002/spk_group_0002/s.clu.standard.2" in r.stdout,
              "--dry-run lists every move and moves nothing", r.stdout + r.stderr)

        # NEGATIVE CONTROL: a working copy means the session is open
        open(os.path.join(d, "s.clu.standard.1.pending"), "w").close()
        r = run("migrate", base)
        check(r.returncode == 1 and "working copies" in r.stderr and tree(d) == before | {"s.clu.standard.1.pending"},
              "NEGATIVE CONTROL: a .pending working copy: nothing moved, exit 1", r.stderr)
        os.remove(os.path.join(d, "s.clu.standard.1.pending"))
        # NEGATIVE CONTROL: a destination that exists
        os.makedirs(os.path.join(d, "units", "probe_0001", "spk_group_0001"))
        with open(os.path.join(d, where("s.res.standard.1")), "w") as fh:
            fh.write("other")
        r = run("migrate", base)
        check(r.returncode == 1 and "exists already" in r.stderr and os.path.exists(os.path.join(d, "s.res.standard.1")),
              "NEGATIVE CONTROL: a destination that exists: nothing moved, exit 1", r.stderr)
        os.remove(os.path.join(d, where("s.res.standard.1")))

        # a move that fails half-way is put back
        os.makedirs(os.path.join(d, "units"), exist_ok=True)
        with open(os.path.join(d, "units", "probe_0002"), "w") as fh:
            fh.write("in the way")
        yaml_before = Path(base + ".yaml").read_text()
        r = run("migrate", base)
        check(r.returncode == 1 and "back where they were" in r.stderr
              and all(os.path.exists(os.path.join(d, n)) for n in GROUP) and Path(base + ".yaml").read_text() == yaml_before,
              "a move that fails half-way: the moved files are put back, the YAML unchanged", r.stderr)
        os.remove(os.path.join(d, "units", "probe_0002"))

        r = run("migrate", base)
        after = tree(d)
        want = set(WIDE) | {"s.yaml"} | {where(n) for n in GROUP}
        check(r.returncode == 0 and want <= after and not any(os.path.exists(os.path.join(d, n)) for n in GROUP),
              "migrate: every group file under units/probe_<id+1>/spk_group_<g>/, the rest where it was",
              sorted(after ^ want))
        check(all(Path(os.path.join(d, where(n))).read_text() == n for n in GROUP), "each file moved with its content")
        y = Path(base + ".yaml").read_text()
        check(y == YAML.replace("  creator: test\n", "  creator: test\ndatabank: {layout: units, version: 1}\n"),
              "the YAML gains one line after parameters, and is otherwise as it was", y)
        s = nio.locate_session(os.path.join(d, where("s.clu.standard.2")))
        check(s.ok and s.layout.name == "units" and os.path.samefile(s.dir, d)
              and s.resolve("res", 2, "standard").found, "a moved file locates as a units session, and resolves")
        r = run("show", base)
        check("layout units" in r.stdout and "group 2: units/probe_0002/spk_group_0002/  (7 files)" in r.stdout,
              "show: the units session", r.stdout)
        r = run("migrate", base)
        check(r.returncode == 0 and "nothing to move" in r.stdout, "migrate to the layout it has: nothing to do")

        r = run("migrate", base, "--to", "flat")
        check(r.returncode == 0 and tree(d) == before and not os.path.exists(os.path.join(d, "units"))
              and "databank: {layout: flat, version: 1}" in Path(base + ".yaml").read_text(),
              "migrate --to flat: the files it started with, the units tree gone, the key says flat",
              sorted(tree(d) ^ before))

    with tempfile.TemporaryDirectory() as d:
        make(d)
        base = os.path.join(d, "s")
        with open(base + ".yaml", "w") as fh:
            fh.write(YAML.replace("acquisitionSystem:", "databank:\n  layout: flat\n  version: 1\nacquisitionSystem:"))
        r = run("migrate", base)
        y = Path(base + ".yaml").read_text()
        check(r.returncode == 0 and y.count("databank") == 1 and "databank: {layout: units, version: 1}" in y
              and "  layout: flat" not in y and "acquisitionSystem:" in y,
              "a block-form key is replaced, not doubled", y)
        r = run("migrate", base, "--to", "hives")
        check(r.returncode == 1 and "not known" in r.stderr, "a layout not known is refused")

    # two probes listed, a spike group without probeId (2026-12-04: groups 9-12 of a two-probe
    # session went under probe_0001): migrate refuses, naming the anatomical group's probeId
    with tempfile.TemporaryDirectory() as d:
        make(d)
        base = os.path.join(d, "s")
        two = YAML.replace("      probeId: 1\n", "") + PROBES
        with open(base + ".yaml", "w") as fh:
            fh.write(two)
        before = tree(d)
        r = run("migrate", base)
        check(r.returncode == 1 and "spike group 2 has no probeId" in r.stderr and "says probeId: 1" in r.stderr
              and "spike group 1 has no probeId" in r.stderr and "says probeId: 0" in r.stderr
              and tree(d) == before and Path(base + ".yaml").read_text() == two,
              "two probes, groups without probeId: migrate refuses, names each anatomical probeId, moves nothing",
              r.stderr)
        with open(base + ".yaml", "w") as fh:
            fh.write("spikeDetection: [\n")
        r = run("migrate", base)
        check(r.returncode == 1 and tree(d) - {"s.yaml"} == before - {"s.yaml"},
              "a YAML that does not read: migrate refuses, moves nothing", r.stderr)
        # an older YAML: no probes: section, but two probe files beside it
        with open(base + ".yaml", "w") as fh:
            fh.write(YAML.replace("      probeId: 1\n", ""))
        open(base + ".probe.1.probe", "w").close()
        r = run("migrate", base)
        check(r.returncode == 1 and "spike group 2 has no probeId (the session has probes 0, 1)" in r.stderr
              and not os.path.exists(os.path.join(d, "units")),
              "no probes: section but s.probe.0.probe and s.probe.1.probe: migrate refuses", r.stderr)
        os.remove(base + ".probe.1.probe")
        # NEGATIVE CONTROL: one probe listed and no probeId anywhere is a one-probe session -- migrates
        with open(base + ".yaml", "w") as fh:
            fh.write(YAML.replace("      probeId: 1\n", "") + PROBES.split("  - probeId: 1")[0])
        r = run("migrate", base, "--dry-run")
        check(r.returncode == 0 and "units/probe_0001/spk_group_0002/" in r.stdout,
              "NEGATIVE CONTROL: one probe and no probeId: migrates, group 2 under probe_0001", r.stderr)

    # sync: the session migrated with group 2 on probe 0; the YAML then gains its probeId 1
    with tempfile.TemporaryDirectory() as d:
        make(d)
        base = os.path.join(d, "s")
        with open(base + ".yaml", "w") as fh:
            fh.write(YAML.replace("      probeId: 1\n", ""))
        r = run("migrate", base)
        check(r.returncode == 0 and os.path.isfile(os.path.join(d, "units/probe_0001/spk_group_0002/s.clu.standard.2")),
              "sync setup: group 2 migrated under probe_0001", r.stderr)
        r = run("sync", base)
        check(r.returncode == 0 and "every spike group is in the directory" in r.stdout,
              "sync with nothing to move says so", r.stdout + r.stderr)
        y = Path(base + ".yaml").read_text().replace("    - channels: [4, 5, 6, 7]\n      nSamples: 32\n",
                                                 "    - channels: [4, 5, 6, 7]\n      nSamples: 32\n      probeId: 1\n")
        y = y.replace("    - channels: [0, 1, 2, 3]\n      nSamples: 32\n",
                      "    - channels: [0, 1, 2, 3]\n      nSamples: 32\n      probeId: 0\n")
        with open(base + ".yaml", "w") as fh:
            fh.write(y + PROBES)
        g1 = sorted(os.listdir(os.path.join(d, "units/probe_0001/spk_group_0001")))
        r = run("sync", base, "--dry-run")
        check(r.returncode == 0 and "units/probe_0001/spk_group_0002/s.clu.standard.2 -> units/probe_0002/spk_group_0002/" in r.stdout
              and os.path.isdir(os.path.join(d, "units/probe_0001/spk_group_0002")), "sync --dry-run lists the moves, moves nothing", r.stdout)
        r = run("sync", base)
        g2 = sorted(os.listdir(os.path.join(d, "units/probe_0002/spk_group_0002")))
        check(r.returncode == 0 and len(g2) == 7 and not os.path.exists(os.path.join(d, "units/probe_0001/spk_group_0002"))
              and sorted(os.listdir(os.path.join(d, "units/probe_0001/spk_group_0001"))) == g1,
              "sync: group 2's 7 files to probe_0002, its old directory removed; NEGATIVE CONTROL: group 1 stays", r.stdout + r.stderr)
        s2 = nio.locate_session(os.path.join(d, "units/probe_0002/spk_group_0002/s.clu.standard.2"))
        check(s2.ok and s2.resolve("res", 2, "standard").found, "after sync the group resolves where the YAML puts it")
    # ── a run of ndm_start holds the session ──
    with tempfile.TemporaryDirectory() as d:
        import socket
        make(d)
        lock = os.path.join(d, "s.ndm.lock")
        os.mkdir(lock)
        started = " ".join(subprocess.run(["ps", "-o", "lstart=", "-p", str(os.getpid())], capture_output=True,
                                          text=True, env=dict(os.environ, LC_ALL="C")).stdout.split())
        with open(os.path.join(lock, "owner"), "w") as fh:        # as ndm_start writes it; this test is the "run"
            fh.write("\t".join([str(os.getpid()), socket.gethostname(), started, "2026-12-11T12:00:00+01:00", "default"]) + "\n")
        before = tree(d)
        r = run("migrate", os.path.join(d, "s"))
        check(r.returncode == 1 and "holds this session" in r.stderr and tree(d) == before,
              "migrate while a run holds the session: refused, nothing moved, the YAML as it was", r.stdout + r.stderr)
        r = run("migrate", os.path.join(d, "s"), "--dry-run")
        check(r.returncode == 0 and "nothing can be moved while it runs" in r.stderr and "->" in r.stdout and tree(d) == before,
              "a dry run says so and still lists the moves", r.stdout + r.stderr)
        with open(os.path.join(lock, "owner"), "w") as fh:        # a run that is gone: no such process
            fh.write("\t".join(["999999999", socket.gethostname(), started, "2026-12-11T12:00:00+01:00", "default"]) + "\n")
        r = run("migrate", os.path.join(d, "s"))
        check(r.returncode == 0 and tree(d) != before,
              "NEGATIVE CONTROL: the lock of a run that is gone does not refuse", r.stdout + r.stderr)
    print("FAILED" if fails else "PASSED", f"({fails} failure(s))" if fails else "")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
