include(CheckLanguage)
check_language(CUDA)
ns_gpu_sycl_enabled(_mt_sycl)
set(_mt_cpu_only FALSE)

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
    add_executable(process_medianthreshold
        process_medianthreshold.cpp
        process_medianthreshold_cuda.cu)
    target_compile_definitions(process_medianthreshold PRIVATE USE_CUDA)
    set_target_properties(process_medianthreshold PROPERTIES
        CUDA_SEPARABLE_COMPILATION ON)
    message(STATUS "process_medianthreshold: CUDA build (${CMAKE_CUDA_ARCHITECTURES})")
elseif(USE_HIP AND CMAKE_HIP_COMPILER AND COMMAND ns_gpu_add_cuda_as_hip)
    # AMD GPU (HIP): the CUDA kernel file compiled as HIP, one kernel source for
    # both (ns_gpu_add_cuda_as_hip, cmake/GpuBackends.cmake).
    add_executable(process_medianthreshold process_medianthreshold.cpp)
    ns_gpu_add_cuda_as_hip(process_medianthreshold process_medianthreshold_cuda.cu)
    message(STATUS "process_medianthreshold: HIP build (${CMAKE_HIP_ARCHITECTURES})")
elseif(TARGET Neurosuite::metal)
    # Apple GPU (Metal), doc/design/metal-backend.md.  The kernel source is
    # embedded and compiled at run time; with no Metal device at run time the
    # program uses its CPU path.
    add_executable(process_medianthreshold
        process_medianthreshold.cpp
        process_medianthreshold_metal.cpp)
    ns_metal_embed(process_medianthreshold medianthreshold_kernels process_medianthreshold.metal)
    target_compile_definitions(process_medianthreshold PRIVATE USE_METAL)
    target_link_libraries(process_medianthreshold PRIVATE Neurosuite::metal)
    message(STATUS "process_medianthreshold: Metal build")
elseif(_mt_sycl)
    # Intel GPU (SYCL, icpx / icx): the kernel file alone is compiled with
    # -fsycl; with no device the program uses its CPU path.
    add_executable(process_medianthreshold process_medianthreshold.cpp)
    ns_gpu_add_sycl(process_medianthreshold process_medianthreshold_sycl.cpp)
    target_include_directories(process_medianthreshold PRIVATE "${NDM_SYCL_COMMON_DIR}")
    message(STATUS "process_medianthreshold: SYCL build")
else()
    add_executable(process_medianthreshold process_medianthreshold.cpp)
    set(_mt_cpu_only TRUE)
    message(STATUS "process_medianthreshold: CPU build")
endif()
target_compile_features(process_medianthreshold PRIVATE cxx_std_20)
target_link_libraries(process_medianthreshold PRIVATE Neurosuite::core)   # signalfile: a recording without its .fil
if(_mt_cpu_only)
    # The SYCL path against the host stand-in, for the tests (NdmSyclHost.cmake).
    ndm_sycl_host_twin(process_medianthreshold process_medianthreshold_sycl.cpp)
endif()
install(TARGETS process_medianthreshold DESTINATION "${CMAKE_INSTALL_BINDIR}")
add_manpage(process_medianthreshold)

# The Metal path against the CPU path's median, exactly (SKIPPED without a
# Metal device).
if(NS_BUILD_TESTS AND TARGET Neurosuite::metal AND NOT CMAKE_CUDA_COMPILER)
    add_executable(process_medianthreshold_metal_test
        process_medianthreshold_gpu_test.cpp
        process_medianthreshold_metal.cpp)
    ns_metal_embed(process_medianthreshold_metal_test medianthreshold_kernels process_medianthreshold.metal)
    target_compile_features(process_medianthreshold_metal_test PRIVATE cxx_std_20)
    target_link_libraries(process_medianthreshold_metal_test PRIVATE Neurosuite::metal)
    add_test(NAME ndm_test_medianthreshold_metal COMMAND process_medianthreshold_metal_test)
    set_tests_properties(ndm_test_medianthreshold_metal PROPERTIES
        SKIP_REGULAR_EXPRESSION "SKIPPED" LABELS "ndmanager-plugins")
endif()

# The SYCL path against the CPU path's median, exactly: built with DPC++ in a
# SYCL build (SKIPPED without a GPU), else against the host stand-in.
if(NS_BUILD_TESTS AND (_mt_sycl OR _mt_cpu_only))
    add_executable(process_medianthreshold_sycl_test process_medianthreshold_gpu_test.cpp)
    target_include_directories(process_medianthreshold_sycl_test PRIVATE "${NDM_SYCL_COMMON_DIR}")
    if(_mt_sycl)
        ns_gpu_add_sycl(process_medianthreshold_sycl_test process_medianthreshold_sycl.cpp)
    else()
        target_sources(process_medianthreshold_sycl_test PRIVATE process_medianthreshold_sycl.cpp)
        target_include_directories(process_medianthreshold_sycl_test BEFORE PRIVATE "${NDM_SYCL_HOST_DIR}")
        target_compile_definitions(process_medianthreshold_sycl_test PRIVATE USE_SYCL)
    endif()
    target_compile_features(process_medianthreshold_sycl_test PRIVATE cxx_std_20)
    add_test(NAME ndm_test_medianthreshold_sycl COMMAND process_medianthreshold_sycl_test)
    set_tests_properties(ndm_test_medianthreshold_sycl PROPERTIES
        SKIP_REGULAR_EXPRESSION "SKIPPED" LABELS "ndmanager-plugins")
endif()
