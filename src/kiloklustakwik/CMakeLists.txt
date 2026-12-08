cmake_minimum_required(VERSION 3.22...3.31)

# =============================================================================
# Shared GPU-backend helpers + SYCL compiler auto-selection.
#
# ns_gpu_select_sycl_compiler() must run BEFORE project() — CMake locks the
# compiler at project() time.  (In the monorepo the top-level project() has
# already run by the time this subdirectory is added, so the selection is a
# no-op there and SYCL needs -DCMAKE_CXX_COMPILER=icpx at the top level; this
# call is effective for standalone kiloklustakwik builds.)
#
# The module path is relative to this file and resolves in both the monorepo and
# a standalone in-repo build — kiloklustakwik already source-includes sibling
# repo directories (../libklustersshared, ../libneurosuite-core), so it depends
# on the repo layout regardless.
# =============================================================================
include("${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/GpuBackends.cmake")
ns_gpu_select_sycl_compiler()

project(KiloKlustaKwik VERSION 2.0.0 LANGUAGES C CXX)

# ---------------------------------------------------------------------------
# Language standard
# ---------------------------------------------------------------------------
set(CMAKE_C_STANDARD            11)
set(CMAKE_C_STANDARD_REQUIRED   ON)
set(CMAKE_C_EXTENSIONS          OFF)
set(CMAKE_CXX_STANDARD          20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS        OFF)

# ---------------------------------------------------------------------------
# Default build type
# ---------------------------------------------------------------------------
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
    set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS
        Debug Release RelWithDebInfo MinSizeRel)
    message(STATUS "KiloKlustaKwik: CMAKE_BUILD_TYPE defaulted to Release")
endif()

# ---------------------------------------------------------------------------
# Install layout
# ---------------------------------------------------------------------------
include(GNUInstallDirs)

# ---------------------------------------------------------------------------
# Compiler flag style.  GCC-style flags (-O3, -Wall) go only to a GCC-style
# driver: cl, clang-cl and the oneAPI icx on Windows take MSVC-style options,
# and there -Wall means every warning clang has (-Weverything).  The Release
# configuration's /O2 comes from CMake for those.
# ---------------------------------------------------------------------------
if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC" OR MSVC)
    set(_kk_gnu_flags FALSE)
else()
    set(_kk_gnu_flags TRUE)
endif()

# Windows: M_PI and friends are behind _USE_MATH_DEFINES in the MSVC <cmath>;
# NOMINMAX keeps <windows.h> (kk_platform.cpp, mappedfile.cpp) from defining
# min / max macros; the CRT's "use fopen_s" deprecation warnings are noise for
# portable C stdio.
if(WIN32)
    add_compile_definitions(_USE_MATH_DEFINES NOMINMAX _CRT_SECURE_NO_WARNINGS)
endif()

# =============================================================================
# GPU backend options
#
#   USE_CUDA — NVIDIA GPUs via nvcc         (requires CUDA toolkit)
#   USE_HIP  — AMD GPUs via hipcc/ROCm      (requires ROCm >= 5.0)
#   USE_SYCL — Intel Arc/Xe via icpx/oneAPI (requires oneAPI Base Toolkit >= 2023.1)
#
# All three default ON; whichever toolkit is present is auto-selected.
# Priority when multiple are found: CUDA > HIP > SYCL.
# Force a specific backend:
#   CUDA only:  cmake -DUSE_HIP=OFF  -DUSE_SYCL=OFF
#   HIP  only:  cmake -DUSE_CUDA=OFF -DUSE_SYCL=OFF
#   SYCL only:  cmake -DUSE_CUDA=OFF -DUSE_HIP=OFF
# =============================================================================
option(USE_CUDA "Build with NVIDIA CUDA GPU acceleration"       ON)
option(USE_HIP  "Build with AMD ROCm/HIP GPU acceleration"      ON)
option(USE_SYCL "Build with Intel SYCL/oneAPI GPU acceleration" ON)

include(CheckLanguage)

