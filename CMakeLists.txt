# =============================================================================
# neurosuite-3 — monorepo top-level build
#
# Builds all components in dependency order using add_subdirectory.
# All packages share a single CMake configure/build invocation; no
# inter-package install steps are required between configure and build.
#
# Differences from the ExternalProject superbuild:
#
#   • Single configure + single build invocation — no stamp-file dance
#   • IDE integration works out of the box (all targets visible)
#   • Incremental rebuilds are fully incremental across package boundaries
#   • SYCL for klustakwik requires -DCMAKE_CXX_COMPILER=icpx at the
#     top level (the per-package pre-project() probe cannot override the
#     compiler once the parent project() has run).  All other GPU backends
#     (CUDA, HIP) work identically to the superbuild.
#
# Usage:
#
#   cmake -B build -DCMAKE_INSTALL_PREFIX=/usr/local
#   cmake --build build [--parallel N]
#   cmake --install build            # or: sudo cmake --install build
#
# Optional variables (pass with -D):
#
#   CMAKE_INSTALL_PREFIX   Install root       (default: /usr/local)
#   CMAKE_BUILD_TYPE       Release|Debug      (default: Release)
#   Qt6_DIR                Path to Qt6Config.cmake if Qt6 is not on PATH
#   USE_CUDA               ON|OFF             (default: ON — auto-detected)
#   USE_HIP                ON|OFF             (default: ON — auto-detected)
#   USE_SYCL               ON|OFF             (default: ON — auto-detected)
#   CMAKE_CUDA_ARCHITECTURES  e.g. "86;89;120"
#
#   NS_SKIP_<N>         Set to ON to skip a component, e.g.:
#                         -DNS_SKIP_KILOKLUSTAKWIK=ON
#                       Valid names (case-insensitive suffix):
#                         NPHYS_DATA  LIBKLUSTERSSHARED
#                         KLUSTERS    NEUROSCOPE   NDMANAGER
#                         NDMANAGER_PLUGINS        KLUSTAKWIK
#
#   NS_INSTALL_DEPS     Set to ON to automatically install system
#                       dependencies before building (apt/Homebrew/vcpkg).
#
#   NS_VCPKG_ROOT       vcpkg root for Windows NS_INSTALL_DEPS
#                       (default: %VCPKG_ROOT% env var, or C:/vcpkg)
#   NS_QT_ROOT, NS_QT_VERSION   Windows NS_INSTALL_DEPS: Qt installed when none
#                       is found (default C:/Qt, 6.8.3)
#   NS_DEPS_HDF5, NS_DEPS_FFMPEG  Windows NS_INSTALL_DEPS: optional libraries
#
# SYCL / Intel oneAPI note:
#   The ExternalProject superbuild allowed klustakwik to probe for icpx
#   before its own project() call.  In a monorepo, the top-level project()
#   locks the compiler for all subdirectories.  To build klustakwik with
#   SYCL support, pass:
#       cmake -B build -DCMAKE_CXX_COMPILER=icpx -DCMAKE_C_COMPILER=icx
#   With a standard compiler, klustakwik will still build cleanly with
#   OpenMP and (if found) CUDA/HIP backends — only the SYCL backend is
#   affected by this constraint.
# =============================================================================

cmake_minimum_required(VERSION 3.22...3.31)

# ---------------------------------------------------------------------------
# CUDA optional language declaration
#
# CMake requires all project languages to be declared in project().  We
# probe for the CUDA toolkit before calling project() so that the CUDA
# language is only enabled when the toolkit is actually present.
# HIP is enabled after project() (below); SYCL inside the packages that need it.
# ---------------------------------------------------------------------------
include(CheckLanguage)

# Shared GPU-backend detection helpers (nvcc location search, CUDA arch
# selection, oneAPI/icpx hints, SYCL compiler auto-selection).  Also consumed by
# the kiloklustakwik subproject.
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/GpuBackends.cmake)

