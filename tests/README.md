# neurosuite-3 regression test suite

This page is the one reference for running the tests. The test suite is
opt-in (`NS_BUILD_TESTS`, off by default), so normal builds are unaffected.
Everything runs under `ctest`: the C++ unit tests, the ndmanager-plugins script
tests, the fiber-kit contract check (when a fiber-kit checkout is given) and
the build-system checks. CI runs all of it on every push
(`.github/workflows/ci-linux.yml`; Windows and macOS build in
`ci-windows.yml` and `ci-macos.yml`).

## Running everything

```sh
cmake -B build -S . -DNS_BUILD_TESTS=ON
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

### With a report to send back

`scripts/run-tests.py` runs the same tests through `ctest`, on every core, and writes what failed
and how:

```sh
scripts/run-tests.py build                 # every registered test, as many at a time as there are cores
scripts/run-tests.py build -j 8            # 8 at a time
scripts/run-tests.py build -R klusters     # only the tests whose name matches (-E: all but those)
scripts/run-tests.py build -L selftest     # only a label
scripts/run-tests.py build --failed        # only what did not pass last time
```

`build/test-report/report.txt` holds the machine, the versions and the build, the counts, and for
each failure its kind, the lines that name what failed and the last 25 lines of its output; the
skipped tests are listed with their reason. `logs/<test>.log` beside it holds the whole output of
each test that did not pass, `report.json` the same for a program. When a test fails, `report.txt`
is the file to send.

| Kind | Means |
|---|---|
| `check failed` | the test ran and one of its own checks said FAIL |
| `exception: <Type>` | a Python test stopped with a traceback |
| `missing package: <name>` | an import failed |
| `timeout` | the test took longer than `--timeout` (1500 s) |
| `crash (<signal>)` | the program was killed (SEGFAULT, abort) |
| `sanitizer: <kind>` | AddressSanitizer or ThreadSanitizer reported |
| `assertion` | a C++ assertion or an uncaught C++ exception |
| `not built` | the test is registered but its program is not in the build: `cmake --build build --parallel` first |
| `failed` | anything else; see the lines below it |

Without a display the Qt tests run with `QT_QPA_PLATFORM=offscreen`.

`ctest` options worth knowing:

| Option | Does |
|---|---|
| `-N` | list the registered tests without running them |
| `-R <regex>` | run only tests whose name matches |
| `-E <regex>` | skip tests whose name matches |
| `-j <n>` | run tests in parallel |
| `--rerun-failed` | run only what failed last time |
| `-V` | show each test's output even when it passes |

## Running one part

Test names start with their subproject, so `-R` selects a part:

| Prefix | Subproject | Needs |
|---|---|---|
| `core_test_`, `custody_conformance_` | libneurosuite-core | C++ compiler; Python 3 and bash for the custody runners |
| `core_shared_contract` | libneurosuite-core ↔ fiber-kit, neurobox | Python 3; `-DNS_FIBER_KIT_ROOT=/path/to/fiber-kit` / `-DNS_NEUROBOX_ROOT=/path/to/neurobox` for the comparisons |
| `ndm_test_` | ndmanager-plugins scripts | Python 3 (numpy, PyYAML), bash; a few use the built plugin binaries |
| `kk_test_` | kiloklustakwik | C++ compiler, OpenMP (GPU backends optional) |
| `klustersshared_` | libklustersshared | Qt 6, yaml-cpp |
| `klusters_test_` | klusters | Qt 6 |
| `neuroscope_spectral_render_test` | neuroscope | Qt 6 (the spectral DSP itself is `core_test_spectral`) |
| `build_invariants` | the build system | CMake only |

```sh
ctest --test-dir build -R '^core_test_|custody_conformance' --output-on-failure
ctest --test-dir build -R klustersshared_sessiontemplate --output-on-failure
```

### Without Qt (a fast loop)

The core library, kiloklustakwik, ndmanager-plugins and the build-system checks
configure without Qt or a GPU toolkit. That covers about 55 tests:

```sh
cmake -B build-tests -S . -DNS_BUILD_TESTS=ON \
      -DUSE_CUDA=OFF -DUSE_HIP=OFF -DUSE_SYCL=OFF \
      -DNS_SKIP_KLUSTERS=ON -DNS_SKIP_NEUROSCOPE=ON -DNS_SKIP_NDMANAGER=ON \
      -DNS_SKIP_LIBKLUSTERSSHARED=ON \
      -DNS_FIBER_KIT_ROOT=/path/to/fiber-kit \
      -DNS_NEUROBOX_ROOT=/path/to/neurobox   # both optional: core_shared_contract
