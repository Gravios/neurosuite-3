# GPU Compute — Installation Guide

Several neurosuite-3 components optionally use GPU acceleration:

| Component | GPU path | What is accelerated |
|---|---|---|
| `kiloklustakwik` | CUDA / HIP / SYCL · Metal (macOS: CEM steps, xcorr) | CEM E-step distance computations + waveform cross-correlation (xcorr); the fiber stage's mean shift and assignment (CUDA / HIP) |
| `klusters` | CUDA / HIP / SYCL · Metal (macOS: realignment xcorr, FP32 error matrix) | Grouping Assistant posterior probability matrix + interactive spike realignment (xcorr); the realignment's PCA refine and the core cut's ordering loop (CUDA / HIP / SYCL; the core cut on SYCL needs a GPU with double precision) |
| `process_butterworth` | CUDA / HIP / SYCL · Metal (macOS, single precision) | Butterworth filtering (double on SYCL needs a GPU with double precision) |
| `process_medianfilter` | CUDA / HIP / SYCL · Metal (macOS) | Median-subtraction high-pass filter |
| `process_medianthreshold` | CUDA / HIP / SYCL · Metal (macOS) | Per-channel noise threshold estimation |
| `process_spikegrouper` | CUDA / HIP / OpenMP · Metal and SYCL (noise medians + coincidence counts) | Coincidence matrix construction |
| `process_decomposecollisions` | CUDA · SYCL (the screening) | Collision decomposition fit (opt-in with `--gpu true`) |
| `process_extractemg` | CUDA / HIP / SYCL | EMG extraction (SYCL not on Windows) |
| `libneurosuite-core` spectral (NeuroScope spectrogram) | CUDA (cuFFT) / HIP (hipFFT) | FFTs |

The waveform realignment cross-correlation kernel (`realign_xcorr`) is compiled into both
`kiloklustakwik` and `klusters` — it is not a separate binary.

**Timing.** The processing programs with a GPU path end with one line on
standard error giving their run time by stage and the path they ran on, e.g.
`process_medianfilter: time 41.2 s (path: SYCL GPU): read 6.10 s, filter on SYCL GPU 30.4 s, write 4.70 s`
(`process_medianthreshold` with `-v` only); run once as is and once with the
force-CPU option (`-c`, `--cpu` for `process_spikegrouper`, `--gpu 0` for
`process_decomposecollisions`) to compare. A stage "on … GPU" includes its copies
to and from the device. `ndm_start` logs each step's duration.

**Checking a backend on your machine.** `ctest -R klusters_test_gpu_parity --output-on-failure`
runs Klusters' core-cut and PCA-refine kernels on the backend the dispatcher picks and
compares them with the CPU; without a usable GPU it says so and passes.

