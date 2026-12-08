include(CheckLanguage)
check_language(CUDA)
find_package(OpenMP)
ns_gpu_sycl_enabled(_bw_sycl)
set(_bw_cpu_only FALSE)

if(CMAKE_CUDA_COMPILER)
    enable_language(CUDA)
    set(CMAKE_CUDA_STANDARD          17)
    set(CMAKE_CUDA_STANDARD_REQUIRED ON)
    # In the monorepo the top-level CMakeLists.txt has chosen the architectures
    # (native, the fallback list or -DCMAKE_CUDA_ARCHITECTURES=); keep them.
    # This list is only for a standalone configure of the plugins.
    if(NOT DEFINED NS_GPU_CUDA_ARCH_FALLBACK)
        set(CMAKE_CUDA_ARCHITECTURES     86 89 100 120)
    endif()
    add_executable(process_butterworth
        process_butterworth.cpp
        process_butterworth_cuda.cu)
    target_compile_definitions(process_butterworth PRIVATE USE_CUDA)
    message(STATUS "process_butterworth: CUDA build (${CMAKE_CUDA_ARCHITECTURES})")
elseif(USE_HIP AND CMAKE_HIP_COMPILER AND COMMAND ns_gpu_add_cuda_as_hip)
    # AMD GPU (HIP): the CUDA kernel file compiled as HIP, one kernel source for
    # both (ns_gpu_add_cuda_as_hip, cmake/GpuBackends.cmake).
    add_executable(process_butterworth process_butterworth.cpp)
    ns_gpu_add_cuda_as_hip(process_butterworth process_butterworth_cuda.cu)
    message(STATUS "process_butterworth: HIP build (${CMAKE_HIP_ARCHITECTURES})")
elseif(TARGET Neurosuite::metal)
    # Apple GPU (Metal, single precision), doc/design/metal-backend.md; the
    # kernel is embedded and compiled at run time; no device: the CPU path.
    add_executable(process_butterworth
        process_butterworth.cpp
        process_butterworth_metal.cpp)
    ns_metal_embed(process_butterworth butterworth_kernels process_butterworth.metal)
    target_compile_definitions(process_butterworth PRIVATE USE_METAL)
    target_link_libraries(process_butterworth PRIVATE Neurosuite::metal)
    message(STATUS "process_butterworth: Metal build")
elseif(_bw_sycl)
    # Intel GPU (SYCL, icpx / icx): the kernel file alone is compiled with
    # -fsycl; no device, or no fp64 for -p double: the CPU path.
    add_executable(process_butterworth process_butterworth.cpp)
    ns_gpu_add_sycl(process_butterworth process_butterworth_sycl.cpp)
    target_include_directories(process_butterworth PRIVATE "${NDM_SYCL_COMMON_DIR}")
    message(STATUS "process_butterworth: SYCL build")
else()
    add_executable(process_butterworth process_butterworth.cpp)
    set(_bw_cpu_only TRUE)
    message(STATUS "process_butterworth: CPU build")
endif()
if(OpenMP_CXX_FOUND)
    target_link_libraries(process_butterworth PRIVATE OpenMP::OpenMP_CXX)
endif()
# Stage progress bar: klustersshared's Qt-free progressbar source, compiled in
# as the other CLI plugins do.
set(_klustersshared_dir "${NDM_NS3_ROOT}/src/libklustersshared/src/klustersshared")
target_sources(process_butterworth PRIVATE "${_klustersshared_dir}/progressbar.cpp")
target_include_directories(process_butterworth PRIVATE "${_klustersshared_dir}")
target_compile_features(process_butterworth PRIVATE cxx_std_20)
if(_bw_cpu_only)
    # The SYCL path against the host stand-in, for the tests (NdmSyclHost.cmake).
    ndm_sycl_host_twin(process_butterworth process_butterworth_sycl.cpp)
endif()
install(TARGETS process_butterworth DESTINATION "${CMAKE_INSTALL_BINDIR}")
add_manpage(process_butterworth)