option(USE_CUDA "Enable NVIDIA CUDA GPU backends" ON)
option(USE_HIP  "Enable AMD ROCm/HIP GPU backends" ON)
option(USE_SYCL "Enable Intel oneAPI SYCL GPU backends" ON)
# macOS only: Apple's Accelerate framework (part of the OS) for the spectral
# FFT (vDSP) and process_extractemg's BLAS kernel.  Ignored elsewhere.
option(NS_USE_ACCELERATE "Use Apple's Accelerate framework (vDSP, BLAS) on macOS" ON)
# macOS only: the Apple GPU (Metal) backend, cmake/MetalBackend.cmake and
# doc/design/metal-backend.md.  Fetches metal-cpp unless NS_METAL_CPP_DIR is set.
option(USE_METAL "Enable the Apple Metal GPU backend (macOS, Apple silicon)" ON)

if(USE_CUDA)
    # Locate nvcc (PATH then conventional toolkit dirs) so the CUDA language is
    # only declared in project() when the toolkit is actually present.  Users can
    # override with -DCMAKE_CUDA_COMPILER=/path/to/nvcc.
    ns_gpu_find_cuda_compiler()

    check_language(CUDA)
    if(CMAKE_CUDA_COMPILER)
        set(_cuda_lang CUDA)
        message(STATUS "neurosuite-3: CUDA compiler — ${CMAKE_CUDA_COMPILER}")
    else()
        message(STATUS "neurosuite-3: CUDA toolkit not found — building without CUDA")
        message(STATUS "  To enable CUDA, install the NVIDIA CUDA Toolkit and either:")
        message(STATUS "    a) Add nvcc to PATH before running cmake, or")
        message(STATUS "    b) Pass -DCMAKE_CUDA_COMPILER=/usr/local/cuda/bin/nvcc")
        set(USE_CUDA OFF CACHE BOOL "" FORCE)
        set(_cuda_lang "")
    endif()
else()
    set(_cuda_lang "")
endif()

# ---------------------------------------------------------------------------
# CUDA architecture selection (native when a GPU is visible, else the explicit
# NS_GPU_CUDA_ARCH_FALLBACK list).  Must be set BEFORE project() so it is in the
# cache when the CUDA language is initialised.  Override with
# -DCMAKE_CUDA_ARCHITECTURES="89;120".
# ---------------------------------------------------------------------------
if(_cuda_lang)
    ns_gpu_select_cuda_arch()
endif()

project(neurosuite-3 VERSION 3.1.0 LANGUAGES CXX C ${_cuda_lang})

# Windows: a 32-bit configure (the x86 compiler of a plain or "Developer" prompt) stops here, with
# the fix, instead of failing later in the Qt6 package lookup with a message about Qt's version.
if(WIN32)
    include(cmake/RequireX64.cmake)
    ns_windows_arch_problem(_ns_arch_problem "${CMAKE_SIZEOF_VOID_P}" "${CMAKE_CXX_COMPILER}")
    if(_ns_arch_problem)
        message(FATAL_ERROR "${_ns_arch_problem}")
    endif()
endif()

# Regression test suite (opt-in; run with ctest).  OFF by default so normal
# builds are unaffected.  When ON it builds the C++ unit tests under each
# subproject's test/ dir plus the build-system invariant checks under tests/.
option(NS_BUILD_TESTS "Build the regression test suite (run with ctest)" OFF)
if(NS_BUILD_TESTS)
    enable_testing()
endif()

# ---------------------------------------------------------------------------
# Global language standards
# ---------------------------------------------------------------------------
set(CMAKE_CXX_STANDARD          20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS        OFF)
set(CMAKE_C_STANDARD            11)
set(CMAKE_C_STANDARD_REQUIRED   ON)
set(CMAKE_C_EXTENSIONS          OFF)

if(_cuda_lang)
    set(CMAKE_CUDA_STANDARD          17)
    set(CMAKE_CUDA_STANDARD_REQUIRED ON)
endif()

# HIP (AMD ROCm): enabled here, before the packages, so that every .hip source
# is compiled by the same ROCm clang (ns_gpu_enable_hip, cmake/GpuBackends.cmake).
if(USE_HIP)
    ns_gpu_enable_hip(_hip_lang_ok)
    if(_hip_lang_ok)
        message(STATUS "neurosuite-3: HIP compiler — ${CMAKE_HIP_COMPILER} (${CMAKE_HIP_ARCHITECTURES})")
    else()
        set(USE_HIP OFF CACHE BOOL "" FORCE)
    endif()
