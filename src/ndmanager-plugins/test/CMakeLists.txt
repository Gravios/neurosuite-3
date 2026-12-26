# =============================================================================
# ndmanager-plugins script tests (NS_BUILD_TESTS=ON).
#
# Every test_*.py and test_*.sh here is a self-contained program that exits
# non-zero on failure and prints "SKIPPED" when something it needs is missing.
# Each one is registered as ndm_test_<name>.  The ones that cross-check C++
# binaries get their paths from the build, so under ctest they test this build's
# binaries, not whatever is on PATH.
#
# test_custody_conformance.{py,sh} and test_databank_conformance.{py,sh} are
# registered by libneurosuite-core (custody_conformance_python / _bash,
# databank_conformance_python / _bash) next to the vector table they check.
# =============================================================================
find_package(Python3 COMPONENTS Interpreter)
find_program(NDM_TEST_BASH bash)

file(GLOB _ndm_tests CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/test_*.py"
     "${CMAKE_CURRENT_SOURCE_DIR}/test_*.sh")
list(FILTER _ndm_tests EXCLUDE REGEX "test_(custody|databank)_conformance\\.(py|sh)$")

# test script -> the binaries it cross-checks (environment variable, target pairs)
set(_ndm_bin_test_adapt_format PROCESS_REASSIGNSPIKES_BIN process_reassignspikes)
set(_ndm_bin_test_plx2dat      PROCESS_PLXCONVERT_BIN     process_plxconvert)
set(_ndm_bin_test_pipeline_designer_roundtrip NDMANAGER_BIN ndmanager)
set(_ndm_bin_test_extractemg_trace_highpass PROCESS_EXTRACTEMG_BIN process_extractemg)
set(_ndm_bin_test_extractemg_uniform_start PROCESS_EXTRACTEMG_BIN process_extractemg)
set(_ndm_bin_test_extractemg_spikes PROCESS_EXTRACTEMG_BIN process_extractemg)
set(_ndm_bin_test_extractemg_bands PROCESS_EXTRACTEMG_BIN process_extractemg)
set(_ndm_bin_test_session_creators_databank PROCESS_AOMCONVERT_BIN process_aomconvert)
set(_ndm_bin_test_subset_pca   PROCESS_PCA_BIN            process_pca)
set(_ndm_bin_test_pca_window_args PROCESS_PCA_BIN        process_pca)
set(_ndm_bin_test_shadowcluster_ref_res PROCESS_SHADOWCLUSTER_BIN process_shadowcluster)
set(_ndm_bin_test_resample_verbose PROCESS_RESAMPLE_BIN process_resample)
set(_ndm_bin_test_spikegrouper_bad_channel PROCESS_SPIKEGROUPER_BIN process_spikegrouper)
set(_ndm_bin_test_pca_stdin    PROCESS_PCA_BIN            process_pca)
set(_ndm_bin_test_medianthreshold_input PROCESS_MEDIANTHRESHOLD_BIN process_medianthreshold)
set(_ndm_bin_test_medianfilter PROCESS_MEDIANFILTER_BIN  process_medianfilter)
set(_ndm_bin_test_write_errors
    PROCESS_PCA_BIN                   process_pca
    PROCESS_MEDIANFILTER_BIN          process_medianfilter
    PROCESS_MERGEFEATURES_BIN         process_mergefeatures)
set(_ndm_bin_test_butterworth PROCESS_BUTTERWORTH_BIN  process_butterworth)
set(_ndm_bin_test_extract_alignment
    PROCESS_EXTRACTSPIKES_BIN         process_extractspikes
    PROCESS_EXTRACTSPIKES_SDIFF_BIN   process_extractspikes_sdiff
    PROCESS_EXTRACTSPIKES_STDERIV_BIN process_extractspikes_stderiv)
