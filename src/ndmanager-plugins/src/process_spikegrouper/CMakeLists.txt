include(CheckLanguage)
check_language(CUDA)
find_package(OpenMP)
ns_gpu_sycl_enabled(_sg_sycl)
set(_sg_cpu_only FALSE)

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
    add_executable(process_spikegrouper
        process_spikegrouper.cpp
        process_spikegrouper_cuda.cu)
    target_compile_definitions(process_spikegrouper PRIVATE USE_CUDA)
    set_target_properties(process_spikegrouper PROPERTIES
        CUDA_SEPARABLE_COMPILATION ON)
    if(OpenMP_CXX_FOUND)
        target_link_libraries(process_spikegrouper PRIVATE OpenMP::OpenMP_CXX)
    endif()
    message(STATUS "process_spikegrouper: CUDA build (${CMAKE_CUDA_ARCHITECTURES})")
elseif(USE_HIP AND CMAKE_HIP_COMPILER AND COMMAND ns_gpu_add_cuda_as_hip)
    # AMD GPU (HIP): the CUDA kernel file compiled as HIP, one kernel source for
    # both (ns_gpu_add_cuda_as_hip, cmake/GpuBackends.cmake).
    add_executable(process_spikegrouper process_spikegrouper.cpp)
    ns_gpu_add_cuda_as_hip(process_spikegrouper process_spikegrouper_cuda.cu)
    if(OpenMP_CXX_FOUND)
        target_link_libraries(process_spikegrouper PRIVATE OpenMP::OpenMP_CXX)
    endif()
    message(STATUS "process_spikegrouper: HIP build (${CMAKE_HIP_ARCHITECTURES})")
elseif(TARGET Neurosuite::metal)
    # Apple GPU (Metal), doc/design/metal-backend.md: noise medians and
    # coincidence counts on the GPU; no device at run time: the CPU path.
    add_executable(process_spikegrouper
        process_spikegrouper.cpp
        process_spikegrouper_metal.cpp)
    ns_metal_embed(process_spikegrouper spikegrouper_kernels process_spikegrouper.metal)
    target_compile_definitions(process_spikegrouper PRIVATE USE_METAL)
    target_link_libraries(process_spikegrouper PRIVATE Neurosuite::metal)
    if(OpenMP_CXX_FOUND)
        target_link_libraries(process_spikegrouper PRIVATE OpenMP::OpenMP_CXX)
    endif()
    message(STATUS "process_spikegrouper: Metal build")
elseif(_sg_sycl)
    # Intel GPU (SYCL, icpx / icx): noise medians and coincidence counts, as
    # with Metal; the kernel file alone is compiled with -fsycl.
    add_executable(process_spikegrouper process_spikegrouper.cpp)
    ns_gpu_add_sycl(process_spikegrouper process_spikegrouper_sycl.cpp)
    target_include_directories(process_spikegrouper PRIVATE "${NDM_SYCL_COMMON_DIR}")
    if(OpenMP_CXX_FOUND)
        target_link_libraries(process_spikegrouper PRIVATE OpenMP::OpenMP_CXX)
    endif()
    message(STATUS "process_spikegrouper: SYCL build")
else()
    add_executable(process_spikegrouper process_spikegrouper.cpp)
    set(_sg_cpu_only TRUE)
    if(OpenMP_CXX_FOUND)
        target_link_libraries(process_spikegrouper PRIVATE OpenMP::OpenMP_CXX)
        message(STATUS "process_spikegrouper: CPU+OpenMP build")
    else()
        message(STATUS "process_spikegrouper: CPU single-threaded build")
    endif()
endif()
target_compile_features(process_spikegrouper PRIVATE cxx_std_20)
target_link_libraries(process_spikegrouper PRIVATE Neurosuite::core)   # signalfile: a recording without its .fil
if(_sg_cpu_only)
    # The SYCL path against the host stand-in, for the tests (NdmSyclHost.cmake).
    ndm_sycl_host_twin(process_spikegrouper process_spikegrouper_sycl.cpp)
endif()
install(TARGETS process_spikegrouper DESTINATION "${CMAKE_INSTALL_BINDIR}")

# The Metal helpers against the CPU path's rules, exactly (SKIPPED without a
# Metal device).
if(NS_BUILD_TESTS AND TARGET Neurosuite::metal AND NOT CMAKE_CUDA_COMPILER)
    add_executable(process_spikegrouper_metal_test
        process_spikegrouper_gpu_test.cpp
        process_spikegrouper_metal.cpp)
    ns_metal_embed(process_spikegrouper_metal_test spikegrouper_kernels process_spikegrouper.metal)
    target_compile_features(process_spikegrouper_metal_test PRIVATE cxx_std_20)
    target_link_libraries(process_spikegrouper_metal_test PRIVATE Neurosuite::metal)
    add_test(NAME ndm_test_spikegrouper_metal COMMAND process_spikegrouper_metal_test)
    set_tests_properties(ndm_test_spikegrouper_metal PROPERTIES
        SKIP_REGULAR_EXPRESSION "SKIPPED" LABELS "ndmanager-plugins")
endif()

# The SYCL helpers against the CPU path's rules, exactly: built with DPC++ in a
# SYCL build (SKIPPED without a GPU), else against the host stand-in.
if(NS_BUILD_TESTS AND (_sg_sycl OR _sg_cpu_only))
    add_executable(process_spikegrouper_sycl_test process_spikegrouper_gpu_test.cpp)
    target_include_directories(process_spikegrouper_sycl_test PRIVATE "${NDM_SYCL_COMMON_DIR}")
    if(_sg_sycl)
        ns_gpu_add_sycl(process_spikegrouper_sycl_test process_spikegrouper_sycl.cpp)
    else()
        target_sources(process_spikegrouper_sycl_test PRIVATE process_spikegrouper_sycl.cpp)
        target_include_directories(process_spikegrouper_sycl_test BEFORE PRIVATE "${NDM_SYCL_HOST_DIR}")
        target_compile_definitions(process_spikegrouper_sycl_test PRIVATE USE_SYCL)
    endif()
    target_compile_features(process_spikegrouper_sycl_test PRIVATE cxx_std_20)
    add_test(NAME ndm_test_spikegrouper_sycl COMMAND process_spikegrouper_sycl_test)
    set_tests_properties(ndm_test_spikegrouper_sycl PROPERTIES
        SKIP_REGULAR_EXPRESSION "SKIPPED" LABELS "ndmanager-plugins")
endif()