# =============================================================================
# CUDA probe
# =============================================================================
set(_CUDA_ACTIVE FALSE)
if(USE_CUDA)
    check_language(CUDA)
    if(CMAKE_CUDA_COMPILER)
        enable_language(CUDA)
        set(CMAKE_CUDA_STANDARD          17)
        set(CMAKE_CUDA_STANDARD_REQUIRED ON)
        # In the monorepo the top-level already set CMAKE_CUDA_ARCHITECTURES
        # (native when a GPU is present, else an explicit list).  Only choose a
        # default here when building kiloklustakwik standalone, and match the
        # top-level explicit list so the two build modes agree.
        if(NOT CMAKE_CUDA_ARCHITECTURES)
            set(CMAKE_CUDA_ARCHITECTURES     "${NS_GPU_CUDA_ARCH_FALLBACK}"
                CACHE STRING "CUDA architectures to target")
        endif()
        set(_CUDA_ACTIVE TRUE)
        message(STATUS "KiloKlustaKwik: CUDA available — ${CMAKE_CUDA_COMPILER}")
    else()
        message(STATUS "KiloKlustaKwik: CUDA requested but nvcc not found")
    endif()
endif()

# =============================================================================
# HIP probe (skipped when CUDA already selected)
# =============================================================================
set(_HIP_ACTIVE FALSE)
if(USE_HIP AND NOT _CUDA_ACTIVE)
    # The HIP language (ns_gpu_enable_hip, cmake/GpuBackends.cmake); in the
    # monorepo the top level has enabled it already.
    ns_gpu_enable_hip(_kk_hip_ok)
    if(_kk_hip_ok)
        set(_HIP_ACTIVE TRUE)
        message(STATUS "KiloKlustaKwik: HIP available — ${CMAKE_HIP_COMPILER}")
    else()
        message(STATUS
            "KiloKlustaKwik: HIP requested but not available — "
            "install ROCm: https://rocm.docs.amd.com/")
    endif()
endif()

# =============================================================================
# SYCL probe (skipped when CUDA or HIP already selected)
# =============================================================================
set(_SYCL_ACTIVE FALSE)
if(USE_SYCL AND NOT _CUDA_ACTIVE AND NOT _HIP_ACTIVE
   AND CMAKE_CXX_COMPILER_ID STREQUAL "IntelLLVM")
    # The oneAPI compiler is already the C++ compiler: icpx (GNU-style, Linux),
    # or icx (MSVC-style, Windows, where there is no icpx).  -fsycl goes to it.
    set(_ICPX "${CMAKE_CXX_COMPILER}")
    set(_SYCL_ACTIVE TRUE)
    message(STATUS "KiloKlustaKwik: SYCL available — ${_ICPX}")
elseif(USE_SYCL AND NOT _CUDA_ACTIVE AND NOT _HIP_ACTIVE AND WIN32)
    # icpx is the GNU-style driver; an MSVC build cannot take it.  The SYCL
    # build needs icx as THE compiler (the windows-sycl preset, from the
    # oneAPI command prompt); with cl the CPU build is all there is.
    message(STATUS
        "KiloKlustaKwik: SYCL needs the oneAPI compiler as the C++ compiler "
        "(icx: the windows-sycl preset, in the oneAPI command prompt) — "
        "the C++ compiler is ${CMAKE_CXX_COMPILER_ID}, so CPU build only")
elseif(USE_SYCL AND NOT _CUDA_ACTIVE AND NOT _HIP_ACTIVE)
    find_program(_ICPX icpx
        HINTS ${NS_GPU_SYCL_HINTS}
        NO_DEFAULT_PATH)
    if(_ICPX)
        execute_process(
            COMMAND "${_ICPX}" --version
            OUTPUT_VARIABLE _ICPX_VER
            ERROR_VARIABLE  _ICPX_VER
            OUTPUT_STRIP_TRAILING_WHITESPACE)
        if(_ICPX_VER MATCHES "Intel")
            set(_SYCL_ACTIVE TRUE)
            message(STATUS "KiloKlustaKwik: SYCL available — ${_ICPX}")
            message(STATUS "  ${_ICPX_VER}")
        else()
            message(STATUS
                "KiloKlustaKwik: icpx found but does not identify as Intel — "
                "skipping SYCL build (version: ${_ICPX_VER})")
            unset(_ICPX CACHE)
        endif()
    else()
        message(STATUS
            "KiloKlustaKwik: SYCL requested but icpx not found — "
            "install oneAPI: https://www.intel.com/content/www/us/en/developer/"
            "tools/oneapi/base-toolkit.html")
    endif()