endif()

# ---------------------------------------------------------------------------
# Default build type
# ---------------------------------------------------------------------------
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
    set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS
        Debug Release RelWithDebInfo MinSizeRel)
endif()

# ---------------------------------------------------------------------------
# AddressSanitizer (opt-in; OFF by default so normal builds are unaffected)
#
# Instruments HOST code (C, C++, and the host side of .cu translation units) to
# catch heap/stack buffer overflows and use-after-free AT THE BAD ACCESS, with a
# symbolised stack trace.  Use this to locate memory corruption whose crash
# surfaces far from the write site -- e.g. a later free() aborting inside an
# unrelated code path with "munmap_chunk(): invalid pointer", "free(): invalid
# pointer", or "malloc(): corrupted top size".  Such a backtrace shows only
# where the damage was noticed, never the write that caused it; ASan does.
#
#   cmake -B build-asan -DNS_ASAN=ON -DCMAKE_BUILD_TYPE=RelWithDebInfo
#   cmake --build build-asan --parallel N
#
# Then reproduce the crash under the sanitizer.  CUDA DEVICE code is not
# instrumented (nvcc device passes ignore -fsanitize=address), and the CUDA
# runtime reserves large virtual mappings that overlap ASan's shadow gap, so run
# with the shadow-gap guard off:
#
#   ASAN_OPTIONS=protect_shadow_gap=0:detect_leaks=0:abort_on_error=1:detect_odr_violation=1 \
#       ./build-asan/klusters/src/klusters <session> <group>
#
# detect_odr_violation=1 is required because klusters links libneurosuite-qt.so:
# the executable and the shared object each register the standard library's
# inline globals (std::piecewise_construct etc.), and ASan's default ODR checker
# (=2) aborts in _dl_init reporting that same-size duplicate as an "odr-violation"
# before main() runs.  Level 1 still flags genuine ODR violations (definitions
# whose sizes differ) but ignores these identical duplicates.
#
# If the corruption reproduces only with the GPU active, also configure a second
# tree with -DUSE_CUDA=OFF -DNS_ASAN=ON to rule the CUDA host stubs in or out.
# ---------------------------------------------------------------------------
option(NS_ASAN "Build host code with AddressSanitizer (locate memory corruption)" OFF)
if(NS_ASAN)
    # Apply to C/C++ directly; thread the same flags through nvcc for the .cu
    # host side.  -fno-omit-frame-pointer keeps the reported stacks readable.
    add_compile_options(
        "$<$<COMPILE_LANGUAGE:C>:-fsanitize=address;-fno-omit-frame-pointer>"
        "$<$<COMPILE_LANGUAGE:CXX>:-fsanitize=address;-fno-omit-frame-pointer>")
    if(_cuda_lang)
        add_compile_options(
            "$<$<COMPILE_LANGUAGE:CUDA>:-Xcompiler=-fsanitize=address;-Xcompiler=-fno-omit-frame-pointer>")
    endif()
    add_link_options(-fsanitize=address)
    message(STATUS "neurosuite-3: AddressSanitizer ENABLED for host code — run with "
                   "ASAN_OPTIONS=protect_shadow_gap=0:detect_odr_violation=1")
endif()

