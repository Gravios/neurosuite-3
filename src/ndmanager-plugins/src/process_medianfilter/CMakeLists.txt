include(CheckLanguage)
check_language(CUDA)
find_package(OpenMP)
ns_gpu_sycl_enabled(_mf_sycl)
set(_mf_cpu_only FALSE)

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
    add_executable(process_medianfilter
        process_medianfilter.cpp
        process_medianfilter_cuda.cu)
    target_compile_definitions(process_medianfilter PRIVATE USE_CUDA)
    set_target_properties(process_medianfilter PROPERTIES
        CUDA_SEPARABLE_COMPILATION ON)
    if(OpenMP_CXX_FOUND)
        target_link_libraries(process_medianfilter PRIVATE OpenMP::OpenMP_CXX)
    endif()
    message(STATUS "process_medianfilter: CUDA build (${CMAKE_CUDA_ARCHITECTURES})")
elseif(USE_HIP AND CMAKE_HIP_COMPILER AND COMMAND ns_gpu_add_cuda_as_hip)
    # AMD GPU (HIP): the CUDA kernel file compiled as HIP, one kernel source for
    # both (ns_gpu_add_cuda_as_hip, cmake/GpuBackends.cmake).
    add_executable(process_medianfilter process_medianfilter.cpp)
    ns_gpu_add_cuda_as_hip(process_medianfilter process_medianfilter_cuda.cu)
    if(OpenMP_CXX_FOUND)
        target_link_libraries(process_medianfilter PRIVATE OpenMP::OpenMP_CXX)
    endif()
    message(STATUS "process_medianfilter: HIP build (${CMAKE_HIP_ARCHITECTURES})")
elseif(TARGET Neurosuite::metal)
    # Apple GPU (Metal), doc/design/metal-backend.md: the kernel source is
    # embedded and compiled at run time; with no Metal device the CPU path runs.
    add_executable(process_medianfilter
        process_medianfilter.cpp
        process_medianfilter_metal.cpp)
    ns_metal_embed(process_medianfilter medianfilter_kernels process_medianfilter.metal)
    target_compile_definitions(process_medianfilter PRIVATE USE_METAL)
    target_link_libraries(process_medianfilter PRIVATE Neurosuite::metal)
    if(OpenMP_CXX_FOUND)
        target_link_libraries(process_medianfilter PRIVATE OpenMP::OpenMP_CXX)
    endif()
    message(STATUS "process_medianfilter: Metal build")
elseif(_mf_sycl)
    # Intel GPU (SYCL, icpx / icx): the kernel file alone is compiled with
    # -fsycl; with no device the CPU path runs.
    add_executable(process_medianfilter process_medianfilter.cpp)
    ns_gpu_add_sycl(process_medianfilter process_medianfilter_sycl.cpp)
    target_include_directories(process_medianfilter PRIVATE "${NDM_SYCL_COMMON_DIR}")
    if(OpenMP_CXX_FOUND)
        target_link_libraries(process_medianfilter PRIVATE OpenMP::OpenMP_CXX)
    endif()
    message(STATUS "process_medianfilter: SYCL build")
else()
    add_executable(process_medianfilter process_medianfilter.cpp)
    set(_mf_cpu_only TRUE)
    if(OpenMP_CXX_FOUND)
        target_link_libraries(process_medianfilter PRIVATE OpenMP::OpenMP_CXX)
        message(STATUS "process_medianfilter: CPU+OpenMP build")
    else()
        message(STATUS "process_medianfilter: CPU single-threaded build")
    endif()
endif()
# Stage progress bar: klustersshared's Qt-free progressbar source, compiled in
# as the other CLI plugins do.
set(_klustersshared_dir "${NDM_NS3_ROOT}/src/libklustersshared/src/klustersshared")
target_sources(process_medianfilter PRIVATE "${_klustersshared_dir}/progressbar.cpp")
target_include_directories(process_medianfilter PRIVATE "${_klustersshared_dir}")
target_compile_features(process_medianfilter PRIVATE cxx_std_20)
if(_mf_cpu_only)
    # The SYCL path against the host stand-in, for the tests (NdmSyclHost.cmake).
    ndm_sycl_host_twin(process_medianfilter process_medianfilter_sycl.cpp)
endif()
install(TARGETS process_medianfilter DESTINATION "${CMAKE_INSTALL_BINDIR}")
add_manpage(process_medianfilter)