endif()

# =============================================================================
# Backend summary
# =============================================================================
if(_CUDA_ACTIVE)
    message(STATUS "KiloKlustaKwik: active backend → CUDA  (NVIDIA)")
elseif(_HIP_ACTIVE)
    message(STATUS "KiloKlustaKwik: active backend → HIP   (AMD ROCm)")
elseif(_SYCL_ACTIVE)
    message(STATUS "KiloKlustaKwik: active backend → SYCL  (Intel Arc/Xe)")
else()
    message(STATUS "KiloKlustaKwik: active backend → CPU only (no GPU toolkit found)")
endif()

# =============================================================================
# Shared xcorr kernel (lives in src/libklustersshared/src/xcorr — no Qt/yaml
# dependency).  Relocated from src/shared/xcorr in patch66.
# The OMP + dispatch sources go into every executable via _cpu_srcs.
# GPU backend sources are added per-target below, matching how src/KK_cuda.cu
# and src/KK_hip.cpp are handled.
# =============================================================================
set(_xcorr_dir "${CMAKE_CURRENT_SOURCE_DIR}/../libklustersshared/src/xcorr")

# Canonical file IO (neurofileio: .clu/.res/.fet readers + variant-aware
# resolveInput) lives in the Qt-free libneurosuite-core.  KK source-includes
# it the same way it does the xcorr kernel — compiled directly into each
# executable, with NEUROSUITE_CORE_STATIC emptying the visibility macro — so
# KK keeps its no-Qt, no-shared-lib-link build while sharing one
# implementation of the file formats with Klusters and the plugins.
set(_neurofileio_dir "${CMAKE_CURRENT_SOURCE_DIR}/../libneurosuite-core/src/neurosuite/core")
include_directories("${CMAKE_CURRENT_SOURCE_DIR}/../libneurosuite-core/src")
add_compile_definitions(NEUROSUITE_CORE_STATIC)

# All of this project's own sources and headers now live under src/.
include_directories("${CMAKE_CURRENT_SOURCE_DIR}/src")

# =============================================================================
# Common sources and dependencies
# =============================================================================
set(_cpu_srcs src/KlustaKwik.cpp src/KK.cpp src/KK_templatematch.cpp src/KK_quality.cpp src/KK_io.cpp src/KK_timeshift.cpp src/KK_vbgmm.cpp src/KK_refeaturize.cpp src/KK_split.cpp src/KK_chunked.cpp src/KK_chunk_merge.cpp src/KK_phase2b_mode3.cpp src/KlustaKwikYaml.cpp src/KK_prior.cpp src/param.c
    src/proxy_isi.cpp
    src/wave_knn_split.cpp
    src/cluster_hull_split.cpp
    src/klusters_realign.cpp
    src/per_channel_split.cpp
    src/xcorr_match.cpp
    src/clust_quality.cpp
    src/adapt_model.cpp
    src/fiber_stage_kk.cpp
    src/shiftprobe_disabled.cpp
    ${_xcorr_dir}/realign_xcorr_omp.cpp
    ${_xcorr_dir}/realign_xcorr_dispatch.cpp
    ${_xcorr_dir}/realign_center.cpp
    ${_neurofileio_dir}/neurofileio.cpp
    ${_neurofileio_dir}/mappedfile.cpp
    src/kk_platform.cpp)
