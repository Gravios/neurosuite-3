#!/usr/bin/env python3
"""The SYCL backends' fallbacks, on the <program>_syclhost twins (the real
SYCL source compiled against the host stand-in, test/sycl_host):

  1. with a GPU the program says it runs on the SYCL device (the GPU path is
     taken, so the GPU-against-CPU tests that also run on the twins compare
     the two paths and not the CPU path with itself);
  2. with no GPU (NS_SYCL_HOST_NO_GPU=1) it says so and runs on the CPU, with
     output identical to -c (forced CPU);
  3. a double-precision run on a GPU without fp64 (NS_SYCL_HOST_NO_FP64=1)
     says so and runs on the CPU, identical to -c (programs with a double
     precision option);
  NEGATIVE CONTROL: the comparison catches a one-sample difference.

Each run also ends with the program's timing line on stderr (StageTimer,
neurosuite/core/stagetimer.hpp; process_medianthreshold only with -v): with
the GPU it names the SYCL path and a stage "on SYCL GPU", without one the CPU.

The twins come from $<TWIN>_BIN (set by ctest); a program whose twin is not
built is skipped, and with none the test says SKIPPED.  Exits nonzero on
failure.
"""
import os
import re
import subprocess
import sys
import tempfile

import numpy as np
from pathlib import Path

fails = 0


def check(name, ok, detail=""):
    global fails
    print(f"  [{'PASS' if ok else 'FAIL'}] {name}{'' if ok else ': ' + detail}")
    if not ok:
        fails += 1


def butterworth(binary, tmp, extra_env, args):
    rng = np.random.default_rng(7)
    x = (rng.standard_normal((40000, 5)) * 400).astype(np.int16)
    src, dst = os.path.join(tmp, "in.dat"), os.path.join(tmp, "out.fil")
    x.tofile(src)
    env = dict(os.environ, **extra_env)
    r = subprocess.run([binary, "-n", "5", "-s", "20000", "-v"] + args + [src, dst],
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                       env=env, timeout=300, check=False)
    out = np.fromfile(dst, np.int16) if r.returncode == 0 else None
    return r.returncode, r.stdout, out


def medianfilter(binary, tmp, extra_env, args):
    rng = np.random.default_rng(8)
    x = (rng.standard_normal((30000, 6)) * 300).astype(np.int16)
    src, dst = os.path.join(tmp, "in.dat"), os.path.join(tmp, "out.fil")
    x.tofile(src)
    env = dict(os.environ, **extra_env)
    r = subprocess.run([binary, "-n", "6", "-w", "10", "-v"] + args + [src, dst],
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                       env=env, timeout=300, check=False)
    out = np.fromfile(dst, np.int16) if r.returncode == 0 else None
    return r.returncode, r.stdout, out


def medianthreshold(binary, tmp, extra_env, args):
    """The thresholds it prints, as the output (bytes of its last line)."""
    rng = np.random.default_rng(9)
    x = (rng.standard_normal((20001, 6)) * 150).astype(np.int16)
    src = os.path.join(tmp, "in.dat")
    x.tofile(src)
    env = dict(os.environ, **extra_env)
    r = subprocess.run([binary, "-f", src, "-n", "6", "-c", "0,1,2:3,4,5"] + args,
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
                       env=env, timeout=300, check=False)
    rv = subprocess.run([binary, "-f", src, "-n", "6", "-c", "0,1,2:3,4,5", "-v"] + args,
                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                        env=env, timeout=300, check=False)
    lines = r.stdout.strip().splitlines()
    out = np.frombuffer(lines[-1].encode(), np.uint8) if r.returncode == 0 and lines else None
    return r.returncode, rv.stdout, out


def spikegrouper(binary, tmp, extra_env, args):
    """The spikeDetection groups it writes back to the YAML, as the output."""
    n, T = 12, 400000
    rng = np.random.default_rng(10)
    x = rng.standard_normal((T, n)) * 30
    for start, chs in ((0, range(6)), (7, range(6, 12))):   # two co-firing sets
        for t in rng.integers(100, T - 100, 400) + start:
            x[t, list(chs)] -= 400
    src = os.path.join(tmp, "s.fil")
    x.astype(np.int16).tofile(src)
    yml = os.path.join(tmp, "s.yaml")
    with open(yml, "w") as f:
        f.write("anatomicalDescription:\n  channelGroups:\n    - channels:\n")
        f.writelines(f"        - id: {c}\n" for c in range(n))
        f.write("spikeDetection:\n  channelGroups:\n    - channels:\n")
        f.writelines(f"        - {c}\n" for c in range(n))
        f.write("      nSamples: 32\n      peakSampleIndex: 16\n")
    env = dict(os.environ, **extra_env)
    r = subprocess.run([binary, "--fil", src, "--yaml", yml, "--nchannels", str(n),
                        "--sampling-rate", "20000", "--window-sec", "20", "-v"] + args,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                       env=env, timeout=300, check=False)
    out = np.frombuffer(Path(yml).read_bytes(), np.uint8) if r.returncode == 0 else None
    return r.returncode, r.stdout, out