# ---------------------------------------------------------------------------
# ThreadSanitizer (opt-in; OFF by default, and not combinable with NS_ASAN)
#
# Instruments HOST code to report data races: two threads touching the same
# memory, one of them writing, with nothing ordering them.  Run the tests with
# scripts/tsan/run-ctest.sh, which sets the environment this needs (the
# suppressions for Qt, the OpenMP tool, the QProcess work-around) and groups the
# reports by the two places that race:
#
#   cmake -B build-tsan -G Ninja -DNS_TSAN=ON -DNS_BUILD_TESTS=ON -DCMAKE_BUILD_TYPE=RelWithDebInfo
#   cmake --build build-tsan
#   scripts/tsan/run-ctest.sh build-tsan [ctest regex]
#
# Everything else is as in a normal build (-march=native, -ffast-math), so the
# code paths tested are the ones that ship -- KiloKlustaKwik's clustering, for
# one, differs without -march=native.  Two changes: no IPO/LTO (an instrumented
# loop the optimizer was told to vectorise is not, and the LTO link turns that
# remark into an error), and with Clang the sanitizer runtime is linked shared
# (-shared-libsan), so the shared libraries, linked with --no-undefined, resolve
# its symbols.  A distribution's Qt is not instrumented: Klusters states its
# own hand-offs through Qt (src/klusters/src/jobs/threadhandoff.h), and the
# reports inside Qt itself are suppressed.
# ---------------------------------------------------------------------------
option(NS_TSAN "Build host code with ThreadSanitizer (locate data races)" OFF)
if(NS_TSAN)
    if(NS_ASAN)
        message(FATAL_ERROR "NS_TSAN and NS_ASAN cannot be combined: configure one build tree for each")
    endif()
    add_compile_options(
        "$<$<COMPILE_LANGUAGE:C>:-fsanitize=thread;-fno-omit-frame-pointer>"
        "$<$<COMPILE_LANGUAGE:CXX>:-fsanitize=thread;-fno-omit-frame-pointer>")
    add_link_options(-fsanitize=thread)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        add_compile_options(-Wno-pass-failed)
        add_link_options(-shared-libsan)
    endif()
    message(STATUS "neurosuite-3: ThreadSanitizer ENABLED for host code (no IPO) — "
                   "run the tests with scripts/tsan/run-ctest.sh")
endif()


# ---------------------------------------------------------------------------
# Per-component skip flags
# ---------------------------------------------------------------------------
option(NS_SKIP_NPHYS_DATA          "Skip nphys-data"         OFF)
option(NS_SKIP_LIBNEUROSUITE_CORE  "Skip libneurosuite-core" OFF)
option(NS_SKIP_LIBKLUSTERSSHARED   "Skip libklustersshared"  OFF)
option(NS_SKIP_KLUSTERS            "Skip klusters"           OFF)
option(NS_SKIP_NEUROSCOPE          "Skip neuroscope"         OFF)
option(NS_SKIP_NDMANAGER           "Skip ndmanager"          OFF)
option(NS_SKIP_NDMANAGER_PLUGINS   "Skip ndmanager-plugins"  OFF)
option(NS_SKIP_KILOKLUSTAKWIK       "Skip kiloklustakwik"      OFF)

# ---------------------------------------------------------------------------
# Dependency installation
# ---------------------------------------------------------------------------
option(NS_INSTALL_DEPS
    "Automatically install system dependencies before building (apt/Homebrew/vcpkg)"
    OFF)
set(NS_VCPKG_ROOT "$ENV{VCPKG_ROOT}" CACHE PATH
    "vcpkg root directory (Windows only, defaults to VCPKG_ROOT env var or C:/vcpkg)")