set(_headers  src/KlustaKwik.h src/KK.h src/KK_internal.h src/KK_cuda.h src/KK_sycl.h src/KK_hip.h src/KK_metal.h
              src/Array.h src/kk_platform.h src/KlustaSave.h src/KlustaKwikYaml.h src/param.h
              src/proxy_isi.h
              src/wave_knn_split.h
              src/fiber_stage.h
              src/cluster_hull_split.h
              src/klusters_realign.h
              src/per_channel_split.h
              src/xcorr_match.h
              src/clust_quality.h
              src/adapt_model.h)

find_package(OpenMP)
find_package(yaml-cpp REQUIRED)

# Generator-expression compile flags applied per-target via INTERFACE library
# so they don't accidentally bleed onto CUDA or SYCL compilation units.
add_library(_kk_exp_cxx_flags INTERFACE)
if(_kk_gnu_flags)
    target_compile_options(_kk_exp_cxx_flags INTERFACE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-O3 -Wall -Wextra>)
endif()
target_compile_definitions(_kk_exp_cxx_flags INTERFACE
    $<$<CONFIG:Release,RelWithDebInfo>:NDEBUG>)
# Shared xcorr header propagates to CPU, HIP, SYCL targets that link _kk_exp_cxx_flags.
# The CUDA target is wired manually and gets an explicit include_directories below.
target_include_directories(_kk_exp_cxx_flags INTERFACE "${_xcorr_dir}")
# Opt the numeric core into -ffast-math (defined by cmake/ZenOptimizations.cmake).
# Scoped here rather than globally: param.c (param_obj_exp) and
# KlustaKwikYaml.cpp (yaml_obj_exp) do NOT link _kk_exp_cxx_flags, so they stay
# strict.  Guarded so KK still builds if the optimization module is absent.
if(TARGET ns_fast_math)
    target_link_libraries(_kk_exp_cxx_flags INTERFACE ns_fast_math)
endif()

# =============================================================================
# Helper: configure one KiloKlustaKwik executable (avoids repetition)
# Usage: kk_exp_configure_exe(<target> [LINK_LIBS lib…])
# =============================================================================
function(kk_exp_configure_exe _tgt)
    cmake_parse_arguments(_A "" "" "LINK_LIBS" ${ARGN})
    target_link_libraries(${_tgt} PRIVATE _kk_exp_cxx_flags)
    if(OpenMP_CXX_FOUND)
        target_link_libraries(${_tgt} PRIVATE OpenMP::OpenMP_CXX)
    endif()
    target_link_libraries(${_tgt} PRIVATE yaml-cpp)
    foreach(_lib IN LISTS _A_LINK_LIBS)
        target_link_libraries(${_tgt} PRIVATE ${_lib})
    endforeach()
endfunction()

# =============================================================================
# CPU reference binary — always built
# =============================================================================
add_executable(KiloKlustaKwik_cpu ${_cpu_srcs} ${_headers})
kk_exp_configure_exe(KiloKlustaKwik_cpu)
install(TARGETS KiloKlustaKwik_cpu DESTINATION "${CMAKE_INSTALL_BINDIR}")

# =============================================================================
# CUDA build  (NVIDIA)
# =============================================================================
if(_CUDA_ACTIVE)
    find_package(CUDAToolkit REQUIRED)

    # src/shiftprobe_cuda.cu is no longer compiled — see src/shiftprobe_disabled.cpp
    # for the rationale.
    add_executable(KiloKlustaKwik ${_cpu_srcs} src/KK_cuda.cu src/fiber_gpu_cuda.cu ${_xcorr_dir}/realign_xcorr_cuda.cu ${_headers})
    target_include_directories(KiloKlustaKwik PRIVATE "${_xcorr_dir}")
    target_compile_options(KiloKlustaKwik PRIVATE
        $<$<COMPILE_LANGUAGE:CXX>:
            $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-O3 -Wall -Wextra>>
        $<$<COMPILE_LANGUAGE:CUDA>:
            -O3 --use_fast_math -Xptxas -v --extended-lambda>)
    target_compile_definitions(KiloKlustaKwik PRIVATE
        USE_CUDA $<$<CONFIG:Release,RelWithDebInfo>:NDEBUG>)
    target_link_libraries(KiloKlustaKwik PRIVATE CUDA::cudart m yaml-cpp)
    # Host (CXX) TUs of the CUDA exe set their flags inline above rather than
    # via _kk_exp_cxx_flags, so opt them into -ffast-math here.  The
    # COMPILE_LANGUAGE:CXX guard inside ns_fast_math keeps it off the .cu TUs,
    # which use --use_fast_math separately.
    if(TARGET ns_fast_math)
        target_link_libraries(KiloKlustaKwik PRIVATE ns_fast_math)
    endif()
    if(OpenMP_CXX_FOUND)
        target_link_libraries(KiloKlustaKwik PRIVATE OpenMP::OpenMP_CXX)
    endif()
    install(TARGETS KiloKlustaKwik DESTINATION "${CMAKE_INSTALL_BINDIR}")

    message(STATUS "  CUDA architectures : ${CMAKE_CUDA_ARCHITECTURES}")
    message(STATUS "  CUDA toolkit       : ${CUDAToolkit_VERSION}")