set(_ndm_bin_test_extract_noise
    PROCESS_EXTRACTSPIKES_BIN         process_extractspikes
    PROCESS_EXTRACTSPIKES_SDIFF_BIN   process_extractspikes_sdiff
    PROCESS_EXTRACTSPIKES_STDERIV_BIN process_extractspikes_stderiv)
set(_ndm_bin_test_steps_units_layout
    PROCESS_EXTRACTSPIKES_BIN         process_extractspikes
    PROCESS_EXTRACTSPIKES_SDIFF_BIN   process_extractspikes_sdiff
    PROCESS_EXTRACTSPIKES_STDERIV_BIN process_extractspikes_stderiv
    PROCESS_PCA_BIN                   process_pca
    PROCESS_MERGEFEATURES_BIN         process_mergefeatures
    PROCESS_PCA_STDERIV_BIN           process_pca_stderiv
    PROCESS_MEDIANTHRESHOLD_BIN       process_medianthreshold
    PROCESS_ALIGNSPIKES_BIN           process_alignspikes
    PROCESS_REFEATURIZE_BIN           process_refeaturize
    PROCESS_SPIKECLEANER_BIN          process_spikecleaner
    PROCESS_DENOISEUNIFORM_BIN        process_denoiseuniform
    PROCESS_MEDIANFILTER_BIN          process_medianfilter
    PROCESS_DRIFTTRACKER_BIN          process_drifttracker
    PROCESS_PCA_MULTICHANNEL_BIN      process_pca_multichannel
    KILOKLUSTAKWIK_BIN                KiloKlustaKwik_cpu)
set(_ndm_bin_test_signal_fallback
    PROCESS_BUTTERWORTH_BIN           process_butterworth
    PROCESS_MEDIANTHRESHOLD_BIN       process_medianthreshold
    PROCESS_EXTRACTSPIKES_BIN         process_extractspikes
    PROCESS_EXTRACTSPIKES_SDIFF_BIN   process_extractspikes_sdiff
    PROCESS_EXTRACTSPIKES_STDERIV_BIN process_extractspikes_stderiv
    PROCESS_ALIGNSPIKES_BIN           process_alignspikes
    PROCESS_SPIKEGROUPER_BIN          process_spikegrouper)
set(_ndm_bin_test_stripdat_place
    PROCESS_EXTRACTSPIKES_BIN         process_extractspikes)
set(_ndm_bin_test_recenter_top_channels
    PROCESS_EXTRACTSPIKES_STDERIV_BIN process_extractspikes_stderiv)
set(_ndm_bin_test_extract_rsf
    PROCESS_EXTRACTSPIKES_BIN         process_extractspikes
    PROCESS_EXTRACTSPIKES_SDIFF_BIN   process_extractspikes_sdiff
    PROCESS_EXTRACTSPIKES_STDERIV_BIN process_extractspikes_stderiv)
set(_ndm_bin_test_extract_supersample
    PROCESS_EXTRACTSPIKES_BIN         process_extractspikes
    PROCESS_EXTRACTSPIKES_SDIFF_BIN   process_extractspikes_sdiff
    PROCESS_EXTRACTSPIKES_STDERIV_BIN process_extractspikes_stderiv
    PROCESS_PCA_BIN                   process_pca
    PROCESS_MERGEFEATURES_BIN         process_mergefeatures
    PROCESS_PCA_STDERIV_BIN           process_pca_stderiv)