if(NS_INSTALL_DEPS)

    # ── Linux (apt) ───────────────────────────────────────────────────────
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        find_program(_apt apt-get)
        if(NOT _apt)
            message(WARNING "NS_INSTALL_DEPS: apt-get not found — skipping.")
        else()
            message(STATUS "NS_INSTALL_DEPS: installing apt packages…")
            set(_apt_packages
                build-essential cmake ninja-build pkg-config git
                qt6-base-dev qt6-tools-dev libqt6svg6-dev
                libgl-dev libxkbcommon-dev libxcb-cursor0
                qt6-wayland
                libyaml-cpp-dev libgsl-dev
                libsamplerate0-dev
                libavcodec-dev libavformat-dev libavutil-dev libswscale-dev
                ffmpeg python3
                # what the ndm_* steps import at run time (cmake/NdmPythonPackages.cmake)
                python3-numpy python3-yaml python3-scipy
                # the man pages written in DocBook 5 (NdmManPage.cmake)
                xsltproc docbook-xsl-ns
            )
            execute_process(
                COMMAND sudo apt-get install -y ${_apt_packages}
                RESULT_VARIABLE _apt_result
                COMMAND_ECHO STDOUT
            )
            if(NOT _apt_result EQUAL 0)
                message(FATAL_ERROR
                    "NS_INSTALL_DEPS: apt-get install failed (exit ${_apt_result}).\n"
                    "Try: sudo apt-get install -y ${_apt_packages}")
            endif()
        endif()

    # ── macOS (Homebrew) ──────────────────────────────────────────────────
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
        find_program(_brew brew PATHS /opt/homebrew/bin /usr/local/bin)
        if(NOT _brew)
            message(STATUS "NS_INSTALL_DEPS: Homebrew not found — bootstrapping…")
            execute_process(
                COMMAND /bin/bash -c
                    "\"$(curl -fsSL https://raw.githubusercontent.com/Homebrew/install/HEAD/install.sh)\""
                RESULT_VARIABLE _brew_bootstrap
                COMMAND_ECHO STDOUT
            )
            if(NOT _brew_bootstrap EQUAL 0)
                message(FATAL_ERROR
                    "NS_INSTALL_DEPS: Homebrew bootstrap failed.\n"
                    "Install manually from https://brew.sh then re-run cmake.")
            endif()
            find_program(_brew brew PATHS /opt/homebrew/bin /usr/local/bin NO_DEFAULT_PATH)
        endif()
        if(NOT _brew)
            message(FATAL_ERROR "NS_INSTALL_DEPS: brew still not found after bootstrap.")
        endif()
        # docbook-xsl: the man pages (xsltproc comes with macOS)
        set(_brew_packages cmake ninja pkg-config qt@6 yaml-cpp gsl libomp
                           ffmpeg libsamplerate docbook-xsl)
        execute_process(
            COMMAND ${_brew} install ${_brew_packages}
            RESULT_VARIABLE _brew_result
            COMMAND_ECHO STDOUT
        )
        if(NOT _brew_result EQUAL 0)
            message(FATAL_ERROR
                "NS_INSTALL_DEPS: brew install failed (exit ${_brew_result}).")
        endif()
        if(NOT DEFINED Qt6_DIR)
            execute_process(
                COMMAND ${_brew} --prefix qt@6
                OUTPUT_VARIABLE _qt6_prefix
                OUTPUT_STRIP_TRAILING_WHITESPACE
            )
            if(_qt6_prefix)
                set(Qt6_DIR "${_qt6_prefix}/lib/cmake/Qt6" CACHE PATH
                    "Qt6 cmake directory (set by NS_INSTALL_DEPS)" FORCE)
                message(STATUS "NS_INSTALL_DEPS: Qt6_DIR → ${Qt6_DIR}")
            endif()
        endif()

    # ── Windows (vcpkg + aqtinstall) ──────────────────────────────────────
    # The compiler is already found here (project() has run), so only the
    # libraries and Qt are installed, by scripts/install-deps-windows.ps1
    # -DepsOnly (the same script installs the compiler too when run by hand).
    # A CMAKE_TOOLCHAIN_FILE set after project() has no effect, so vcpkg's
    # install tree and Qt go on CMAKE_PREFIX_PATH instead.
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Windows")
        if(NOT NS_VCPKG_ROOT)
            if(DEFINED ENV{VCPKG_ROOT})
                set(NS_VCPKG_ROOT "$ENV{VCPKG_ROOT}")
            else()
                set(NS_VCPKG_ROOT "C:/vcpkg")
            endif()
        endif()
        # Visual Studio's own vcpkg (VC/vcpkg, the VCPKG_ROOT of its developer
        # prompts) has no classic mode and cannot install these packages: the
        # script uses C:/vcpkg instead, and so must the paths below.
        file(TO_CMAKE_PATH "${NS_VCPKG_ROOT}" _ns_vcpkg_cm)
        if(EXISTS "${_ns_vcpkg_cm}/vcpkg-bundle.json"
           OR _ns_vcpkg_cm MATCHES "/Microsoft Visual Studio/")
            message(STATUS "NS_INSTALL_DEPS: ${NS_VCPKG_ROOT} is Visual Studio's vcpkg "
                           "(no classic mode); using C:/vcpkg")
            set(NS_VCPKG_ROOT "C:/vcpkg")
        endif()
        set(NS_QT_ROOT "C:/Qt" CACHE PATH
            "Windows NS_INSTALL_DEPS: where Qt is installed when none is found")
        set(NS_QT_VERSION "6.8.3" CACHE STRING
            "Windows NS_INSTALL_DEPS: the Qt version installed when none is found")
        option(NS_DEPS_HDF5   "Windows NS_INSTALL_DEPS: also install HDF5 (process_aomconvert)" OFF)
        option(NS_DEPS_FFMPEG "Windows NS_INSTALL_DEPS: also install FFmpeg (process_extractleds; long build)" OFF)

        # A Qt already given (CMAKE_PREFIX_PATH / Qt6_DIR) is used as it is.
        find_package(Qt6 QUIET COMPONENTS Core)
        file(TO_NATIVE_PATH "${NS_VCPKG_ROOT}" _ns_vcpkg_native)
        file(TO_NATIVE_PATH "${NS_QT_ROOT}"    _ns_qt_native)
        set(_ns_ps_args -DepsOnly -VcpkgRoot "${_ns_vcpkg_native}"
                        -QtRoot "${_ns_qt_native}" -QtVersion "${NS_QT_VERSION}")
        if(Qt6_FOUND)
            list(APPEND _ns_ps_args -SkipQt)
        endif()
        if(NS_DEPS_HDF5)
            list(APPEND _ns_ps_args -WithHdf5)
        endif()
        if(NS_DEPS_FFMPEG)
            list(APPEND _ns_ps_args -WithFfmpeg)
        endif()
        find_program(_ns_powershell NAMES powershell pwsh REQUIRED)
        execute_process(
            COMMAND "${_ns_powershell}" -NoProfile -ExecutionPolicy Bypass
                    -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/install-deps-windows.ps1"
                    ${_ns_ps_args}
            RESULT_VARIABLE _r)
        if(NOT _r EQUAL 0)
            message(FATAL_ERROR "NS_INSTALL_DEPS: scripts/install-deps-windows.ps1 failed (exit ${_r}).")
        endif()

        if(NOT DEFINED VCPKG_INSTALLED_DIR)       # no vcpkg toolchain file given
            set(VCPKG_INSTALLED_DIR  "${NS_VCPKG_ROOT}/installed")
            set(VCPKG_TARGET_TRIPLET "x64-windows")
            list(APPEND CMAKE_PREFIX_PATH "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
        endif()
        if(NOT Qt6_FOUND)
            list(APPEND CMAKE_PREFIX_PATH "${NS_QT_ROOT}/${NS_QT_VERSION}/msvc2022_64")
        endif()
    else()
        message(WARNING "NS_INSTALL_DEPS: unsupported platform '${CMAKE_SYSTEM_NAME}' — skipping.")
    endif()

endif() # NS_INSTALL_DEPS

# ---------------------------------------------------------------------------
# Host-specific optimizations (Zen 4/5 + Blackwell workstation)
# Enables -march=native, -ffast-math, IPO/LTO, and nvcc --threads.
# Pass -DNS_ZEN_OPT=OFF to disable (e.g. when cross-compiling).
# ---------------------------------------------------------------------------
include(cmake/ZenOptimizations.cmake OPTIONAL)
if(NS_TSAN)
    # ZenOptimizations forces IPO on in the cache; these normal variables shadow it for every
    # target defined below (see the ThreadSanitizer block above for why).
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE        OFF)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO OFF)
endif()