**Intel GPUs without double precision.** The Arc integrated GPUs of Meteor Lake (Core Ultra
100/200H, Xe-LPG) have no FP64. A SYCL kernel that needs it reports the device as unusable
and the CPU path runs (Klusters' core cut); the float kernels (PCA refine, realignment)
run there.

GPU backends are auto-detected by CMake at build time. `kiloklustakwik` and `process_extractemg` compile one GPU backend per build, chosen in the order CUDA > HIP > SYCL. If none is found the build falls back to an OpenMP CPU path automatically — you do not need to set any flag to get a working build. Pass `-DUSE_CUDA=OFF -DUSE_HIP=OFF -DUSE_SYCL=OFF` to force a CPU-only build explicitly.

---

## NVIDIA CUDA

Supported by kiloklustakwik, klusters, process\_butterworth, process\_medianfilter, process\_medianthreshold, process\_spikegrouper, process\_decomposecollisions, process\_extractemg and the libneurosuite-core spectral library (cuFFT).

### Driver and toolkit versions

| GPU generation | Architecture | `sm_` target | Minimum CUDA | Minimum driver |
|---|---|---|---|---|
| RTX 30xx | Ampere | sm\_86 | 11.1 | 455 |
| RTX 40xx | Ada Lovelace | sm\_89 | 11.8 | 520 |
| RTX 50xx (Blackwell) | Blackwell | sm\_120 | **12.8** | **570** |
| A100 / H100 | Ampere / Hopper | sm\_80 / sm\_90 | 11.0 | 450 |

Ubuntu 24.04's packaged `cuda-toolkit` is version 12.0 and **does not support sm\_120**. Install CUDA 12.8+ directly from NVIDIA's repository.

### Ubuntu 24.04 — CUDA 12.8 (NVIDIA repository)

```bash
# 1. Add NVIDIA's keyring and repository
wget https://developer.download.nvidia.com/compute/cuda/repos/ubuntu2404/x86_64/cuda-keyring_1.1-1_all.deb
sudo dpkg -i cuda-keyring_1.1-1_all.deb
sudo apt-get update

# 2. Install toolkit and open-kernel driver
#    nvidia-open is required for RTX 5000 series (Blackwell)
sudo apt-get install -y cuda-toolkit-12-8 nvidia-open

# 3. Add nvcc to PATH (add to ~/.bashrc for persistence)
export PATH="/usr/local/cuda-12.8/bin:$PATH"
export LD_LIBRARY_PATH="/usr/local/cuda-12.8/lib64:${LD_LIBRARY_PATH:-}"

# 4. Verify
nvcc --version
nvidia-smi
```

### Ubuntu 26.04

Ubuntu 26.04 has GCC 15.2, glibc 2.43 and CMake 4.2. Which CUDA toolkit works
depends on where it comes from (checked on 2026-10-28 in an Ubuntu 26.04
system, compiling and device-linking Klusters' CUDA files):

| Toolkit | Result |
|---|---|
| Ubuntu's `nvidia-cuda-toolkit` (CUDA 12.4) | Compiles for sm\_75, sm\_86 and sm\_89 (`nvcc --list-gpu-arch` goes up to sm\_90). Its `nvcc` calls `g++-13` through its own wrapper, installed with it, so GCC 15 is not involved. No sm\_100 / sm\_120, so **not for RTX 50xx** (Blackwell); RTX 30xx (sm\_86) and 40xx (sm\_89) are covered. |
| NVIDIA CUDA 13.0 | Fails on any `.cu` file, even a one-line kernel: `exception specification is incompatible with that of previous function "rsqrt"` from glibc 2.43's `mathcalls.h`. |
| NVIDIA CUDA 13.4 | Works with GCC 15.2, all architectures sm\_75 to sm\_120. |

A toolkit left over from Ubuntu 24.04 (for example `/usr/local/cuda-12.8`
from NVIDIA's `ubuntu2404` repository) was not tested here; if its `.cu`
files fail to compile after the upgrade, install a current toolkit from NVIDIA
or use Ubuntu's package.

When `nvidia-smi` sees the GPU, configure builds for that GPU only
(`CUDA architectures = native`); an RTX 3060 gives sm\_86. With no GPU
visible (driver not loaded yet after the upgrade, or headless), configure
uses the fallback list minus what the installed `nvcc` cannot compile, and
says which it left out.

If the machine **stops responding during the build** (desktop, ThinLinc
and ssh hang, often right after `Building CUDA object …`), it ran out of
memory from too many parallel jobs, not because of CUDA: see
[BUILD.md §2](../BUILD.md#2-configure-build-install) and build with
`-G Ninja`.

### Secure Boot and kernel module signing (Ubuntu 24.04)

If Secure Boot is enabled, the NVIDIA open kernel module must be signed with a Machine Owner Key (MOK):

```bash
# Generate a MOK key pair (run once)
sudo mkdir -p /var/lib/shim-signed/mok
sudo openssl req -new -x509 -newkey rsa:2048 -keyout /var/lib/shim-signed/mok/MOK.key \
    -out /var/lib/shim-signed/mok/MOK.crt -days 36500 -subj "/CN=NVIDIA MOK/" -nodes
sudo openssl x509 -in /var/lib/shim-signed/mok/MOK.crt \
    -out /var/lib/shim-signed/mok/MOK.der -outform DER

# Enrol the key (requires reboot and BIOS/UEFI confirmation)
sudo mokutil --import /var/lib/shim-signed/mok/MOK.der

# Reboot, confirm MOK enrolment in the UEFI blue screen, then sign the module
sudo /usr/src/linux-headers-$(uname -r)/scripts/sign-file sha256 \
    /var/lib/shim-signed/mok/MOK.key \
    /var/lib/shim-signed/mok/MOK.crt \
    $(modinfo -n nvidia)
sudo modprobe nvidia
```

### Windows

> **Status (2026-12):** the Windows presets and CI build with `USE_CUDA=OFF` and
> `USE_HIP=OFF`; the GPU paths in the documented Windows build are SYCL, through
> the `windows-sycl` preset ([INSTALL.md → Intel GPU (SYCL)](../INSTALL.md#intel-gpu-sycl)):
> Klusters and KiloKlustaKwik. CUDA and HIP on Windows are untested; for those,
> use WSL2.

Install the [CUDA Toolkit](https://developer.nvidia.com/cuda-downloads) 12.8 or later from NVIDIA's download page. Choose the local installer and add `C:\Program Files\NVIDIA GPU Computing Toolkit\CUDA\v12.8\bin` to `PATH`. Visual Studio 2022 integration is included automatically.

### macOS

NVIDIA dropped macOS support in macOS 10.14 (Mojave). CUDA is not available on macOS. All GPU-accelerated components build as CPU-only.

---

## AMD ROCm / HIP

Supported by kiloklustakwik, klusters and process\_extractemg.

### Ubuntu 22.04 / 24.04

```bash
# 1. Add AMD's ROCm repository
wget https://repo.radeon.com/amdgpu-install/6.2.2/ubuntu/noble/amdgpu-install_6.2.60202-1_all.deb
sudo dpkg -i amdgpu-install_6.2.60202-1_all.deb
sudo apt-get update

# 2. Install ROCm (HIP compiler + runtime)
sudo amdgpu-install --usecase=rocm,hip --no-32

# 3. Add your user to the render and video groups
sudo usermod -aG render,video $USER
newgrp render

# 4. Add ROCm to PATH
export PATH="/opt/rocm/bin:$PATH"
export LD_LIBRARY_PATH="/opt/rocm/lib:${LD_LIBRARY_PATH:-}"

# 5. Verify
hipcc --version
rocm-smi
```

Supported GPU families: RDNA2 (gfx1030), RDNA3 (gfx1100), CDNA2 (gfx90a), CDNA3 (gfx940/gfx942).
Every component compiles its HIP sources for the same list, `CMAKE_HIP_ARCHITECTURES`
(default `gfx1030;gfx1100;gfx90a;gfx908`): `-DCMAKE_HIP_ARCHITECTURES="gfx1100"` builds for
one card only, and faster.

**One kernel file for CUDA and HIP.** The plugins' filters and detectors
(`process_butterworth`, `process_medianfilter`, `process_medianthreshold`,
`process_spikegrouper`), KiloKlustaKwik's fiber stage (`fiber_gpu_cuda.cu`) and the
spectral engine (`spectralgpu.cu`, cuFFT; hipFFT through the shim's `<cufft.h>`, from
`libhipfft-dev` / ROCm's hipfft) have one kernel file, written for CUDA. A HIP build
compiles that same file as HIP (`ns_gpu_add_cuda_as_hip` in `cmake/GpuBackends.cmake`), with
the shim `libneurosuite-core/src/neurosuite/gpu/cuda_on_hip/` first on the include path: its
`<cuda_runtime.h>` names the HIP runtime calls by their CUDA names. The two backends cannot
drift; a change to a kernel is a change to both. Klusters' and KiloKlustaKwik's E-step kernels
keep HIP files of their own.

**How it is built.** The top-level configure enables CMake's HIP language once
(`ns_gpu_enable_hip`, `cmake/GpuBackends.cmake`), before the packages: the `.hip` sources
(and the HIP kernel files named `*_hip.cpp`) are compiled by ROCm's clang, everything else
by the C++ compiler, which also links, with the HIP runtime (`hip::host`). ROCm in
`/opt/rocm` is found by itself; elsewhere pass `-DROCM_PATH=<root>`. Ubuntu's own ROCm
packages work too:

```sh
sudo apt install hipcc libamdhip64-dev rocm-device-libs-17   # + librocblas-dev for process_extractemg
cmake -B build -DROCM_PATH=/usr -DCMAKE_HIP_COMPILER=/usr/lib/llvm-17/bin/clang++
```

### Windows

Install [ROCm for Windows](https://rocm.docs.amd.com/en/latest/deploy/windows/index.html) 6.x. At the time of writing, ROCm Windows support is in preview and primarily targets the Radeon RX 7000 series. Refer to AMD's current documentation for the latest supported GPU list.

---

## Intel SYCL / oneAPI (Intel Arc)

Supported by kiloklustakwik, klusters, process\_butterworth, process\_medianfilter, process\_medianthreshold, process\_spikegrouper, process\_decomposecollisions and process\_extractemg (Linux). Requires Intel oneAPI Base Toolkit ≥ 2023.1 and its compiler: `icpx` on Linux, `icx` on Windows.

**The plugins' SYCL backends** (`process_<x>_sycl.cpp`) are built when the C++
compiler is the oneAPI one (`ns_gpu_sycl_enabled`, `cmake/GpuBackends.cmake`):
only that file is compiled with `-fsycl` (`ns_gpu_add_sycl`; JIT, so the driver
compiles for the GPU found at run time), on Linux and Windows alike. With no
GPU, or for double precision on a GPU without it, a program says so with `-v`
and runs on the CPU. A build without the oneAPI compiler still tests them: with
`NS_BUILD_TESTS=ON` it also builds `<program>_syclhost`, the same program with
its SYCL file compiled against a host stand-in for SYCL
(`src/ndmanager-plugins/test/sycl_host`, where the "device" is the CPU), and runs
the program's GPU-against-CPU test on it (`ndm_test_<x>_syclhost`) and the
fallbacks (`ndm_test_sycl_host_fallbacks`). That checks the host code and the
kernel bodies; that the real SYCL headers accept the code is checked only by a
oneAPI build.

The top-level build does **not** select the oneAPI compiler by itself. On
Linux, configure with it explicitly (see [BUILD.md §4](../BUILD.md#4-gpu-backends)):

```bash
source /opt/intel/oneapi/setvars.sh
cmake -B build -DCMAKE_CXX_COMPILER=icpx -DCMAKE_C_COMPILER=icx
```

On Windows use the `windows-sycl` preset from the oneAPI prompt (it builds
Klusters and KiloKlustaKwik with SYCL, `icx` being the compiler; there is no
`icpx` on Windows). Only a standalone `src/kiloklustakwik` configure on Linux
picks `icpx` automatically. A SYCL build of kiloklustakwik installs
`KiloKlustaKwik_sycl` and a copy named `KiloKlustaKwik` (`.exe` on Windows).

### Ubuntu 22.04 / 24.04 (bare metal Intel Arc)

```bash
# 1. Add Intel's apt repository
wget -O- https://apt.repos.intel.com/intel-gpg-keys/GPG-PUB-KEY-INTEL-SW-PRODUCTS.PUB \
    | gpg --dearmor | sudo tee /usr/share/keyrings/oneapi-archive-keyring.gpg > /dev/null
echo "deb [signed-by=/usr/share/keyrings/oneapi-archive-keyring.gpg] \
    https://apt.repos.intel.com/oneapi all main" \
    | sudo tee /etc/apt/sources.list.d/oneAPI.list
sudo apt-get update

# 2. Install the Base Toolkit (includes icpx, SYCL runtime, oneMKL)
sudo apt-get install -y intel-basekit

# 3. Source the environment
source /opt/intel/oneapi/setvars.sh

# 4. Verify
icpx --version
sycl-ls   # lists available SYCL devices
```

### WSL2 (Intel Arc via WSL2 GPU passthrough)

Intel Arc GPUs are accessible from WSL2 via the Level Zero backend without any extra driver installation — the Windows Intel graphics driver exposes the device through WSL2's GPU virtualisation layer.

```bash
# Inside WSL2 — install the oneAPI Base Toolkit as above, then:
source /opt/intel/oneapi/setvars.sh
sycl-ls   # should show ext_oneapi_level_zero:gpu:0
```

See [doc/kiloklustakwik/install/wsl2-sycl.md](../kiloklustakwik/install/wsl2-sycl.md) for a complete walkthrough including GPU passthrough verification.

### Windows (native)

Download and install the [Intel oneAPI Base Toolkit](https://www.intel.com/content/www/us/en/developer/tools/oneapi/base-toolkit-download.html) for Windows. Select the offline installer. After installation, open the **Intel oneAPI command prompt for Intel 64 for Visual Studio 2022** before running `cmake`, and build with the `windows-sycl` preset ([INSTALL.md → Intel GPU (SYCL)](../INSTALL.md#intel-gpu-sycl)).

---

## Verifying GPU detection at build time

After installing the GPU toolkit, run `cmake` on the repository root and check the status messages:

```
-- neurosuite-3: CUDA compiler — /usr/local/cuda-12.8/bin/nvcc
-- neurosuite-3: CUDA architectures = native (GPU detected via nvidia-smi)
-- CUDA backend enabled — compiler: /usr/local/cuda-12.8/bin/nvcc
-- neurosuite-spectral: CUDA (cuFFT) GPU backend enabled
-- process_butterworth: CUDA build (native)
-- process_medianfilter: CUDA build (native)
-- KiloKlustaKwik: CUDA available — /usr/local/cuda-12.8/bin/nvcc
-- KiloKlustaKwik: active backend → CUDA  (NVIDIA)
```

If only the CPU path is selected you will see messages such as:

```
-- neurosuite-3: CUDA toolkit not found — building without CUDA
-- KiloKlustaKwik: CUDA requested but nvcc not found
-- KiloKlustaKwik: HIP requested but not available — install ROCm: https://rocm.docs.amd.com/
-- KiloKlustaKwik: SYCL requested but icpx not found — install oneAPI: …
-- KiloKlustaKwik: active backend → CPU only (no GPU toolkit found)
```

Pass `-DCMAKE_CUDA_ARCHITECTURES="120"` to target only a specific GPU generation and reduce build time; every CUDA target in the build follows it (a standalone configure of the plugins uses `86;89;100;120` unless you pass it).

---

## Choosing a backend at runtime

Each GPU-enabled binary probes for available devices at startup and selects the first usable one. To force the CPU path at runtime without rebuilding:

| Binary | Override |
|---|---|
| `KiloKlustaKwik` | run `KiloKlustaKwik_cpu` instead (installed with every build; KiloKlustaKwik has no runtime CPU switch) |
| `process_butterworth` | `-c` |
| `process_medianfilter` | `-c` |
| `process_spikegrouper` | `--cpu` |
| `process_extractemg` | `--backend cpu` |
| `process_decomposecollisions` | CPU unless `--gpu true` is given |

For klusters, the xcorr backend is selected at runtime via `KLUSTERS_USE_SYCL=1` (SYCL only; CUDA and HIP are probed automatically).

On macOS, `NS_DISABLE_METAL=1` in the environment makes every program behave
as on a Mac without a Metal device: Klusters, KiloKlustaKwik and the
`process_*` plugins all take their CPU paths. Use it to compare a program's
Metal and CPU results on the same machine, for example
`NS_DISABLE_METAL=1 process_medianfilter ...` against the same command
without it. `scripts/metal_validate.sh` does this for every plugin with a
Metal path, and for KiloKlustaKwik against `KiloKlustaKwik_cpu`, on an
excerpt of a session, and checks the criteria of
`doc/design/metal-backend.md` §6.
