# =============================================================================
# cmake_invariants.cmake — static regression checks for the build system
#
# Guards the build-system invariants established during the CMake audit so a
# future edit cannot silently undo them.  Pure static checks (read the source
# tree, assert properties) — no configure or toolchain required.
#
# Run directly:   cmake -DREPO=<repo-root> -P tests/cmake_invariants.cmake
# Run via ctest:  registered as the `build_invariants` test (NS_BUILD_TESTS=ON).
# Exits non-zero (FATAL_ERROR) if any invariant fails.
# =============================================================================
cmake_minimum_required(VERSION 3.22)

if(NOT DEFINED REPO)
    get_filename_component(REPO "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
endif()
get_filename_component(REPO "${REPO}" ABSOLUTE)   # -DREPO=. works too

set(_failed "")
macro(_ok msg)
    message(STATUS "  ok    ${msg}")
endmacro()
macro(_no msg)
    message(STATUS "  FAIL  ${msg}")
    list(APPEND _failed "${msg}")
endmacro()

function(_slurp out path)
    if(EXISTS "${path}")
        file(READ "${path}" _c)
    else()
        set(_c "")
    endif()
    set(${out} "${_c}" PARENT_SCOPE)
endfunction()

message(STATUS "build-system invariants (REPO=${REPO})")

# --- 1. -march=native is a global opt-out (NS_NATIVE_ARCH) -------------------
_slurp(zen "${REPO}/cmake/ZenOptimizations.cmake")
if(zen MATCHES "option\\(NS_NATIVE_ARCH")
    _ok("NS_NATIVE_ARCH option declared")
else()
    _no("NS_NATIVE_ARCH option missing from ZenOptimizations.cmake")
endif()
# applied through add_compile_options gated on the option (not the old dead
# set(CMAKE_<LANG>_FLAGS_<CFG> ... CACHE FORCE) block)
if(zen MATCHES "if\\(NS_NATIVE_ARCH\\)" AND zen MATCHES "add_compile_options" AND zen MATCHES "march=native")
    _ok("native applied via add_compile_options gated on NS_NATIVE_ARCH")
else()
    _no("native not applied via NS_NATIVE_ARCH-gated add_compile_options")
endif()
if(zen MATCHES "CMAKE_[A-Z]+_FLAGS_[A-Za-z]+[^\n]*CACHE[^\n]*FORCE")
    _no("dead set(CMAKE_<LANG>_FLAGS_<CFG> ... CACHE FORCE) block reintroduced")
else()
    _ok("no dead cache-FORCE flag block")
endif()

# --- 2. ns_native_arch shim fully removed -----------------------------------
file(GLOB_RECURSE _files LIST_DIRECTORIES false "${REPO}/src/*" "${REPO}/cmake/*")
list(APPEND _files "${REPO}/CMakeLists.txt")
set(_offenders "")
foreach(_f ${_files})
    if((_f MATCHES "CMakeLists\\.txt$" OR _f MATCHES "\\.cmake$") AND NOT _f MATCHES "libsamplerate")
        file(READ "${_f}" _c)
        if(_c MATCHES "ns_native_arch")
            file(RELATIVE_PATH _rel "${REPO}" "${_f}")
            list(APPEND _offenders "${_rel}")
        endif()
    endif()
endforeach()
if(_offenders STREQUAL "")
    _ok("ns_native_arch referenced nowhere")
else()
    _no("ns_native_arch still referenced in: ${_offenders}")
endif()

# --- 3. shared GPU-backend module present and complete ----------------------
_slurp(gpu "${REPO}/cmake/GpuBackends.cmake")
if(gpu STREQUAL "")
    _no("cmake/GpuBackends.cmake missing")
else()
    set(_missing "")
    foreach(_sym ns_gpu_find_cuda_compiler ns_gpu_select_cuda_arch
                 ns_gpu_select_sycl_compiler NS_GPU_CUDA_ARCH_FALLBACK NS_GPU_SYCL_HINTS)
        if(NOT gpu MATCHES "${_sym}")
            list(APPEND _missing "${_sym}")
        endif()
    endforeach()
    if(_missing STREQUAL "")
        _ok("GpuBackends.cmake defines all 3 helpers + 2 constants")
    else()
        _no("GpuBackends.cmake missing: ${_missing}")
    endif()
endif()

# --- 4. optional-dependency converters skip gracefully ----------------------
_slurp(aom "${REPO}/src/ndmanager-plugins/src/process_aomconvert/CMakeLists.txt")
if(aom MATCHES "find_package\\(HDF5 QUIET" AND aom MATCHES "return\\(\\)")
    _ok("process_aomconvert skips gracefully when HDF5 absent")
else()
    _no("process_aomconvert no longer QUIET-probes/return()s on missing HDF5")
endif()
_slurp(leds "${REPO}/src/ndmanager-plugins/src/process_extractleds/CMakeLists.txt")
if(leds MATCHES "QUIET" AND leds MATCHES "return\\(\\)")
    _ok("process_extractleds skips gracefully when FFmpeg absent")
else()
    _no("process_extractleds no longer QUIET-probes/return()s on missing FFmpeg")
endif()

# --- 5. no hardcoded -march=native in the cleaned targets -------------------
# (the only permitted literal outside ZenOptimizations is the NS_NATIVE_ARCH-
#  gated CFLAGS fragment in process_resample)
set(_march_offenders "")
foreach(_p
        "src/ndmanager-plugins/src/process_aomconvert/CMakeLists.txt"
        "src/ndmanager-plugins/src/process_decomposecollisions/CMakeLists.txt"
        "src/ndmanager-plugins/src/process_extractemg/CMakeLists.txt"
        "src/kiloklustakwik/CMakeLists.txt")
    _slurp(_c "${REPO}/${_p}")
    if(_c MATCHES "march=native")
        list(APPEND _march_offenders "${_p}")
    endif()
endforeach()
if(_march_offenders STREQUAL "")
    _ok("no hardcoded -march=native in cleaned targets")
else()
    _no("hardcoded -march=native reintroduced in: ${_march_offenders}")
endif()
# resample must gate its libsamplerate CFLAGS on NS_NATIVE_ARCH
_slurp(rs "${REPO}/src/ndmanager-plugins/src/process_resample/CMakeLists.txt")
if(rs MATCHES "NS_NATIVE_ARCH" AND rs MATCHES "_lsr_march")
    _ok("process_resample gates libsamplerate -march=native on NS_NATIVE_ARCH")
else()
    _no("process_resample no longer gates libsamplerate CFLAGS on NS_NATIVE_ARCH")
endif()

# --- 6. cmake_minimum_required standardized to 3.22...3.31 ------------------
set(_minver_offenders "")
foreach(_root
        "CMakeLists.txt"
        "src/nphys-data/CMakeLists.txt"
        "src/libneurosuite-core/CMakeLists.txt"
        "src/libklustersshared/CMakeLists.txt"
        "src/klusters/CMakeLists.txt"
        "src/neuroscope/CMakeLists.txt"
        "src/ndmanager/CMakeLists.txt"
        "src/ndmanager-plugins/CMakeLists.txt"
        "src/kiloklustakwik/CMakeLists.txt")
    _slurp(_c "${REPO}/${_root}")
    if(NOT _c MATCHES "cmake_minimum_required\\(VERSION 3\\.22\\.\\.\\.3\\.31\\)")
        list(APPEND _minver_offenders "${_root}")
    endif()
endforeach()
if(_minver_offenders STREQUAL "")
    _ok("cmake_minimum_required is 3.22...3.31 across all roots")
else()
    _no("cmake_minimum_required not standardized in: ${_minver_offenders}")
endif()

# --- 7. nphys-data is data-only ---------------------------------------------
_slurp(nphys "${REPO}/src/nphys-data/CMakeLists.txt")
if(nphys MATCHES "LANGUAGES NONE")
    _ok("nphys-data declared LANGUAGES NONE")
else()
    _no("nphys-data no longer LANGUAGES NONE")
endif()

# --- 8. one C++ standard: C++20 (STANDARDIZATION.md §2.9) -------------------
# Every project root sets CMAKE_CXX_STANDARD 20, and no target asks for a
# different cxx_std_NN.  process_smrconvert is an external package (§1) and the
# vendored libsamplerate is never touched, so both are exempt.
set(_std_offenders "")
foreach(_root
        "CMakeLists.txt"
        "src/libneurosuite-core/CMakeLists.txt"
        "src/libklustersshared/CMakeLists.txt"
        "src/klusters/CMakeLists.txt"
        "src/neuroscope/CMakeLists.txt"
        "src/ndmanager/CMakeLists.txt"
        "src/ndmanager-plugins/CMakeLists.txt"
        "src/kiloklustakwik/CMakeLists.txt")
    _slurp(_c "${REPO}/${_root}")
    if(NOT _c MATCHES "set\\(CMAKE_CXX_STANDARD +20\\)")
        list(APPEND _std_offenders "${_root}")
    endif()
endforeach()
set(_feat_offenders "")
foreach(_f ${_files})
    if((_f MATCHES "CMakeLists\\.txt$" OR _f MATCHES "\\.cmake$")
            AND NOT _f MATCHES "libsamplerate" AND NOT _f MATCHES "process_smrconvert")
        file(READ "${_f}" _c)
        if(_c MATCHES "cxx_std_(98|11|14|17|23|26)" OR _c MATCHES "CXX_STANDARD +(98|11|14|17|23|26)")
            file(RELATIVE_PATH _rel "${REPO}" "${_f}")
            list(APPEND _feat_offenders "${_rel}")
        endif()
    endif()
endforeach()
if(_std_offenders STREQUAL "" AND _feat_offenders STREQUAL "")
    _ok("C++20 everywhere (CMAKE_CXX_STANDARD 20 at every root, no other cxx_std_NN)")
else()
    if(NOT _std_offenders STREQUAL "")
        _no("CMAKE_CXX_STANDARD 20 missing in: ${_std_offenders}")
    endif()
    if(NOT _feat_offenders STREQUAL "")
        _no("another C++ standard requested in: ${_feat_offenders}")
    endif()
endif()

# --- 9. standard subproject layout (STANDARDIZATION.md §2.7) ----------------
# Tests live in <sub>/test/ (never tests/), and no C/C++ source sits at a
# subproject root.  The top-level tests/ (this script) is not a subproject.
file(GLOB _subs LIST_DIRECTORIES true "${REPO}/src/*")
set(_layout_offenders "")
foreach(_s ${_subs})
    if(IS_DIRECTORY "${_s}")
        file(RELATIVE_PATH _rel "${REPO}" "${_s}")
        if(IS_DIRECTORY "${_s}/tests")
            list(APPEND _layout_offenders "${_rel}/tests (use test/)")
        endif()
        file(GLOB _loose LIST_DIRECTORIES false
             "${_s}/*.c" "${_s}/*.cc" "${_s}/*.cpp" "${_s}/*.cxx" "${_s}/*.h" "${_s}/*.hpp")
        foreach(_l ${_loose})
            file(RELATIVE_PATH _lr "${REPO}" "${_l}")
            list(APPEND _layout_offenders "${_lr}")
        endforeach()
    endif()
endforeach()
if(_layout_offenders STREQUAL "")
    _ok("subprojects keep tests in test/ and no sources at their root")
else()
    _no("subproject layout broken: ${_layout_offenders}")
endif()

# --- 10. Windows: a 32-bit configure stops before find_package(Qt6) ----------
include("${REPO}/cmake/RequireX64.cmake")
ns_windows_arch_problem(_p32 4 "C:/VS/VC/Tools/MSVC/14.43/bin/Hostx86/x86/cl.exe")
if(_p32 MATCHES "x64 Native Tools" AND _p32 MATCHES "Hostx86/x86/cl.exe" AND _p32 MATCHES "CMakeCache.txt")
    _ok("a 32-bit configure gets the x64-prompt message (compiler named, cache to delete)")
else()
    _no("ns_windows_arch_problem does not explain a 32-bit configure")
endif()
ns_windows_arch_problem(_p64 8 "C:/VS/VC/Tools/MSVC/14.43/bin/Hostx64/x64/cl.exe")
if(_p64 STREQUAL "")
    _ok("NEGATIVE CONTROL: a 64-bit configure passes the check")
else()
    _no("ns_windows_arch_problem refuses a 64-bit configure")
endif()
_slurp(top "${REPO}/CMakeLists.txt")
string(FIND "${top}" "project(neurosuite-3" _pp)
if(_pp EQUAL -1)
    set(_pp 0)
endif()
string(SUBSTRING "${top}" ${_pp} -1 _after)          # the header comment names add_subdirectory too
string(FIND "${_after}" "ns_windows_arch_problem(" _pc)
string(FIND "${_after}" "find_package(Qt6" _pq)
string(FIND "${_after}" "add_subdirectory(" _pa)
if(_pc GREATER -1 AND (_pq EQUAL -1 OR _pc LESS _pq) AND (_pa EQUAL -1 OR _pc LESS _pa))
    _ok("the top-level CMakeLists runs the check right after project(), before any Qt lookup")
else()
    _no("the 32-bit check is missing from the top-level CMakeLists or comes after a Qt lookup")
endif()

# --- 11. KiloKlustaKwik builds on Windows ------------------------------------
# (a) GCC-style flags only behind _kk_gnu_flags (or the Linux-only AOT branch):
#     cl / clang-cl / icx on Windows take MSVC-style options, and their -Wall is
#     -Weverything.  A line holding -O3 or -Wall must have one of those guards
#     within the three lines above it.
function(_kk_unguarded_flags out text)
    string(REPLACE ";" "<semi>" text "${text}")
    string(REPLACE "\n" ";" _lines "${text}")
    set(_bad "")
    set(_w1 "")
    set(_w2 "")
    set(_w3 "")
    foreach(_l IN LISTS _lines)
        string(STRIP "${_l}" _t)
        if(NOT _t MATCHES "^#" AND _t MATCHES "(^| )-(O3|Wall)( |\\)|$)")
            if(NOT "${_w1}${_w2}${_w3}" MATCHES "_kk_gnu_flags|if\\(_OCLOC\\)")
                list(APPEND _bad "${_t}")
            endif()
        endif()
        set(_w3 "${_w2}")
        set(_w2 "${_w1}")
        set(_w1 "${_t}")
    endforeach()
    set(${out} "${_bad}" PARENT_SCOPE)
endfunction()
_slurp(kkc "${REPO}/src/kiloklustakwik/CMakeLists.txt")
# The CUDA and HIP sections are left out: nvcc takes -O3 on every platform, and
# neither is part of the Windows build (doc/kiloklustakwik/install/windows-*.md).
string(FIND "${kkc}" "# CUDA build" _kk_c0)
string(FIND "${kkc}" "# SYCL build" _kk_c1)
if(_kk_c0 GREATER -1 AND _kk_c1 GREATER _kk_c0)
    string(SUBSTRING "${kkc}" 0 ${_kk_c0} _kk_head)
    string(SUBSTRING "${kkc}" ${_kk_c1} -1 _kk_tail)
    set(_kk_checked "${_kk_head}${_kk_tail}")
else()
    set(_kk_checked "${kkc}")
endif()
_kk_unguarded_flags(_kk_bad "${_kk_checked}")
if(_kk_bad STREQUAL "")
    _ok("KiloKlustaKwik: -O3 / -Wall only for a GCC-style driver")
else()
    _no("KiloKlustaKwik: unguarded GCC-style flags: ${_kk_bad}")
endif()
_kk_unguarded_flags(_kk_neg "add_library(x OBJECT x.c)\ntarget_compile_options(x PRIVATE -O3)\n")
if(NOT _kk_neg STREQUAL "")
    _ok("NEGATIVE CONTROL: an unguarded -O3 is caught")
else()
    _no("the unguarded-flag check misses an unguarded -O3")
endif()
if(kkc MATCHES "if\\(WIN32\\)[ \n]*set\\(_OCLOC \"\"\\)")
    _ok("KiloKlustaKwik: no ocloc AOT branch on Windows")
else()
    _no("KiloKlustaKwik: the ocloc AOT branch (GCC-style flags) can run on Windows")
endif()

# (b) the copy installed as KiloKlustaKwik keeps the .exe suffix.
string(REGEX MATCHALL "RENAME KiloKlustaKwik[^\n]*" _kk_ren "${kkc}")
set(_kk_ren_bad "")
foreach(_r IN LISTS _kk_ren)
    if(NOT _r MATCHES "CMAKE_EXECUTABLE_SUFFIX")
        list(APPEND _kk_ren_bad "${_r}")
    endif()
endforeach()
list(LENGTH _kk_ren _kk_nren)
if(_kk_nren GREATER 0 AND _kk_ren_bad STREQUAL "")
    _ok("KiloKlustaKwik: the canonical-name copies keep the executable suffix (${_kk_nren})")
else()
    _no("KiloKlustaKwik: RENAME without CMAKE_EXECUTABLE_SUFFIX (no .exe on Windows): ${_kk_ren_bad}")
endif()

# (c) SYCL with the compiler that is there: icx on Windows (CMake id IntelLLVM),
#     accepted before the icpx search.
string(FIND "${kkc}" "AND CMAKE_CXX_COMPILER_ID STREQUAL \"IntelLLVM\")" _kk_pi)
string(FIND "${kkc}" "find_program(_ICPX icpx" _kk_pf)
if(_kk_pi GREATER -1 AND _kk_pf GREATER -1 AND _kk_pi LESS _kk_pf)
    _ok("KiloKlustaKwik: SYCL takes the IntelLLVM compiler (icx on Windows) before searching for icpx")
else()
    _no("KiloKlustaKwik: the SYCL probe does not accept icx (IntelLLVM) as the compiler")
endif()

# (d) no POSIX-only header outside kk_platform in the sources a Windows build
#     compiles (the CUDA / HIP sources are Linux-only).
file(GLOB _kk_srcs "${REPO}/src/kiloklustakwik/src/*.cpp" "${REPO}/src/kiloklustakwik/src/*.h"
                   "${REPO}/src/kiloklustakwik/src/*.c")
set(_posix_re "#[ \t]*include[ \t]*<(unistd|fcntl|sys/mman|sys/time|dirent|libgen|strings|pthread|dlfcn)\\.h>")
set(_kk_posix "")
foreach(_f IN LISTS _kk_srcs)
    get_filename_component(_n "${_f}" NAME)
    if(_n MATCHES "^kk_platform\\.|_hip\\.|_cuda\\.")
        continue()
    endif()
    file(READ "${_f}" _c)
    if(_c MATCHES "${_posix_re}")
        list(APPEND _kk_posix "${_n}")
    endif()
endforeach()
if(_kk_posix STREQUAL "")
    _ok("KiloKlustaKwik: POSIX-only headers only in kk_platform")
else()
    _no("KiloKlustaKwik: POSIX-only headers outside kk_platform: ${_kk_posix}")
endif()
if("#include <sys/mman.h>\n" MATCHES "${_posix_re}")
    _ok("NEGATIVE CONTROL: #include <sys/mman.h> is caught")
else()
    _no("the POSIX-header check misses #include <sys/mman.h>")
endif()

# (e) the Windows build includes it, and its install deploys its DLLs.
_slurp(ciw "${REPO}/.github/workflows/ci-windows.yml")
_slurp(dps "${REPO}/scripts/install-deps-windows.ps1")
_slurp(dep "${REPO}/cmake/NsWindowsDeploy.cmake")
_slurp(depi "${REPO}/cmake/NsWindowsDeployInstall.cmake")
if(NOT ciw MATCHES "NS_SKIP_KILOKLUSTAKWIK" AND NOT dps MATCHES "NS_SKIP_KILOKLUSTAKWIK"
   AND dep MATCHES "TARGET KiloKlustaKwik_cpu" AND depi MATCHES "KiloKlustaKwik\\*\\.exe")
    _ok("Windows CI and presets build KiloKlustaKwik; the install deploys its DLLs")
else()
    _no("Windows: KiloKlustaKwik skipped by CI / presets, or not in the runtime deploy")
endif()

# --- 12. every plugin SYCL backend is tested on its host-stand-in twin --------
# A process_<x>_sycl.cpp needs ndm_sycl_host_twin in its CMakeLists and a line
# in test/CMakeLists.txt's _ndm_sycl_host_twins, or a build without DPC++ never
# runs it.  process_extractemg's uses oneMKL, which the stand-in does not have.
file(GLOB _plug_sycl "${REPO}/src/ndmanager-plugins/src/*/process_*_sycl.cpp")
_slurp(_ptests "${REPO}/src/ndmanager-plugins/test/CMakeLists.txt")
set(_untwinned "")
foreach(_f IN LISTS _plug_sycl)
    get_filename_component(_d "${_f}" DIRECTORY)
    get_filename_component(_prog "${_d}" NAME)
    if(_prog STREQUAL "process_extractemg")
        continue()
    endif()
    _slurp(_pc "${_d}/CMakeLists.txt")
    # The twin may be of a variant target (process_decomposecollisions_cpu).
    if(NOT _pc MATCHES "ndm_sycl_host_twin\\(${_prog}[a-z_]* " OR NOT _ptests MATCHES " ${_prog}[a-z_]*_syclhost")
        list(APPEND _untwinned "${_prog}")
    endif()
endforeach()
list(LENGTH _plug_sycl _n_sycl)
if(_untwinned STREQUAL "" AND _n_sycl GREATER 0)
    _ok("plugin SYCL backends all have a host-stand-in twin and its test (${_n_sycl} files)")
else()
    _no("plugin SYCL backends without a tested host-stand-in twin: ${_untwinned}")
endif()

# --- 13. OpenMP clauses MSVC accepts --------------------------------------------
# MSVC's OpenMP 2.0 refuses stderr / stdout in a data-sharing clause (they are
# function calls there, not variables: C2059) and a class data member (C3028).
# The first is checked here; for the second, copy members to locals before the
# pragma (KK_chunked.cpp's Stage 2.1 loops).
file(GLOB_RECURSE _omp_srcs "${REPO}/src/kiloklustakwik/src/*.cpp" "${REPO}/src/libklustersshared/src/xcorr/*.cpp"
                            "${REPO}/src/libneurosuite-core/src/*.cpp" "${REPO}/src/ndmanager-plugins/src/*.cpp")
set(_omp_clause_re "(shared|private|firstprivate|lastprivate)\\([^)]*[(, \t](stderr|stdout)[), \t]")
set(_omp_bad "")
foreach(_f IN LISTS _omp_srcs)
    file(READ "${_f}" _c)
    string(REPLACE "\\\n" " " _c "${_c}")                # pragma continuation lines
    if(_c MATCHES "#[ \t]*pragma[ \t]+omp[^\n]*${_omp_clause_re}")
        get_filename_component(_n "${_f}" NAME)
        list(APPEND _omp_bad "${_n}")
    endif()
endforeach()
if(_omp_bad STREQUAL "")
    _ok("OpenMP: no stderr / stdout in a data-sharing clause (MSVC)")
else()
    _no("OpenMP: stderr / stdout in a data-sharing clause, which MSVC rejects: ${_omp_bad}")
endif()
if("#pragma omp parallel for default(none) shared(a, stderr)\n" MATCHES "#[ \t]*pragma[ \t]+omp[^\n]*${_omp_clause_re}")
    _ok("NEGATIVE CONTROL: shared(a, stderr) is caught")
else()
    _no("the OpenMP clause check misses shared(a, stderr)")
endif()

# --- 14. a C file reaches a C++ global only through an extern "C" header ------
# MSVC mangles a C++ global's name (char HelpString[] -> ?HelpString@@3PADA);
# GCC does not, so Linux links either way. A C file that declares the global
# itself ("extern char HelpString[];" in param.c) links on Linux and fails on
# Windows (LNK2019). Such a declaration goes in a header, inside extern "C",
# that the C++ definition includes too.
file(GLOB _kk_c_srcs "${REPO}/src/kiloklustakwik/src/*.c")
set(_c_extern_re "(^|\n)[ \t]*extern[ \t]+[A-Za-z_][^(\n]*;")   # extern, no '(': a variable
set(_c_extern_bad "")
foreach(_f IN LISTS _kk_c_srcs)
    file(READ "${_f}" _c)
    if(_c MATCHES "${_c_extern_re}")
        get_filename_component(_n "${_f}" NAME)
        list(APPEND _c_extern_bad "${_n}")
    endif()
endforeach()
_slurp(_param_h "${REPO}/src/kiloklustakwik/src/param.h")
string(FIND "${_param_h}" "extern \"C\" {" _ec)
string(FIND "${_param_h}" "extern char HelpString[];" _hs)
if(_c_extern_bad STREQUAL "" AND _ec GREATER -1 AND _hs GREATER _ec)
    _ok("KiloKlustaKwik C files declare no global themselves; HelpString is in param.h's extern \"C\" block")
else()
    _no("a C++ global declared outside an extern \"C\" header (MSVC LNK2019): ${_c_extern_bad} param.h:${_ec}/${_hs}")
endif()
if("int argc;\nextern char HelpString[];\n" MATCHES "${_c_extern_re}"
   AND NOT "extern int foo(int x);\n" MATCHES "${_c_extern_re}")
    _ok("NEGATIVE CONTROL: a variable declared extern in a C file is caught; a function is not")
else()
    _no("the C-file extern-variable check is wrong")
endif()

# --- result -----------------------------------------------------------------
list(LENGTH _failed _n)
if(_n GREATER 0)
    message(FATAL_ERROR "${_n} build-system invariant(s) regressed")
endif()
message(STATUS "All build-system invariants hold.")