# ---------------------------------------------------------------------------
# Parallel jobs limited to the installed memory (Ninja job pools; a warning
# with a job count for the Makefile generators).  Before any add_subdirectory()
# so every target picks up the pools.  -DNS_JOB_POOLS=OFF to disable.
# ---------------------------------------------------------------------------
include(cmake/NsJobPools.cmake)

# The Python packages the ndm_* steps import at run time: looked for now, so a
# missing one is said at configure time and not minutes into a pipeline.
include(cmake/NdmPythonPackages.cmake)
ndm_check_python_packages()


# ---------------------------------------------------------------------------
# Helper: add one subdirectory with skip-flag support
#
#   ns_add_subdir(<n> <rel_source_path>)
#
# Derives NS_SKIP_<UPPER_NAME> from <n> for the skip check.
# The binary directory is always ${CMAKE_BINARY_DIR}/<n>.
# ---------------------------------------------------------------------------
macro(ns_add_subdir _name _rel_src)
    string(TOUPPER "${_name}" _upper)
    string(REPLACE "-" "_" _upper "${_upper}")
    set(_skip_var "NS_SKIP_${_upper}")
    if(${_skip_var})
        message(STATUS "neurosuite-3: skipping ${_name} (${_skip_var}=ON)")
    else()
        add_subdirectory(
            "${CMAKE_CURRENT_SOURCE_DIR}/${_rel_src}"
            "${CMAKE_BINARY_DIR}/${_name}"
        )
    endif()