cmake --build build-tests --parallel
ctest --test-dir build-tests --output-on-failure
```

Add `-DNS_SKIP_NDMANAGER_PLUGINS=ON` to leave the plugins out (37 tests, a
quicker build).

The same `-DNS_BUILD_TESTS=ON` works for a standalone subproject configure
(for example `cmake -B build -S src/kiloklustakwik -DNS_BUILD_TESTS=ON`, or
`-S src/libneurosuite-core`).

To check the build system alone, with no configure at all:

```sh
cmake -DREPO=. -P tests/cmake_invariants.cmake
```

`scripts/lint.sh` runs that check together with `bash -n` on every shell
script and ruff (defect rules only: E9, F63, F7, F82) on every Python file. It
takes seconds and needs no build. CI runs it as the `lint` job.

## Script tests and the fiber-kit contract

**ndmanager-plugins scripts** (`src/ndmanager-plugins/test/test_*.py`,
`test_*.sh`) are registered one by one as `ndm_test_<name>`. Each one exits
non-zero on failure and prints `SKIPPED` when something it needs is missing;
ctest then reports it as skipped, not passed. Under ctest, the tests that
cross-check a C++ binary (`subset_pca`, `plx2dat`, `adapt_format`,
`extract_alignment`) are given this build's binaries. Run one standalone with
`python3` or `bash`; set the binary's variable (`PROCESS_PCA_BIN`,
`PROCESS_PLXCONVERT_BIN`, `PROCESS_REASSIGNSPIKES_BIN`, and for
`extract_alignment` `PROCESS_EXTRACTSPIKES_BIN`,
`PROCESS_EXTRACTSPIKES_SDIFF_BIN`, `PROCESS_EXTRACTSPIKES_STDERIV_BIN`) to
include its cross-check.

**Shared contract with fiber-kit.** The vector tables in
`src/libneurosuite-core/test/*.tsv` must be byte-identical to fiber-kit's
`test/` copies, and `contract.yaml` at the repository root records their
hashes along with the plugin protocol, the session schema and the format
versions. `core_shared_contract` always checks the tables against those
hashes. With `-DNS_FIBER_KIT_ROOT` set it also compares the tables and the two
`contract.yaml` files with fiber-kit's. neurobox keeps four of the tables
(custody, databank, lineage, PCAE methods) and the reference files it reads
in `tests/contract/` and its own
`contract.yaml`; with `-DNS_NEUROBOX_ROOT` set those are compared too.
Standalone:

```sh
FK_ROOT=/path/to/fiber-kit NB_ROOT=/path/to/neurobox \
    python3 src/libneurosuite-core/test/test_shared_contract.py
```

A file missing on either side fails. `core_test_contract` checks
`contract.yaml` against the code. Changing either is a recipe in
[RECIPES.md](../doc/dev/RECIPES.md) §2.1 and §2.5.

## Build-system invariants

`build_invariants` is a static `cmake -P` check that needs no compiler. It
asserts the following:

1. `-march=native` is a global opt-out through `NS_NATIVE_ARCH`.
2. The `ns_native_arch` shim is gone.
3. The shared `cmake/GpuBackends.cmake` is present and complete.
4. The optional converters skip gracefully when their dependency is missing.
5. No target hardcodes `-march=native`.
6. `cmake_minimum_required` is `3.22...3.31` at every root.
7. nphys-data is `LANGUAGES NONE`.
8. The tree is on one C++ standard: `CMAKE_CXX_STANDARD 20` at every root, and
   no other `cxx_std_NN` is requested. The exemptions are `process_smrconvert`
   (an external package) and the vendored libsamplerate.
9. Every subproject keeps its tests in `test/`, and no C/C++ source sits at a
   subproject root.
10. On Windows, a 32-bit configure stops right after `project()`, before Qt is
    looked up, with a message naming the compiler and the cache to delete.
11. KiloKlustaKwik builds on Windows: GCC-style flags only for a GCC-style
    driver, no ocloc AOT branch, the canonical-name copies keep `.exe`, SYCL
    takes `icx`, POSIX-only headers only in `kk_platform`, and the Windows CI,
    presets and install include it.
12. Every plugin SYCL backend has a host-stand-in twin and its test.
13. No `stderr` / `stdout` in an OpenMP data-sharing clause (MSVC rejects it).
14. No KiloKlustaKwik C file declares a global `extern` itself; a global shared
    with C++ is declared in a header inside `extern "C"` (MSVC mangles C++
    globals, so the C file would not link).

When a convention in [STANDARDIZATION.md](../doc/dev/STANDARDIZATION.md) can be
checked by reading files, add the check here, so the convention is enforced
rather than only documented.

## Metal kernels (macOS)

`metal_kernels_compile` is built only on macOS with the Metal backend
(`Neurosuite::metal`). It embeds every `*.metal` under `src/`, compiles each
one as the programs do at run time (fast math off), and builds a pipeline
for every kernel function. It fails on any kernel Apple's compiler refuses,
not only on the kernels of the programs the numerical tests exercise. It
prints SKIPPED without a Metal device. A new `.metal` file is picked up at
the next configure.

On Linux, `scripts/lint.sh` checks the kernel signature rules that only
Apple's compiler enforces (`scripts/msl_lint.py`).

## Adding a test

| Where | How |
|---|---|
| libneurosuite-core | [CORE_API.md](../src/libneurosuite-core/docs/CORE_API.md), "Adding a test" |
| libklustersshared | [LIBRARY.md](../src/libklustersshared/docs/LIBRARY.md) §8 |
| ndmanager-plugins scripts | drop a `test_<what>.py` or `.sh` into `src/ndmanager-plugins/test/`; it is registered as `ndm_test_<what>` on the next configure. If it runs a plugin binary, map it in that directory's `CMakeLists.txt` |
| a row of a shared vector table | [RECIPES.md](../doc/dev/RECIPES.md) §2.1 |
| any other subproject | add the executable and an `add_test` in `<sub>/test/CMakeLists.txt`, inside `if(NS_BUILD_TESTS)`; name it `<sub>_test_<what>` |

Each test is a program with its own `main()`. It prints the checks that fail
and returns non-zero on failure.

## Known quarantine

`kk_test_per_channel_split` is registered but `DISABLED`. It fails 1 of 30
assertions ("disabling phase keeps amp-only split working"). This is a
pre-existing issue that appeared when the suite was wired up, not a
regression. Once the phase-disable path or the test's expectation is fixed,
re-enable the test by dropping the `DISABLED` property in
`src/kiloklustakwik/test/CMakeLists.txt`.
