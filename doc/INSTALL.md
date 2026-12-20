# Installing neurosuite-3

neurosuite-3 is built and installed as **one project**: a single CMake build
produces Klusters, NeuroScope, NDManager, the ndmanager-plugins programs and
`ndm_*` pipeline steps, KiloKlustaKwik, and the libraries they share. There is
no separate build per program. This page is the installation guide for every
platform; [BUILD.md](BUILD.md) has the build options, GPU backends and
developer details.

| Platform | Status |
|---|---|
| **Linux** (Ubuntu 24.04 / Debian 12 and newer) | Reference platform. CI builds and tests Ubuntu 24.04, 25.10, 26.04 and 26.10. |
| **Windows 10 / 11** | Klusters, NeuroScope, NDManager and the processing programs build natively with Visual Studio 2022 (or Intel `icx` for the Intel GPU). The `ndm_*` steps run through Git Bash. KiloKlustaKwik builds too (CPU with MSVC, Intel GPU with `icx`), new in 2026-12; WSL2 remains an alternative (below). |
| **macOS** (Homebrew) | Built in CI on macOS 15 (Apple silicon); its tests are not yet required to pass, and the `ndm_*` steps need bash 4 (below). |

GPU acceleration (CUDA, ROCm, Intel SYCL) is optional; a CPU build always
works. See [gpu/README.md](gpu/README.md).

---

## Before you build: leave conda and other environments

Configure and build from a shell with **no conda environment and no other
virtual environment active**: conda (also its `base` environment, which many
installs activate in every new shell), mamba / micromamba, a Python `venv`,
Spack, Nix or an environment module that puts its own libraries first.

```bash
conda deactivate          # repeat until the prompt no longer shows "(base)" or an environment name
echo "$CONDA_PREFIX"      # must print an empty line
```

Such an environment brings its own copies of Qt, yaml-cpp, OpenMP and other
libraries. CMake finds those instead of the system packages and writes the
environment's library directory (for example `~/anaconda3/lib`) into the
programs. The configure step then prints `Cannot generate a safe runtime search
path for target …`, and the installed programs can load the wrong Qt or OpenMP
when they start, or stop working once the environment changes.

- If the environment cannot be left, tell CMake to ignore it:
  `-DCMAKE_IGNORE_PREFIX_PATH="$HOME/anaconda3"` (the directory `conda info --base` prints).
- A build directory configured inside an environment keeps the paths it found.
  Configure into a new, empty build directory afterwards; configuring again
  over the old one is not enough.
- Windows: use the Visual Studio (or oneAPI) prompt named below, not an
  "Anaconda Prompt", and not a prompt in which `conda activate` has run.
- Check: `ldd build/src/ndmanager/src/ndmanager | grep -i -e conda -e venv`
  prints nothing for a clean build (macOS: `otool -L` in place of `ldd`).

The Python packages some `ndm_*` steps need at run time are a separate matter
and may live in an environment; this section is about the build only.

---

## Linux

```bash
conda deactivate 2>/dev/null   # no conda or other environment during the build (see above)
sudo apt install cmake ninja-build
git clone --recurse-submodules https://github.com/Gravios/neurosuite-3.git
cd neurosuite-3
cmake -B build -G Ninja -DCMAKE_INSTALL_PREFIX="$HOME/.local" -DNS_INSTALL_DEPS=ON
cmake --build build
cmake --install build
```