# program -> (twin variable, runner, what -v prints on the GPU path,
#             the double-precision arguments or None)
PROGRAMS = {
    "process_butterworth": ("PROCESS_BUTTERWORTH_SYCLHOST_BIN", butterworth, "path: SYCL GPU",
                            ["-p", "double"]),
    "process_medianfilter": ("PROCESS_MEDIANFILTER_SYCLHOST_BIN", medianfilter,
                             "Using SYCL GPU path", None),
    "process_medianthreshold": ("PROCESS_MEDIANTHRESHOLD_SYCLHOST_BIN", medianthreshold,
                                "[SYCL medianthreshold]", None),
    "process_spikegrouper": ("PROCESS_SPIKEGROUPER_SYCLHOST_BIN", spikegrouper,
                             "SYCL GPU path", None),
}


# Programs without a force-CPU option (-c means something else there), and
# the ones whose option has another name.
NO_FORCE_CPU = {"process_medianthreshold"}
FORCE_CPU = {"process_spikegrouper": "--cpu"}


def main():
    found = 0
    for prog, (var, run, gpu_says, double_args) in PROGRAMS.items():
        binary = os.environ.get(var)
        if not binary or not os.path.exists(binary):
            continue
        found += 1
        print(f"{prog} (host stand-in)")
        with tempfile.TemporaryDirectory() as tmp:
            rc, log, gpu = run(binary, tmp, {}, [])
            check("1. a GPU: the SYCL path", rc == 0 and "SYCL device" in log and gpu_says in log,
                  log[-300:])
            timing = re.search(rf"^{prog}: time [0-9.]+ s \(path: SYCL GPU[^)]*\): .*on SYCL GPU [0-9.]+ s",
                               log, re.M)
            check("1. ... its timing line names the path and the GPU stage", timing is not None, log[-300:])
            rc, log, nogpu = run(binary, tmp, {"NS_SYCL_HOST_NO_GPU": "1"}, [])
            check("2. no GPU: says so, runs on the CPU",
                  rc == 0 and "no usable SYCL GPU" in log, log[-300:])
            check("2. ... its timing line says CPU and no GPU stage",
                  re.search(rf"^{prog}: time .*\(path: CPU[^)]*\)", log, re.M) is not None
                  and "on SYCL GPU" not in log.split(f"{prog}: time")[-1], log[-300:])
            if prog in NO_FORCE_CPU:
                # No -c: the CPU result is the no-GPU run, and the GPU path is exact.
                cpu = nogpu
                check("2. ... the GPU result equals it", gpu is not None and nogpu is not None
                      and np.array_equal(gpu, nogpu))
            else:
                force = FORCE_CPU.get(prog, "-c")
                _, _, cpu = run(binary, tmp, {}, [force])
                check(f"2. ... identical to {force}", nogpu is not None and cpu is not None
                      and np.array_equal(nogpu, cpu))
            if double_args is not None:
                rc, log, nofp64 = run(binary, tmp, {"NS_SYCL_HOST_NO_FP64": "1"}, double_args)
                _, _, cpu_d = run(binary, tmp, {}, ["-c"] + double_args)
                check("3. double on a GPU without fp64: says so, runs on the CPU",
                      rc == 0 and "no double precision" in log, log[-300:])
                check("3. ... identical to -c", nofp64 is not None and cpu_d is not None
                      and np.array_equal(nofp64, cpu_d))
            if cpu is not None:
                bad = cpu.copy()
                bad[len(bad) // 2] += 1
                check("NEGATIVE CONTROL: a one-sample difference is caught", not np.array_equal(bad, cpu))
    if not found:
        print("SKIPPED: no <program>_syclhost twin built (a SYCL or GPU build tests the real path)")
        return 0
    print("FAILED" if fails else "all passed")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