foreach(_t IN LISTS _ndm_tests)
    get_filename_component(_name "${_t}" NAME_WE)
    get_filename_component(_ext  "${_t}" EXT)
    string(REGEX REPLACE "^test_" "" _short "${_name}")
    if(_ext STREQUAL ".py")
        if(NOT Python3_Interpreter_FOUND)
            continue()
        endif()
        set(_cmd ${Python3_EXECUTABLE} "${_t}")
    else()
        if(NOT NDM_TEST_BASH)
            continue()
        endif()
        set(_cmd ${NDM_TEST_BASH} "${_t}")
    endif()
    add_test(NAME ndm_test_${_short} COMMAND ${_cmd}
             WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(ndm_test_${_short} PROPERTIES
        SKIP_REGULAR_EXPRESSION "SKIPPED"
        LABELS "ndmanager-plugins")
    if(DEFINED _ndm_bin_${_name})
        set(_pairs ${_ndm_bin_${_name}})          # variable, target, variable, target ...
        while(_pairs)
            list(POP_FRONT _pairs _var _target)
            # Evaluated when the build is generated, so a target of a subproject added after
            # this one (KiloKlustaKwik_cpu) counts too; absent, the variable is left unset.
            set_property(TEST ndm_test_${_short} APPEND PROPERTY
                ENVIRONMENT "$<$<TARGET_EXISTS:${_target}>:${_var}=$<TARGET_FILE:${_target}>>")
        endwhile()
    endif()
endforeach()

# The SYCL backends against the host stand-in (cmake/NdmSyclHost.cmake): the
# GPU-against-CPU tests run again on the <program>_syclhost twins, which exist
# in a build whose compiler is not the oneAPI one.  test name, variable, twin.
set(_ndm_sycl_host_twins
    test_butterworth   PROCESS_BUTTERWORTH_BIN  process_butterworth_syclhost
    test_medianfilter  PROCESS_MEDIANFILTER_BIN process_medianfilter_syclhost
    test_medianthreshold_input PROCESS_MEDIANTHRESHOLD_BIN process_medianthreshold_syclhost
    test_spikegrouper_bad_channel PROCESS_SPIKEGROUPER_BIN process_spikegrouper_syclhost
    test_decomposecollisions_gpu PROCESS_DECOMPOSECOLLISIONS_BIN process_decomposecollisions_cpu_syclhost)
set(_ndm_sycl_host_env "")
while(_ndm_sycl_host_twins)
    list(POP_FRONT _ndm_sycl_host_twins _name _var _twin)
    if(NOT TARGET ${_twin} OR NOT Python3_Interpreter_FOUND)
        continue()
    endif()
    string(REGEX REPLACE "^test_" "" _short "${_name}")
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_name}.py")
        set(_cmd ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/${_name}.py")
    elseif(NDM_TEST_BASH)
        set(_cmd ${NDM_TEST_BASH} "${CMAKE_CURRENT_SOURCE_DIR}/${_name}.sh")
    else()
        continue()
    endif()
    add_test(NAME ndm_test_${_short}_syclhost COMMAND ${_cmd}
             WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(ndm_test_${_short}_syclhost PROPERTIES
        ENVIRONMENT "${_var}=$<TARGET_FILE:${_twin}>"
        SKIP_REGULAR_EXPRESSION "SKIPPED"
        LABELS "ndmanager-plugins")
    string(TOUPPER "${_twin}" _tv)
    list(APPEND _ndm_sycl_host_env "${_tv}_BIN=$<TARGET_FILE:${_twin}>")
endwhile()
# test_decomposecollisions_gpu.py: the GPU build when there is one (CUDA or
# SYCL), else the CPU build (where --gpu 1 runs on the CPU too).
if(TEST ndm_test_decomposecollisions_gpu)
    if(TARGET process_decomposecollisions)
        set(_pdc_bin process_decomposecollisions)
    else()
        set(_pdc_bin process_decomposecollisions_cpu)
    endif()
    set_property(TEST ndm_test_decomposecollisions_gpu APPEND PROPERTY
        ENVIRONMENT "PROCESS_DECOMPOSECOLLISIONS_BIN=$<TARGET_FILE:${_pdc_bin}>")
endif()

# test_sycl_host_fallbacks.py: the twins with no GPU, and with no fp64.
if(_ndm_sycl_host_env)
    set_property(TEST ndm_test_sycl_host_fallbacks APPEND PROPERTY ENVIRONMENT ${_ndm_sycl_host_env})
endif()