endmacro()

# ---------------------------------------------------------------------------
# Build graph
#
#   nphys-data  ──────────────────────────────────────────────────────────┐
#   libklustersshared ──┬──> klusters                                     │
#                       ├──> neuroscope                                   │
#                       └──> ndmanager                                    │
#   ndmanager-plugins ────────────────────────────────────────────────────┤
#   kiloklustakwik ───────────────────────────────────────────────────┘
#
# libklustersshared exports a build-tree targets file via export(EXPORT …)
# alongside its install(EXPORT …).  After add_subdirectory() the config
# and targets files exist in the binary sub-directory; we point
# LibKlustersShared_DIR there so that the downstream find_package() calls
# succeed without an install step.
# ---------------------------------------------------------------------------

# 1. MIME types and desktop icons — no compiler required
ns_add_subdir(nphys-data src/nphys-data)

# 2. Qt-free core library (neurofileio, …) — linked by the Qt lib and, in
#    future, by KiloKlustaKwik and the Python ndm_autoklusta FFI.  Must be
#    add_subdirectory()'d before libneurosuite-qt, which links Neurosuite::core.
ns_add_subdir(libneurosuite-core src/libneurosuite-core)

# Build-tree export for the core lib.  libneurosuite-qt is in the
# LibKlustersSharedTargets export set and PUBLIC-links Neurosuite::core, so
# CMake requires neurosuite-core to live in an export set too — both for the
# build-tree export() below and for find_package(LibNeurosuiteCore) from the
# build tree.  Must run before the libklustersshared export() that depends on it.
if(NOT NS_SKIP_LIBNEUROSUITE_CORE)
    export(EXPORT LibNeurosuiteCoreTargets
        NAMESPACE Neurosuite::
        FILE "${CMAKE_BINARY_DIR}/libneurosuite-core/LibNeurosuiteCoreTargets.cmake")
    set(LibNeurosuiteCore_DIR "${CMAKE_BINARY_DIR}/libneurosuite-core"
        CACHE PATH "Build-tree LibNeurosuiteCore cmake dir (set by monorepo)" FORCE)
endif()

# 3. Shared Qt6 library (target renamed to neurosuite-qt; still exported as
#    KlustersShared::klustersshared for backward compatibility)
ns_add_subdir(libklustersshared src/libklustersshared)

# After add_subdirectory() libklustersshared's install(TARGETS … EXPORT …) has
# run and the LibKlustersSharedTargets export set is populated.  Generate the
# build-tree targets file now so that the downstream find_package() guard
# (if(NOT TARGET KlustersShared::klustersshared)) also has a valid file on disk
# for users who build libklustersshared standalone and then consume it via
# find_package from the build tree.
if(NOT NS_SKIP_LIBKLUSTERSSHARED)
    export(EXPORT LibKlustersSharedTargets
        NAMESPACE KlustersShared::
        FILE "${CMAKE_BINARY_DIR}/libklustersshared/LibKlustersSharedTargets.cmake")
    set(LibKlustersShared_DIR "${CMAKE_BINARY_DIR}/libklustersshared"
        CACHE PATH "Build-tree LibKlustersShared cmake dir (set by monorepo)" FORCE)
endif()

# 3–5. Qt GUI applications — find_package(LibKlustersShared) resolves to build tree
ns_add_subdir(klusters   src/klusters)
ns_add_subdir(neuroscope src/neuroscope)
ns_add_subdir(ndmanager  src/ndmanager)

# 6. Preprocessing pipeline — no Qt, no libklustersshared dependency
ns_add_subdir(ndmanager-plugins src/ndmanager-plugins)