Ninja runs only as many compile and link jobs at once as the installed memory
holds (one Klusters source file needs up to about 1 GiB with LTO; see
[BUILD.md §3](BUILD.md#3-build-options), `NS_JOB_POOLS`). With the default
Makefile generator give a job count instead, `cmake --build build -j 4`:
`--parallel` without a number becomes `make -j` with no limit, which can use
up the memory until the desktop and ssh stop responding.

`-DNS_INSTALL_DEPS=ON` installs the required packages with `apt` (it asks for
your password through `sudo`); leave it out if you install them yourself. The
package list is in `CMakeLists.txt` and in [BUILD.md §1](BUILD.md#1-toolchain).

### The Python packages the steps need

Many `ndm_*` steps are written in Python or call a Python program (the filter
after an extraction, the drift and geometry steps, `ndm_start` itself). They
need **NumPy, PyYAML and SciPy** when they run; the build does not.

- `-DNS_INSTALL_DEPS=ON` installs them (`python3-numpy python3-yaml
  python3-scipy`). By hand: `sudo apt install python3-numpy python3-yaml
  python3-scipy`, or `python3 -m pip install numpy pyyaml scipy` elsewhere.
- The configure step looks for them with the `python3` on `PATH` and warns
  when one is missing; it does not fail, since they may be in an environment
  that is active when the steps run.
- A step that needs a missing package stops at its start and says which, and
  `ndm_start` says so at the top of a run.
- **A run started from ndmanager (Run Pipeline) has ndmanager's environment.**
  When the packages are in a conda or venv environment, start ndmanager from a
  shell in which that environment is active; started from the desktop menu it
  finds the system `python3`.

### One conda environment for the steps and fiber-kit

neurosuite-3's Python steps and [fiber-kit](https://github.com/Gravios/fiber-kit)
run in one environment. Their requirements do not conflict: the steps pin no
versions, and what they need is in fiber-kit's list.

| | Python | Packages |
|---|---|---|
| the `ndm_*` steps | 3.10 or newer (tested on 3.12 and 3.13) | NumPy, PyYAML, SciPy; scikit-learn for `ndm_autoklusta`; `ruamel.yaml` for `ndm_edf2lfp` and `ndm_plx2dat` |
| fiber-kit | 3.9 or newer | NumPy >= 1.21, SciPy >= 1.7, scikit-learn >= 1.0, PyYAML >= 5.3, and its own (PySide6, diptest, ...): `pip` installs them |

```bash
conda create -n ns3 python=3.13 numpy scipy pyyaml scikit-learn
conda activate ns3
pip install git+https://github.com/Gravios/fiber-kit.git   # or: pip install .   in a fiber-kit checkout
python3 -c "import numpy, yaml, scipy, fiber_kit"     # prints nothing when all is there
```

Then, every time:

- **Start ndmanager from a shell in which the environment is active**
  (`conda activate ns3`, then `ndmanager`). Run Pipeline gives the steps
  ndmanager's environment; started from the desktop menu, ndmanager finds the
  system `python3`, without the packages. For a menu entry, the command
  `conda run --no-capture-output -n ns3 ndmanager` starts it inside the environment
  (without `--no-capture-output`, conda holds back what ndmanager prints until it ends).
- **Build neurosuite-3 with the environment not active**
  ([above](#before-you-build-leave-conda-and-other-environments)): the
  environment is for running the steps, not for compiling.

`pip` may end with "dependency conflicts" that name packages neither project
uses (one already in the environment that misses a requirement of its own).
That is about that package: fiber-kit is installed when the line before says
`Successfully installed ... fiber-kit`.

Without conda the two need not share anything: `ndm_fiber-kit` always runs
with the Python fiber-kit was installed into, and the other steps with the
`python3` on `PATH`. So the system packages above for the steps, and fiber-kit
in an environment of its own (`pipx install git+https://github.com/Gravios/fiber-kit.git`, or a venv whose
`ndm_fiber-kit` is linked into `/usr/local/bin`), work as well.

The programs land in `~/.local/bin`, which Ubuntu puts on `PATH` for new
logins. Check:

```bash
klusters &          # the GUIs: klusters, neuroscope, ndmanager
command -v ndm_hipass   # the pipeline steps are on PATH too
```

For a system-wide install use `-DCMAKE_INSTALL_PREFIX=/usr/local` and
`sudo cmake --install build`.

### Wayland, and the programs over ssh

Klusters, NeuroScope and NDManager run natively on a Wayland desktop when Qt's
Wayland platform plugin is installed (`qt6-wayland`; `-DNS_INSTALL_DEPS=ON`
installs it). Without it they run through XWayland, which works too. They draw
with Qt's 2D painter, not OpenGL. Under Wayland the desktop places windows, so
a window's saved size is restored but not its position.

From another machine, three ways (none is covered by the automated tests):

- **waypipe** (both machines on Wayland): install `waypipe` on both, then
  `waypipe ssh user@host klusters`. It forwards the program's window over ssh;
  on a slow link compress it, `waypipe -c lz4 ssh …` (or `-c zstd`). The remote
  machine needs `qt6-wayland`.
- **X11 forwarding** (works from any X11 or Wayland desktop): `ssh -X user@host`,
  then `QT_QPA_PLATFORM=xcb klusters`. On a Wayland desktop the window is shown
  through XWayland.
- **A remote desktop** (ThinLinc, X2Go, VNC): the programs run in the remote
  session as on a local one.

---

## Windows

Everything below runs in **cmd** (Command Prompt). PowerShell works too for
the commands that do not start with `cmake --preset`; see the notes.

### 1. Get the source

Install Git if you do not have it (`winget install --id Git.Git -e`), then:

```bat
cd /d C:\src
git clone --recurse-submodules https://github.com/Gravios/neurosuite-3.git
cd neurosuite-3
```

### 2. Install the dependencies

```bat
scripts\install-deps-windows.bat
```

The script installs whatever is missing and skips what is already there, so it
can be run again at any time:

- Git and the **Visual Studio 2022 Build Tools** with the C++ workload
  (compiler, Windows SDK, CMake, Ninja), through `winget`; installing Visual
  Studio shows a UAC prompt;
- **Python 3**, only if Qt has to be downloaded;
- **vcpkg** in `C:\vcpkg` with yaml-cpp, GSL and libsamplerate (the
  vcpkg bundled with Visual Studio cannot install these and is passed over);
- **Qt 6.8.3** for MSVC in `C:\Qt`, through aqtinstall (no Qt account);
- a `CMakeUserPresets.json` with the presets `windows` and `windows-sycl`.

Options: `-DryRun` (show the steps, change nothing), `-WithHdf5`
(`process_aomconvert`), `-WithFfmpeg` (`process_extractleds`; a long build),
`-WithPythonPackages` (PyYAML, NumPy, SciPy for the Python steps),
`-QtVersion`, `-QtRoot`, `-VcpkgRoot`, `-Force` (rewrite the presets).

### 3. Build and install

Open a **new** "x64 Native Tools Command Prompt for VS 2022" (Start menu), so a
freshly installed Visual Studio is found, and in the repository. It must be the
**x64** prompt: a plain cmd window or the "Developer Command Prompt" sets up the
32-bit compiler, which cannot use the 64-bit Qt (the configure stops and says so).
If you ever configured from another prompt, delete `build\` first: its cache keeps
the compiler it found.

```bat
cmake --preset windows
cmake --build --preset windows
cmake --install build
```

The install goes to `C:\ns3`. It copies the Qt and vcpkg DLLs next to the
programs and adds `C:\ns3\bin` to **your user PATH**, so every prompt opened
afterwards finds them. The prompt the install ran in keeps its old PATH.

### 4. Run

In a new cmd or PowerShell window:

```bat
klusters
neuroscope
ndmanager
ndm_hipass yoursession
```

The `ndm_*` steps are bash scripts. Each has a `.bat` launcher beside it that
runs it with **Git Bash** (from Git for Windows) and gives it a `python3`, so
they start from cmd and PowerShell like any program. The processing programs
(`process_butterworth`, `process_pca`, ...) are native Windows programs.

### Intel GPU (SYCL)

With the Intel oneAPI Base Toolkit installed, use the **Intel oneAPI command
prompt for Intel 64 for Visual Studio 2022** instead, and the `windows-sycl`
preset:

```bat
cmake --preset windows-sycl
cmake --build --preset windows-sycl
cmake --install build-sycl
```

It installs to `C:\ns3-sycl`, with the oneAPI runtime and SYCL adapters, and
moves the PATH entry from `C:\ns3\bin` to `C:\ns3-sycl\bin`. In
Klusters the grouping assistant then runs on the GPU; realignment's
cross-correlation does with `set KLUSTERS_USE_SYCL=1`. The processing programs
with a SYCL path (`process_butterworth`, ...; [doc/gpu](gpu/README.md)) use the
GPU too, and `-v` says which path they took.

### KiloKlustaKwik and the full pipeline: WSL2

KiloKlustaKwik (`ndm_klustakwik`) is part of the Windows build: the `windows`
preset installs `KiloKlustaKwik.exe` (the CPU build), and the `windows-sycl`
preset `KiloKlustaKwik_sycl.exe` as well, installed again as
`KiloKlustaKwik.exe` (the CEM steps on the Intel GPU; `KiloKlustaKwik_cpu.exe`
beside it stays on the CPU). `KlustaKwikRefine` runs through Git Bash like the
`ndm_*` steps. The Windows port is new (2026-12) and has had less use than the
Linux build; if it misbehaves, the whole pipeline also runs under WSL2: install
it and follow the [Linux](#linux) steps inside it; your Windows files are under
`/mnt/c/...`:

```bat
wsl --install -d Ubuntu-24.04
```

The Windows Klusters and NeuroScope open the sessions WSL2 produces.

### Updating, uninstalling

- **Update:** `git pull` and `git submodule update --init`, then
  `cmake --build --preset windows` and `cmake --install build`.
- **Uninstall:** run
  `powershell -ExecutionPolicy Bypass -File scripts\windows-path.ps1 -Remove`
  to take `C:\ns3\bin` off your PATH, then delete `C:\ns3`.

### When something goes wrong

| Symptom | Cause and fix |
|---|---|
| `'klusters' is not recognized` | The prompt is older than the install: open a new one. `scripts\windows-path.ps1 -Show` (run with `powershell -ExecutionPolicy Bypass -File`) says what was added. |
| Windows asks which app should open `ndm_hipass` | The `.bat` launchers are missing: rebuild and install with a current checkout. |
| `ndm: Git Bash not found` | Install Git for Windows, or `setx NS_BASH "C:\path\to\Git\bin\bash.exe"` and open a new prompt. |
| `Access is denied.` right after the command | A stray `>` in front of the command (cmd redirects into the `cmake` folder): remove it. |
| A program starts from the build folder but reports missing Qt DLLs | Run it from `C:\ns3\bin` (the install), not from `build`. |
| `dumpbin not on PATH` warning during the install | Run `cmake --install` from the Visual Studio (or oneAPI) prompt. |
| `Could not locate a manifest (vcpkg.json)` | An old install script met Visual Studio's own vcpkg: update the checkout, or pass `-VcpkgRoot C:\vcpkg`. |
| `icx` / `sycl-ls` not recognized | Use the oneAPI command prompt. |
| `Cannot generate a safe runtime search path for target …` during configure, a path under `anaconda3`, `miniconda3` or a `venv` in the list | The build was configured inside conda or another environment: leave it and configure into a new build directory ([above](#before-you-build-leave-conda-and-other-environments)). |

Further detail: [BUILD.md](BUILD.md) (options, presets, `-DNS_INSTALL_DEPS=ON`
on Windows) and the [ndmanager-plugins Windows notes](ndmanager-plugins/install/windows.md).

---

## macOS

With [Homebrew](https://brew.sh) installed:

```bash
conda deactivate 2>/dev/null   # no conda or other environment during the build (see above)
brew install cmake ninja
git clone --recurse-submodules https://github.com/Gravios/neurosuite-3.git
cd neurosuite-3
cmake -B build -G Ninja -DCMAKE_INSTALL_PREFIX="$HOME/.local" -DNS_INSTALL_DEPS=ON
cmake --build build
cmake --install build
```

`-DNS_INSTALL_DEPS=ON` runs `brew install` for CMake, Ninja, Qt 6, yaml-cpp,
GSL, libomp, FFmpeg and libsamplerate, and points CMake at Homebrew's Qt.
Apple's compiler has no OpenMP of its own; if the configure output says
OpenMP was not found, add
`-DCMAKE_PREFIX_PATH="$(brew --prefix libomp)"` for the multithreaded build.

There is no CUDA, HIP or SYCL on a Mac. A Metal (Apple GPU) backend
(`doc/design/metal-backend.md`, Apple silicon, macOS 14 or newer) covers the
Butterworth and median high-pass filters, the noise thresholds and the
channel grouping (`process_butterworth`, `process_medianfilter`,
`process_medianthreshold`, `process_spikegrouper`), Klusters' realignment
and Grouping Assistant (FP32 option), and KiloKlustaKwik's CEM steps (the
`KiloKlustaKwik` binary; `KiloKlustaKwik_cpu` beside it stays on the CPU).
The kernels are compiled when a program first uses the GPU, so no Xcode is
needed; without a Metal device, or with `NS_DISABLE_METAL=1` in the
environment, every program takes its CPU path. `ctest -R metal` runs the
Metal tests, including `metal_kernels_compile`, which compiles every kernel
on the device. To compare the GPU with the CPU on your own recording, run
`scripts/metal_validate.sh SESSION NCHANNELS SAMPLERATE [--kk GROUP]` (see
its header); please report what it prints. The configure step downloads
Apple's metal-cpp headers from GitHub; for an offline build, point
`-DNS_METAL_CPP_DIR=` at a copy, or turn it off with `-DUSE_METAL=OFF`. Apple's Accelerate
framework, part of macOS, is used instead where it applies: NeuroScope's
spectrogram FFT runs on vDSP (unless FFTW is installed, `brew install fftw`;
then `NS_SPECTRAL_FFT=vdsp` selects vDSP), and `process_extractemg` has a
`--backend accelerate` kernel. `-DNS_USE_ACCELERATE=OFF` leaves both out.

The `ndm_*` steps need bash 4 or newer and macOS ships bash 3.2 as
`/bin/bash`: `brew install bash`. The scripts start with `#!/usr/bin/env bash`,
so they use the first bash on `PATH`; Homebrew's shell setup
(`eval "$(brew shellenv)"`) puts its `bin` before `/bin`. Started with bash
3.2, a step stops at once and says so. CI builds this configuration on macOS 15 (Apple silicon) (the
macOS badge in the README); its tests are not yet required to pass, so report
what fails.

---

## cli-lexicon, a submodule

[cli-lexicon](https://github.com/Gravios/cli-lexicon) is the command-line vocabulary `ndm` shares
with fiber-kit, FreeDLC, mufasa and ns3-sort-bench, and its checker. neurosuite-3 keeps it as a git
submodule in `external/cli-lexicon`: `src/ndmanager-plugins/test/test_cli_lexicon.py` checks `ndm`
(described in `cli-lexicon.toml`) against it. Nothing is built from it, and the programs run without
it.

**A new clone:** the address is needed (`git clone --recurse-submodules` alone only prints git's usage):

```bash
git clone --recurse-submodules https://github.com/Gravios/neurosuite-3.git
```

**A clone you already have** (made without `--recurse-submodules`, or from before the submodule), in
its folder:

```bash
git pull
git submodule update --init external/cli-lexicon
git config submodule.recurse true    # once: later pulls and checkouts keep the submodule in step
```

**Update** it to cli-lexicon's newest `main`:

```bash
git submodule update --remote external/cli-lexicon
python3 src/ndmanager-plugins/test/test_cli_lexicon.py   # ndm still keeps the lexicon
git add external/cli-lexicon
git commit -m "cli-lexicon <version>"
```

fiber-kit pins the same cli-lexicon in its `pyproject.toml`; keep the two at one commit when both
are updated. cli-lexicon itself is changed in its own repository, not in `external/cli-lexicon`.

## Installing one program only

Turn the others off at configure time, for example Klusters alone:

```bash
cmake -B build -DNS_SKIP_NEUROSCOPE=ON -DNS_SKIP_NDMANAGER=ON \
      -DNS_SKIP_NDMANAGER_PLUGINS=ON -DNS_SKIP_KILOKLUSTAKWIK=ON
```

The shared libraries a program needs are always built with it. The plugins
also configure on their own (`cmake -S src/ndmanager-plugins`); see
[BUILD.md §5](BUILD.md#5-the-build-graph-and-skip-flags).

---

## Where the programs keep their settings

Klusters, NeuroScope and NDManager keep their preferences, and the theme they
share, under one folder, `neurosuite-3`:

| | Linux | macOS | Windows |
|---|---|---|---|
| Preferences | `~/.config/neurosuite-3/<program>.conf` | `~/Library/Preferences/com.neurosuite-3.<program>.plist` | registry `HKEY_CURRENT_USER\Software\neurosuite-3\<program>` |
| Theme | `~/.config/neurosuite-3/appearance.conf` | `com.neurosuite-3.appearance.plist` | `…\neurosuite-3\appearance` |
| Data (NDManager's session templates, Klusters' plugin descriptions) | `~/.local/share/neurosuite-3/<program>/` | `~/Library/Application Support/neurosuite-3/<program>/` | `%APPDATA%\neurosuite-3\<program>\` |

Before 2026-10-29 they used `~/.config/sourceforge/<program>.conf`,
`~/.config/neurosuite/appearance.conf` and `~/.local/share/sourceforge/<program>/`
(and the matching macOS and Windows places). The first start of a newer
program copies what it finds there, as long as it has no settings of its own
yet, and says so on the terminal. The old files are left in place; delete them
once you no longer run an older build. To start a program from its defaults,
delete its file in `neurosuite-3` and the old one: while the new file is
missing, the next start copies the old one again.
