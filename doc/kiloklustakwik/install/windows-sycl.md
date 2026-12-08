# KiloKlustaKwik — Windows Installation, Intel Arc / SYCL

> **Status (2026-12):** KiloKlustaKwik is part of the Windows build. The
> monorepo's `windows-sycl` preset (`icx` as the compiler, from the oneAPI
> command prompt) builds `KiloKlustaKwik_sycl.exe` beside the CPU
> `KiloKlustaKwik_cpu.exe`; the `windows` preset (MSVC) builds the CPU one.
> The Windows port is new and less used than the Linux build; WSL2 remains an
> alternative —
> see [Installing neurosuite-3 → WSL2](../../INSTALL.md#kiloklustakwik-and-the-full-pipeline-wsl2).

## Prerequisites

Install in this order:

1. **Visual Studio 2022** with the **Desktop development with C++** workload (or at minimum MSVC v143 build tools and Windows SDK). CMake (≥ 3.22) and Ninja are included — tick them in the installer. Download: https://visualstudio.microsoft.com/downloads/

2. **Intel oneAPI Base Toolkit** (≥ 2023.1). The quickest install:
   ```powershell
   winget install Intel.OneAPI.BaseToolkit
   ```
   Or download from https://www.intel.com/content/www/us/en/developer/tools/oneapi/base-toolkit-download.html. The C++ Essentials bundle is a smaller download sufficient for building KiloKlustaKwik.

3. **Intel GPU driver** — install via the Intel Driver & Support Assistant or from https://www.intel.com/content/www/us/en/download/785597/intel-arc-iris-xe-graphics-windows.html. Minimum required version: **31.0.101.4887**.

4. **yaml-cpp** — required (`find_package(yaml-cpp REQUIRED)`); install it with vcpkg:
   ```bat
   C:\vcpkg\vcpkg install yaml-cpp:x64-windows
   ```
   and pass `-DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake` to `cmake`. `scripts\install-deps-windows.bat` installs vcpkg and yaml-cpp ([BUILD.md §1](../../BUILD.md#1-toolchain)).

## Open the oneAPI command prompt

The oneAPI installer adds a Start Menu shortcut: **Intel oneAPI command prompt for Intel 64 for Visual Studio 2022**. Opening it runs `setvars.bat` automatically. All subsequent steps must run inside this prompt.

To activate manually:
```bat
"C:\Program Files (x86)\Intel\oneAPI\setvars.bat"
```

Or in PowerShell:
```powershell
cmd.exe /K '"C:\Program Files (x86)\Intel\oneAPI\setvars.bat" && powershell'
```

## Verify

Inside the oneAPI prompt:

```bat
icx --version
sycl-ls
```

`sycl-ls` should list your Intel GPU under `[level_zero:gpu]` or `[opencl:gpu]`. If only CPU appears, update the Intel GPU driver.

## Build

The usual way is the monorepo's `windows-sycl` preset (it builds Klusters and
the plugins too; [INSTALL.md → Intel GPU (SYCL)](../../INSTALL.md#intel-gpu-sycl)):

```bat
cmake --preset windows-sycl
cmake --build --preset windows-sycl
cmake --install build-sycl
```

KiloKlustaKwik alone, inside the oneAPI command prompt, from its source
directory:

```bat
cd path\to\neurosuite-3\src\kiloklustakwik
rmdir /s /q build
mkdir build && cd build
cmake .. -G "Ninja" -DUSE_CUDA=OFF -DUSE_HIP=OFF -DCMAKE_BUILD_TYPE=Release ^
         -DCMAKE_C_COMPILER=icx -DCMAKE_CXX_COMPILER=icx ^
         -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake
ninja
```

`icx` must be the compiler: on Windows it is the MSVC-style driver that takes
`-fsycl` (there is no `icpx`), and with `cl` the configure says so and builds
the CPU binary only. The SYCL runtime import library (`sycl8.lib`) is found
through `%CMPLR_ROOT%`, which the oneAPI prompt sets.

The Windows build compiles the device code at first run (JIT, `spir64`), as
Klusters does; that costs a second or two once per run. Ahead-of-time device
targets (`KK_EXP_SYCL_DEVICES`, through `ocloc`) are used on Linux only.

## Verify

```bat
set ONEAPI_DEVICE_SELECTOR=level_zero:gpu
KiloKlustaKwik_sycl.exe --help
KiloKlustaKwik_cpu.exe --help
```

The build names the SYCL binary `KiloKlustaKwik_sycl.exe`; `cmake --install` also copies it as `KiloKlustaKwik.exe`.