# 7. Standalone spike sorter — KiloKlustaKwik, the shift-probe refeaturization
#    engine (formerly the experimental KlustaKwikExp fork, now the canonical and
#    only sorter). See src/kiloklustakwik/CHANGES.md for algorithmic details.
#    Disable with -DNS_SKIP_KILOKLUSTAKWIK=ON.
ns_add_subdir(kiloklustakwik src/kiloklustakwik)

# MIME database and icon cache of the install prefix, refreshed after every
# subproject's install rules (declaration order, CMP0082).
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/NsDesktopCaches.cmake)
ns_refresh_desktop_caches()

# Windows: the install prefix's bin also gets the Qt, vcpkg and oneAPI runtime
# DLLs, so the installed programs start without further steps.  After every
# subproject's install rules (declaration order); a no-op elsewhere.
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/NsWindowsDeploy.cmake)
ns_windows_deploy()
# After the deploy step, so the folder put on PATH is complete.
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/NsWindowsPath.cmake)
ns_windows_add_to_path()

# ---------------------------------------------------------------------------
# Explicit build-time dependencies for parallel builds (belt-and-suspenders)
#
# In this monorepo the ordering is already guaranteed without this block.
# libklustersshared is add_subdirectory()'d before its consumers (above) and
# defines both the real target `klustersshared` and the alias
# `KlustersShared::klustersshared`.  Each consumer guards its find_package with
# `if(NOT TARGET KlustersShared::klustersshared)`, so in the monorepo the alias
# is already present, find_package is skipped, and the consumer links the
# *in-tree* target.  Linking an in-tree target (even via an alias) gives CMake
# an automatic build-order edge, so each consumer's link step waits for
# klustersshared.so under "cmake --build --parallel N".  All of
# libklustersshared's headers — including the committed libklustersshared_export.h
# — exist at configure time, so consumer AUTOMOC never needs the library
# *built*, only its headers: there is no autogen race to lose.
#
# The edges below are therefore redundant in the normal monorepo build.  They
# are kept as insurance for the cases the alias does NOT cover: a consumer built
# standalone against an installed/build-tree libklustersshared (where
# find_package yields an IMPORTED target, which carries no automatic build-order
# edge), and any future change that has libklustersshared *generate* a header at
# build time that a consumer's autogen would then consume.
#
# Only targets that actually LINK libklustersshared are listed.  kiloklustakwik
# and every ndmanager-plugin merely shared-source the Qt-free xcorr / progressbar
# files (committed sources, no generated artifact) and so have no build-order
# dependency on the klustersshared target; klusters_convert_binary likewise links
# nothing from libklustersshared.  All are intentionally omitted.
# ---------------------------------------------------------------------------
if(NOT NS_SKIP_LIBKLUSTERSSHARED)
    foreach(_consumer klusters neuroscope ndmanager)
        if(TARGET ${_consumer})
            add_dependencies(${_consumer} neurosuite-qt)
        else()
            message(WARNING
                "neurosuite-3: expected consumer target '${_consumer}' not found "
                "when wiring the libklustersshared build-order edge — it may have "
                "been renamed. Ordering is still enforced via the in-tree alias "
                "link, but this redundant safety edge is now absent.")
        endif()
    endforeach()
endif()

# ---------------------------------------------------------------------------
# Regression test suite (NS_BUILD_TESTS=ON).  Subproject C++ tests are added by
# their own CMakeLists; the build-system invariant checks live here.
# ---------------------------------------------------------------------------
if(NS_BUILD_TESTS)
    add_subdirectory(tests)
endif()

# ---------------------------------------------------------------------------
# Summary
# ---------------------------------------------------------------------------
message(STATUS "")
message(STATUS "neurosuite-3 monorepo configured")
message(STATUS "  Install prefix : ${CMAKE_INSTALL_PREFIX}")
message(STATUS "  Build type     : ${CMAKE_BUILD_TYPE}")
message(STATUS "  CUDA           : ${USE_CUDA}")
message(STATUS "  HIP            : ${USE_HIP}")
message(STATUS "  SYCL           : ${USE_SYCL}")
message(STATUS "")
message(STATUS "To build:    cmake --build ${CMAKE_BINARY_DIR}")
message(STATUS "To install:  cmake --install ${CMAKE_BINARY_DIR}")
message(STATUS "")