endif()

# =============================================================================
# HIP build  (AMD ROCm)
# =============================================================================
if(_HIP_ACTIVE)
    # The kernels are compiled by the ROCm clang (LANGUAGE HIP), for
    # CMAKE_HIP_ARCHITECTURES; the rest by the C++ compiler, linked with the HIP
    # runtime (hip::host).  No relocatable device code: no kernel calls a device
    # function of another file.
    set_source_files_properties(src/KK_hip.cpp ${_xcorr_dir}/realign_xcorr_hip.hip
        PROPERTIES LANGUAGE HIP)
    add_library(kk_exp_hip_kernels OBJECT src/KK_hip.cpp ${_xcorr_dir}/realign_xcorr_hip.hip)
    # (-Wno-unused-result: the HIP runtime calls are [[nodiscard]]; they are checked where it matters)
    target_compile_options(kk_exp_hip_kernels PRIVATE -O3 -Wall -Wextra -Wno-unused-result)
    target_compile_definitions(kk_exp_hip_kernels PRIVATE
        USE_HIP $<$<CONFIG:Release,RelWithDebInfo>:NDEBUG>)
    target_include_directories(kk_exp_hip_kernels PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${_xcorr_dir}")
    target_link_libraries(kk_exp_hip_kernels PRIVATE hip::host)

    # src/shiftprobe_hip.cpp is no longer compiled — see src/shiftprobe_disabled.cpp
    # for the rationale.

    add_executable(KiloKlustaKwik ${_cpu_srcs} ${_headers})
    target_compile_definitions(KiloKlustaKwik PRIVATE
        USE_HIP $<$<CONFIG:Release,RelWithDebInfo>:NDEBUG>)
    target_link_libraries(KiloKlustaKwik PRIVATE
        _kk_exp_cxx_flags
        kk_exp_hip_kernels
        hip::host
        yaml-cpp)
    if(OpenMP_CXX_FOUND)
        target_link_libraries(KiloKlustaKwik PRIVATE OpenMP::OpenMP_CXX)
    endif()
    # The C++ compiler links (its objects may be LTO objects the ROCm clang cannot read).
    set_target_properties(KiloKlustaKwik PROPERTIES LINKER_LANGUAGE CXX)
    # The fiber kernels: the CUDA file compiled as HIP, one source for both.
    ns_gpu_add_cuda_as_hip(KiloKlustaKwik src/fiber_gpu_cuda.cu)

    install(TARGETS KiloKlustaKwik DESTINATION "${CMAKE_INSTALL_BINDIR}")
    message(STATUS "  HIP architectures  : ${CMAKE_HIP_ARCHITECTURES}")
endif()

# =============================================================================
# SYCL build  (Intel Arc/Xe)
# =============================================================================
if(_SYCL_ACTIVE)
    # ocloc enables ahead-of-time (AOT) GPU ISA compilation.
    # Without it we fall back to JIT (spir64): portable but ~1-2 s first-run cost.
    # Windows: JIT only, as klusters (the -Xs device option is untested with
    # the MSVC-style icx); the driver compiles for the GPU at first run.
    if(WIN32)
        set(_OCLOC "")
    else()
        find_program(_OCLOC ocloc
            HINTS
                $ENV{ONEAPI_ROOT}/compiler/latest/bin
                /opt/intel/oneapi/compiler/latest/bin
                /usr/bin)
    endif()

    if(_OCLOC)
        # AOT device codes — override with -DKK_SYCL_DEVICES="mtl-m,acm-g10"
        # mtl-m    Meteor Lake iGPU   acm-g10  Arc A770/A750
        # acm-g11  Arc A380/A310      pvc      Ponte Vecchio
        set(KK_EXP_SYCL_DEVICES "mtl-m,acm-g10,acm-g11,dg2,pvc"
            CACHE STRING "ocloc device targets for AOT SYCL compilation")
        set(_sycl_target_flag "-fsycl-targets=spir64_gen")
        set(_sycl_device_flag "-Xs \"-device ${KK_EXP_SYCL_DEVICES}\"")
        message(STATUS "  ocloc              : ${_OCLOC}")
        message(STATUS "  AOT devices        : ${KK_EXP_SYCL_DEVICES}")
    else()
        set(_sycl_target_flag "-fsycl-targets=spir64")
        set(_sycl_device_flag "")
        message(STATUS "  ocloc not found — JIT-only SYCL build (spir64)")
        if(NOT WIN32)
            message(STATUS "  For AOT: sudo apt install intel-ocloc")
        endif()
    endif()

    # src/param.c is plain C and must not receive -fsycl.  Build it separately.
    add_library(param_obj_exp OBJECT src/param.c)
    if(_kk_gnu_flags)
        target_compile_options(param_obj_exp PRIVATE -O3)
    endif()
    target_compile_definitions(param_obj_exp PRIVATE
        $<$<CONFIG:Release,RelWithDebInfo>:NDEBUG>)

    # src/KlustaKwikYaml.cpp is plain C++ (yaml-cpp, no SYCL kernels).
    # Must NOT be compiled with -fsycl — build as a separate OBJECT library.
    add_library(yaml_obj_exp OBJECT src/KlustaKwikYaml.cpp)
    if(_kk_gnu_flags)
        target_compile_options(yaml_obj_exp PRIVATE -O3 -Wall -Wextra)
    endif()
    target_compile_definitions(yaml_obj_exp PRIVATE
        $<$<CONFIG:Release,RelWithDebInfo>:NDEBUG>)

    # The operating-system layer (kk_platform.cpp; mappedfile.cpp from
    # libneurosuite-core) has no kernels and includes <windows.h> on Windows,
    # which the -fsycl device pass need not read: built without -fsycl too.
    add_library(platform_obj_exp OBJECT src/kk_platform.cpp
        ${_neurofileio_dir}/mappedfile.cpp)
    if(_kk_gnu_flags)
        target_compile_options(platform_obj_exp PRIVATE -O3)
    endif()

    # src/KlustaKwikYaml.cpp is intentionally NOT listed here — it is supplied
    # via $<TARGET_OBJECTS:yaml_obj_exp> below.  Listing it in both places
    # causes icpx to emit two object files (one with -fsycl, one without)
    # that both define kkReadYamlSpikeParams, producing a multiple-definition
    # link error on Intel Arc / oneAPI builds.
    # src/shiftprobe_sycl.cpp is no longer compiled — see src/shiftprobe_disabled.cpp
    # for the rationale.
    add_executable(KiloKlustaKwik_sycl
        src/KlustaKwik.cpp src/KK.cpp src/KK_templatematch.cpp src/KK_quality.cpp src/KK_io.cpp src/KK_timeshift.cpp src/KK_vbgmm.cpp src/KK_refeaturize.cpp src/KK_split.cpp src/KK_chunked.cpp src/KK_chunk_merge.cpp src/KK_phase2b_mode3.cpp src/KK_sycl.cpp src/KK_prior.cpp
        src/proxy_isi.cpp
        src/wave_knn_split.cpp
        src/cluster_hull_split.cpp
        src/klusters_realign.cpp
        src/per_channel_split.cpp
        src/xcorr_match.cpp
        src/clust_quality.cpp
        src/adapt_model.cpp
        src/shiftprobe_disabled.cpp
        ${_xcorr_dir}/realign_xcorr_omp.cpp
        ${_xcorr_dir}/realign_xcorr_dispatch.cpp
        ${_xcorr_dir}/realign_xcorr_sycl.cpp
        ${_xcorr_dir}/realign_center.cpp
        ${_neurofileio_dir}/neurofileio.cpp
        $<TARGET_OBJECTS:param_obj_exp>
        $<TARGET_OBJECTS:platform_obj_exp>
        $<TARGET_OBJECTS:yaml_obj_exp>
        ${_headers})

    # -Xs (ocloc device flag) is link-time only; suppress the noisy warning
    # it generates when passed at compile time too.
    if(_OCLOC)
        target_compile_options(KiloKlustaKwik_sycl PRIVATE
            -O3 -fsycl ${_sycl_target_flag}
            -Wno-unused-command-line-argument -Wall -Wextra)
        target_link_options(KiloKlustaKwik_sycl PRIVATE
            -fsycl ${_sycl_target_flag}
            "SHELL:${_sycl_device_flag}")
    elseif(_kk_gnu_flags)
        target_compile_options(KiloKlustaKwik_sycl PRIVATE
            -O3 -fsycl ${_sycl_target_flag}
            -Wall -Wextra)
        target_link_options(KiloKlustaKwik_sycl PRIVATE
            -fsycl ${_sycl_target_flag})
    else()
        # icx on Windows: -fsycl is spelled the same; optimisation comes from
        # the Release configuration (/O2).
        target_compile_options(KiloKlustaKwik_sycl PRIVATE
            -fsycl ${_sycl_target_flag})
        target_link_options(KiloKlustaKwik_sycl PRIVATE
            -fsycl ${_sycl_target_flag})
    endif()
    if(WIN32)
        # Intel's CMake packages are not used on Windows (see klusters), and
        # the link may not go through the icx driver, so name the SYCL runtime
        # import library: sycl8.lib in oneAPI 2025, sycl7.lib in 2024.
        get_filename_component(_kk_oneapi_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
        find_library(KK_SYCL_RUNTIME_LIB NAMES sycl8 sycl7 sycl
            HINTS "$ENV{CMPLR_ROOT}/lib" "${_kk_oneapi_bin}/../lib")
        if(KK_SYCL_RUNTIME_LIB)
            target_link_libraries(KiloKlustaKwik_sycl PRIVATE "${KK_SYCL_RUNTIME_LIB}")
            message(STATUS "  SYCL runtime       : ${KK_SYCL_RUNTIME_LIB}")
        else()
            message(WARNING "KiloKlustaKwik: the SYCL runtime library (sycl8.lib) was not "
                            "found; configure in the oneAPI command prompt so CMPLR_ROOT is set")
        endif()
    endif()

    target_include_directories(KiloKlustaKwik_sycl PRIVATE "${_xcorr_dir}")
    target_compile_definitions(KiloKlustaKwik_sycl PRIVATE
        USE_SYCL $<$<CONFIG:Release,RelWithDebInfo>:NDEBUG>)
    target_link_libraries(KiloKlustaKwik_sycl PRIVATE yaml-cpp)
    if(OpenMP_CXX_FOUND)
        target_link_libraries(KiloKlustaKwik_sycl PRIVATE OpenMP::OpenMP_CXX)
    endif()

    set_target_properties(KiloKlustaKwik_sycl PROPERTIES
        OUTPUT_NAME KiloKlustaKwik_sycl)

    install(TARGETS KiloKlustaKwik_sycl DESTINATION "${CMAKE_INSTALL_BINDIR}")
    # Also install under the canonical name so callers need not know the backend
    install(PROGRAMS "$<TARGET_FILE:KiloKlustaKwik_sycl>"
        DESTINATION "${CMAKE_INSTALL_BINDIR}"
        RENAME KiloKlustaKwik${CMAKE_EXECUTABLE_SUFFIX})

    message(STATUS "  SYCL compiler      : ${_ICPX}")
endif()

# =============================================================================
# Metal build  (Apple GPU, macOS on Apple silicon)
#
# Needs the Neurosuite::metal target (libneurosuite-core, macOS with USE_METAL;
# cmake/MetalBackend.cmake), so it is built in the monorepo only, not by a
# standalone kiloklustakwik configure.  Kernel sources are embedded and
# compiled at run time; on a machine without a Metal device (or when the
# device cannot hold the session) the binary runs everything on the CPU.
# Design: doc/design/metal-backend.md (Phase 4).
# =============================================================================
set(_METAL_ACTIVE FALSE)
if(TARGET Neurosuite::metal AND NOT _CUDA_ACTIVE AND NOT _HIP_ACTIVE AND NOT _SYCL_ACTIVE)
    set(_METAL_ACTIVE TRUE)
    include("${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/MetalBackend.cmake")   # ns_metal_embed
    add_executable(KiloKlustaKwik ${_cpu_srcs}
        src/KK_metal.cpp
        ${_xcorr_dir}/realign_xcorr_metal.cpp
        ${_headers})
    ns_metal_embed(KiloKlustaKwik kk_cem_kernels src/KK_metal.metal)
    ns_metal_embed(KiloKlustaKwik realign_xcorr_kernels ${_xcorr_dir}/realign_xcorr.metal)
    target_compile_definitions(KiloKlustaKwik PRIVATE USE_METAL)
    kk_exp_configure_exe(KiloKlustaKwik LINK_LIBS Neurosuite::metal)
    install(TARGETS KiloKlustaKwik DESTINATION "${CMAKE_INSTALL_BINDIR}")
    message(STATUS "KiloKlustaKwik: Metal backend (CEM steps, realign cross-correlation)")
endif()

# CPU-only: also install KiloKlustaKwik_cpu as the canonical KiloKlustaKwik
if(NOT _CUDA_ACTIVE AND NOT _HIP_ACTIVE AND NOT _SYCL_ACTIVE AND NOT _METAL_ACTIVE)
    install(PROGRAMS "$<TARGET_FILE:KiloKlustaKwik_cpu>"
        DESTINATION "${CMAKE_INSTALL_BINDIR}"
        RENAME KiloKlustaKwik${CMAKE_EXECUTABLE_SUFFIX})
endif()

# Ergonomic wrapper for the -RefineExisting workflow (KK::RefineExistingClustering).
# Auto-detects <session>.clu.<g> as the seed and <session>.chunks.<g> as the
# drift-chunk file; forwards remaining flags to the binary.
# On Windows it is a bash script like the ndm_* steps, installed the same way:
# an LF copy plus KlustaKwikRefine.bat, which runs it with Git Bash.
if(WIN32 AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../ndmanager-plugins/cmake/NdmWindowsLaunchers.cmake")
    include("${CMAKE_CURRENT_SOURCE_DIR}/../ndmanager-plugins/cmake/NdmWindowsLaunchers.cmake")
    ndm_windows_launchers(KlustaKwikRefine)
else()
    install(PROGRAMS "${CMAKE_CURRENT_SOURCE_DIR}/KlustaKwikRefine"
        DESTINATION "${CMAKE_INSTALL_BINDIR}")
endif()

# ---------------------------------------------------------------------------
# Regression unit tests (opt-in; built only when NS_BUILD_TESTS=ON).
# ---------------------------------------------------------------------------
if(NOT DEFINED NS_BUILD_TESTS)
    option(NS_BUILD_TESTS "Build the regression test suite (run with ctest)" OFF)
endif()
if(NS_BUILD_TESTS)
    if(PROJECT_IS_TOP_LEVEL)
        enable_testing()
    endif()
    add_subdirectory(test)
endif()
