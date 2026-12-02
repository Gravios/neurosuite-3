cmake_minimum_required(VERSION 3.16)

# Compile the canonical Qt-free progressbar.cpp (BlockProgress defrag-style
# stage display) as shared source — not linking the Qt libklustersshared,
# matching process_pca / process_extractspikes.
set(_klustersshared_dir
    "${NDM_NS3_ROOT}/src/libklustersshared/src/klustersshared")

add_executable(process_extractspikes_sdiff
    process_extractspikes_sdiff.cpp
    "${_klustersshared_dir}/progressbar.cpp"
)
target_include_directories(process_extractspikes_sdiff
    PRIVATE "${_klustersshared_dir}"
            "${CMAKE_CURRENT_SOURCE_DIR}/../extractspikes_common")

target_compile_features(process_extractspikes_sdiff PRIVATE cxx_std_20)
target_link_libraries(process_extractspikes_sdiff PRIVATE Neurosuite::core)   # neurofileio .rsf (re-extract at sub-sample times)

# Enable OpenMP if available (parallel group processing).
find_package(OpenMP)
if(OpenMP_CXX_FOUND)
    target_link_libraries(process_extractspikes_sdiff PRIVATE OpenMP::OpenMP_CXX)
    message(STATUS "process_extractspikes_sdiff: OpenMP enabled")
else()
    message(STATUS "process_extractspikes_sdiff: OpenMP not found, single-threaded")
endif()

install(TARGETS process_extractspikes_sdiff
    DESTINATION "${CMAKE_INSTALL_BINDIR}"
)

add_manpage(process_extractspikes_sdiff)
