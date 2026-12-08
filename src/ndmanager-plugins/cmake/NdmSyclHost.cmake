# NdmSyclHost.cmake — test the programs' SYCL backends without a SYCL compiler.
#
# ndm_sycl_host_twin(<target> <sycl source>...) adds, in a test build
# (NS_BUILD_TESTS) whose compiler is not the oneAPI one, an executable
# <target>_syclhost: <target>'s sources, include directories, definitions and
# libraries, plus the SYCL sources, compiled with USE_SYCL by the ordinary
# compiler against the host stand-in for SYCL (test/sycl_host/sycl/sycl.hpp:
# the "device" is the host, kernels run as loops).  The tests that compare a
# program's GPU path with its CPU path then run on the twin too
# (test/CMakeLists.txt, _ndm_sycl_host_twins), so the backend's host code and
# kernel bodies are checked on every build.  Not installed.
#
# Call it after <target> has all its sources, and only for a CPU build of
# <target> (its sources hold no .cu / Metal / SYCL file).
#
# SPDX-License-Identifier: GPL-3.0-or-later
include_guard(GLOBAL)

set(NDM_SYCL_HOST_DIR   "${CMAKE_CURRENT_LIST_DIR}/../test/sycl_host")
set(NDM_SYCL_COMMON_DIR "${CMAKE_CURRENT_LIST_DIR}/../src/sycl_common")

function(ndm_sycl_host_twin _target)
    if(NOT NS_BUILD_TESTS)
        return()
    endif()
    get_target_property(_srcs ${_target} SOURCES)
    set(_twin ${_target}_syclhost)
    add_executable(${_twin} ${_srcs} ${ARGN})
    target_include_directories(${_twin} BEFORE PRIVATE "${NDM_SYCL_HOST_DIR}")
    target_include_directories(${_twin} PRIVATE "${NDM_SYCL_COMMON_DIR}"
        "$<TARGET_PROPERTY:${_target},INCLUDE_DIRECTORIES>")
    target_compile_definitions(${_twin} PRIVATE USE_SYCL
        "$<TARGET_PROPERTY:${_target},COMPILE_DEFINITIONS>")
    target_compile_features(${_twin} PRIVATE cxx_std_20)
    get_target_property(_libs ${_target} LINK_LIBRARIES)
    if(_libs)
        target_link_libraries(${_twin} PRIVATE ${_libs})
    endif()
endfunction()
