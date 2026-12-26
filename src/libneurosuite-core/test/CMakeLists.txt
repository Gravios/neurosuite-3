# =============================================================================
# libneurosuite-core unit tests (regression suite)
#
# Self-contained programs (own main(), assert-based).  Built only when
# NS_BUILD_TESTS=ON; run with `ctest` from the build directory.
# =============================================================================
add_executable(core_test_custody_conformance custody_conformance_test.cpp)
target_compile_features(core_test_custody_conformance PRIVATE cxx_std_20)
target_include_directories(core_test_custody_conformance
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
add_test(NAME core_test_custody_conformance
         COMMAND core_test_custody_conformance
                 "${CMAKE_CURRENT_SOURCE_DIR}/custody_vectors.tsv")

# The databank layout (databank.hpp: where a session's files are) against the
# table its Python and bash mirrors run too (databank_conformance_python / _bash).
add_executable(core_test_databank_conformance databank_conformance_test.cpp)
target_compile_features(core_test_databank_conformance PRIVATE cxx_std_20)
target_include_directories(core_test_databank_conformance
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
add_test(NAME core_test_databank_conformance
         COMMAND core_test_databank_conformance
                 "${CMAKE_CURRENT_SOURCE_DIR}/databank_vectors.tsv")

# Signal bases (lineage.hpp: rat01-es1 is session rat01 cleaned) against the table ndm_lineage and
# fiber-kit run too (lineage_conformance_python); and the session lookup that takes a cleaned
# round's parameters from its root (Klusters, NeuroScope).
add_executable(core_test_lineage_conformance lineage_conformance_test.cpp)
target_compile_features(core_test_lineage_conformance PRIVATE cxx_std_20)
target_include_directories(core_test_lineage_conformance
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
add_test(NAME core_test_lineage_conformance
         COMMAND core_test_lineage_conformance
                 "${CMAKE_CURRENT_SOURCE_DIR}/lineage_vectors.tsv")

# databank::findSessionFile: where a file a document names is after its session moved.
add_executable(core_test_databank_find_file databank_find_file_test.cpp)
target_compile_features(core_test_databank_find_file PRIVATE cxx_std_20)
target_include_directories(core_test_databank_find_file
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
add_test(NAME core_test_databank_find_file COMMAND core_test_databank_find_file)

# databank::groupMoves: a units group given another probe moves its directory.
add_executable(core_test_databank_group_moves databank_group_moves_test.cpp)
target_compile_features(core_test_databank_group_moves PRIVATE cxx_std_20)
target_include_directories(core_test_databank_group_moves
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
add_test(NAME core_test_databank_group_moves COMMAND core_test_databank_group_moves)

# .spk int16 waveform I/O + stage-tagged path composition round-trip.  Links the
# library (unlike the header-only custody test) because readSpk/writeSpk/stagePath
# live in neurofileio.cpp.
# Expression form of a custom spatial pattern (channel_expr.hpp, order 6):
# header-only; run against the cross-language vectors (fiber-kit ships a copy).
add_executable(core_test_sdiff_expr sdiff_expr_test.cpp)
target_compile_features(core_test_sdiff_expr PRIVATE cxx_std_20)
target_include_directories(core_test_sdiff_expr
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
add_test(NAME core_test_sdiff_expr
         COMMAND core_test_sdiff_expr "${CMAKE_CURRENT_SOURCE_DIR}/sdiff_expr_vectors.tsv")

# The stderiv transform against the table fiber-kit's fiber_stderiv runs too.
add_executable(core_test_stderiv_vectors stderiv_vectors_test.cpp)
target_compile_features(core_test_stderiv_vectors PRIVATE cxx_std_20)
target_include_directories(core_test_stderiv_vectors
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
add_test(NAME core_test_stderiv_vectors
         COMMAND core_test_stderiv_vectors "${CMAKE_CURRENT_SOURCE_DIR}/stderiv_vectors.tsv")

# Reference files for .wti/.wtf/.wtl/.eap/.tcl (test/golden/), written by the
# C++ writers and read by fiber-kit too; contract.yaml records their hashes.
add_executable(core_test_golden_formats golden_formats_test.cpp)
target_compile_features(core_test_golden_formats PRIVATE cxx_std_20)
target_include_directories(core_test_golden_formats
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
target_link_libraries(core_test_golden_formats PRIVATE Neurosuite::core)
add_test(NAME core_test_golden_formats
         COMMAND core_test_golden_formats "${CMAKE_CURRENT_SOURCE_DIR}/golden")

# Super-sampling (supersample.hpp), the super-sampled cut of spike_extract.hpp and
# the PCA fit (pca_fit.hpp): header-only, no link.
add_executable(core_test_supersample supersample_test.cpp)
target_compile_features(core_test_supersample PRIVATE cxx_std_20)
target_include_directories(core_test_supersample
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
add_test(NAME core_test_supersample COMMAND core_test_supersample)

add_executable(core_test_neurofileio_spk neurofileio_spk_test.cpp)
target_compile_features(core_test_neurofileio_spk PRIVATE cxx_std_20)
target_include_directories(core_test_neurofileio_spk
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
target_link_libraries(core_test_neurofileio_spk PRIVATE Neurosuite::core)
add_test(NAME core_test_neurofileio_spk COMMAND core_test_neurofileio_spk)

# Two-component collision-apply engine (decollide.hpp) — header-only, so no link
# (mirrors the custody conformance test).  The noise-free linear case is exact.
add_executable(core_test_decollide decollide_test.cpp)
target_compile_features(core_test_decollide PRIVATE cxx_std_20)
target_include_directories(core_test_decollide
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
add_test(NAME core_test_decollide COMMAND core_test_decollide)

# Template-class CRUD engine (templateclass.hpp) over the .eap matrix + .tcl
# registry.  Header-only, but links the library for the writeEap/writeTcl +
# readEap/readTcl persistence round-trip.
add_executable(core_test_templateclass templateclass_test.cpp)
target_compile_features(core_test_templateclass PRIVATE cxx_std_20)
target_include_directories(core_test_templateclass
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
target_link_libraries(core_test_templateclass PRIVATE Neurosuite::core)
add_test(NAME core_test_templateclass COMMAND core_test_templateclass)

# Decomp -> .eap bridge (decollide_eap.hpp): maps collision constituents onto the
# membership matrix via .tcl provenance.  Header-only, links the library for the
# growEap/writeEap/writeTcl + readEap/readTcl persistence round-trip.
add_executable(core_test_decollide_eap decollide_eap_test.cpp)
target_compile_features(core_test_decollide_eap PRIVATE cxx_std_20)
target_include_directories(core_test_decollide_eap
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
target_link_libraries(core_test_decollide_eap PRIVATE Neurosuite::core)
add_test(NAME core_test_decollide_eap COMMAND core_test_decollide_eap)

# decollide_fit — a collision row with its partners' fitted templates subtracted,
# the class -> cluster reading of the .eap, and the sparse .spkc that holds the
# corrected rows (readSpkc / writeSpkc in the library).
add_executable(core_test_decollide_fit decollide_fit_test.cpp)
target_compile_features(core_test_decollide_fit PRIVATE cxx_std_20)
target_include_directories(core_test_decollide_fit
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
target_link_libraries(core_test_decollide_fit PRIVATE Neurosuite::core)
add_test(NAME core_test_decollide_fit COMMAND core_test_decollide_fit)

# Native fiber-template port (template_generate.hpp): the LINKED per-unit/class
# median series — drift chunks + energy bins, numpy-matching (median, quantile
# edges, subsample stride, res-frame roll, rint->int16).  Header-only (the pure
# core uses only neurofileio's inline structs), so no link.
add_executable(core_test_template_generate template_generate_test.cpp)
target_compile_features(core_test_template_generate PRIVATE cxx_std_20)
target_include_directories(core_test_template_generate
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
add_test(NAME core_test_template_generate COMMAND core_test_template_generate)

# .wti template index (readWti/writeWti): the version-2 schema bump — the trailing
# `parent` lineage column + the `collision` link kind — and v1/v2 back-compat.
# Links the library (the readers/writers live in neurofileio.cpp).
add_executable(core_test_wti wti_test.cpp)
target_compile_features(core_test_wti PRIVATE cxx_std_20)
target_include_directories(core_test_wti
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
target_link_libraries(core_test_wti PRIVATE Neurosuite::core)
add_test(NAME core_test_wti COMMAND core_test_wti)

# A stage that adds rows keeps only those rows (addedrows.hpp): the index, merge and split of
# .res/.spk/.fet, the alignment of a stage's own full files.  Header-only.
add_executable(core_test_addedrows addedrows_test.cpp)
target_compile_features(core_test_addedrows PRIVATE cxx_std_20)
target_include_directories(core_test_addedrows
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
add_test(NAME core_test_addedrows COMMAND core_test_addedrows)

# The tree of local per-channel PCA spaces (pcatree.hpp): the aligned fit, the file round trip
# and what is refused.  Header-only.
add_executable(core_test_pcatree pcatree_test.cpp)
target_compile_features(core_test_pcatree PRIVATE cxx_std_20)
target_include_directories(core_test_pcatree
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
add_test(NAME core_test_pcatree COMMAND core_test_pcatree)

# The .rsf, the sub-sample part of each spike time (neurofileio): round trip, the files
# refused, the name beside a .res, and the fallback to zero offsets.
add_executable(core_test_rsf rsf_test.cpp)
target_compile_features(core_test_rsf PRIVATE cxx_std_20)
target_link_libraries(core_test_rsf PRIVATE Neurosuite::core)
add_test(NAME core_test_rsf COMMAND core_test_rsf)

# A filtered recording read without its .fil: the stream openSignal() makes from
# the .dat is the filter's output, value for value; what it refuses.
add_executable(core_test_signalfile signalfile_test.cpp)
target_compile_features(core_test_signalfile PRIVATE cxx_std_20)
target_link_libraries(core_test_signalfile PRIVATE Neurosuite::core)
add_test(NAME core_test_signalfile COMMAND core_test_signalfile)

# Running mean/std summaries (running_stats.hpp): the lineage node payload math —
# meanStdOfRecords + the EXACT weighted combine combineMeanStd.  Headline invariant:
# combine(A,B) == summary(A∪B), which is why a node keeps no spikes.  Header-only.
add_executable(core_test_running_stats running_stats_test.cpp)
target_compile_features(core_test_running_stats PRIVATE cxx_std_20)
target_include_directories(core_test_running_stats
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
add_test(NAME core_test_running_stats COMMAND core_test_running_stats)

# extractSpikeWindows reproduces process_extractspikes_stderiv's bytes: windows
# are seeded with the spatial derivative of the sample before them (stderivSeed),
# for every spatial order, across read-buffer boundaries.  Header-only.
add_executable(core_test_spike_extract spike_extract_test.cpp)
target_compile_features(core_test_spike_extract PRIVATE cxx_std_20)
target_include_directories(core_test_spike_extract
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
add_test(NAME core_test_spike_extract COMMAND core_test_spike_extract)

# .nst noise statistics (noise_stats.hpp): random spike-free windows cut through
# extractSpikeWindows (the .spk's own bytes, any transform), robust flat /
# amplitude / energy rejection, mean + covariance; recovery on a synthetic AR(1)
# .fil, rejection of planted transients and a zero gap, and the .nst round trip.
# Header-only.
add_executable(core_test_noise_stats noise_stats_test.cpp)
target_compile_features(core_test_noise_stats PRIVATE cxx_std_20)
target_include_directories(core_test_noise_stats
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
add_test(NAME core_test_noise_stats COMMAND core_test_noise_stats)

# .wtl manual template-linkage sidecar (readWtl/writeWtl + the wtl* view-model
# helpers): the per-node curator lineage (v2 running mean/std/count).  Links the
# library (the readers/writers live in neurofileio.cpp), like the .spk test.
add_executable(core_test_wtl wtl_test.cpp)
target_compile_features(core_test_wtl PRIVATE cxx_std_20)
target_include_directories(core_test_wtl
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
target_link_libraries(core_test_wtl PRIVATE Neurosuite::core)
add_test(NAME core_test_wtl COMMAND core_test_wtl)

# Manual-lineage renderer (template_generate.hpp renderLineage): a .wtl forest ->
# .wti rows + per-variant .wtf, one median per node over its own spike set (no
# binning), with the kind->link mapping, parent row indices and empty placeholders.
# Header-only (uses only the inline median primitives + neurofileio structs), no link.
add_executable(core_test_template_lineage template_lineage_test.cpp)
target_compile_features(core_test_template_lineage PRIVATE cxx_std_20)
target_include_directories(core_test_template_lineage
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
add_test(NAME core_test_template_lineage COMMAND core_test_template_lineage)

# On-disk manual-lineage writer (template_generate.hpp renderLineageToFiles):
# persist a .wtl forest + render it to .wti (v2) + per-variant .wtf on a synthetic
# session.  Links the library (the readers/writers live in neurofileio.cpp).
add_executable(core_test_template_lineage_io template_lineage_io_test.cpp)
target_compile_features(core_test_template_lineage_io PRIVATE cxx_std_20)
target_include_directories(core_test_template_lineage_io
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
target_link_libraries(core_test_template_lineage_io PRIVATE Neurosuite::core)
add_test(NAME core_test_template_lineage_io COMMAND core_test_template_lineage_io)

# Session-wide drift partition + forest re-grain (drift_partition.hpp): the tiling
# of the session into disjoint time regions shared by all classes, split/delete,
# and the re-bin of pooled drift spikes onto a new grain (leaf re-parenting,
# placeholders).  Header-only (neurofileio structs only), so no link.
add_executable(core_test_drift_partition drift_partition_test.cpp)
target_compile_features(core_test_drift_partition PRIVATE cxx_std_20)
target_include_directories(core_test_drift_partition
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
add_test(NAME core_test_drift_partition COMMAND core_test_drift_partition)

# Temporally-restricted projection scope (projectionscope.hpp): cluster->class
# resolution, the union of a class's .wti drift windows, interval merge + the
# in-scope test.  Header-only (builds the structs directly), so no link.
add_executable(core_test_projectionscope projectionscope_test.cpp)
target_compile_features(core_test_projectionscope PRIVATE cxx_std_20)
target_include_directories(core_test_projectionscope
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
add_test(NAME core_test_projectionscope COMMAND core_test_projectionscope)

# neurofileio readers on unusual / corrupt inputs (neurofileio_robust_test.cpp):
# .res text-vs-binary detection + consistency, truncated and crafted headers,
# zero-spike files, malformed .tcl registries.  Links the library.
add_executable(core_test_neurofileio_robust neurofileio_robust_test.cpp)
target_compile_features(core_test_neurofileio_robust PRIVATE cxx_std_20)
target_include_directories(core_test_neurofileio_robust
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
target_link_libraries(core_test_neurofileio_robust PRIVATE Neurosuite::core)
add_test(NAME core_test_neurofileio_robust COMMAND core_test_neurofileio_robust)

# PCAE transform-method enum conformance.  Pins core::Method's integer values and
# its spatialOrder/hasTemporalDiff/methodTag helpers against the shared table; the
# fiber-kit Python mirror runs an identical copy so the cross-repo enum cannot drift.
add_executable(core_test_pca_method_conformance pca_method_conformance_test.cpp)
target_compile_features(core_test_pca_method_conformance PRIVATE cxx_std_20)
target_include_directories(core_test_pca_method_conformance
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
add_test(NAME core_test_pca_method_conformance
         COMMAND core_test_pca_method_conformance
                 "${CMAKE_CURRENT_SOURCE_DIR}/pca_method_vectors.tsv")

# dipsplit.hpp (bimodality gate, PCs, two-way k-means, BIC) on known point sets.
add_executable(core_test_dipsplit dipsplit_test.cpp)
target_compile_features(core_test_dipsplit PRIVATE cxx_std_20)
target_include_directories(core_test_dipsplit PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
add_test(NAME core_test_dipsplit COMMAND core_test_dipsplit)

# The multitaper spectral library (Neurosuite::spectral): DPSS tapers, FFT,
# PSD and spectrogram, whitening, decimation, the chunk cache, colormap and
# the time-window mapping, against analytic and reference values.  Moved from
# neuroscope (it was neuroscope_spectral_selftest), so it runs without Qt.
add_executable(core_test_spectral spectral_selftest.cpp)
target_link_libraries(core_test_spectral PRIVATE Neurosuite::spectral)
add_test(NAME core_test_spectral COMMAND core_test_spectral)

# The Apple GPU (Metal) context, Neurosuite::metal (macOS with USE_METAL only):
# run-time kernel compilation, the pipeline cache, shared buffers, dispatch,
# threadgroup memory, atomics and compile errors.  SKIPPED without a device.
if(TARGET Neurosuite::metal)
    add_executable(core_test_metal metal_selftest.cpp)
    target_link_libraries(core_test_metal PRIVATE Neurosuite::metal)
    ns_metal_embed(core_test_metal metal_selftest_kernels metal_selftest.metal)
    add_test(NAME core_test_metal COMMAND core_test_metal)
    set_tests_properties(core_test_metal PROPERTIES SKIP_REGULAR_EXPRESSION "SKIPPED")
    # NS_DISABLE_METAL makes MetalContext report no device, so the same test
    # must take its no-device branch (and pass) whatever the machine has.
    add_test(NAME core_test_metal_disabled COMMAND core_test_metal)
    set_tests_properties(core_test_metal_disabled PROPERTIES
        ENVIRONMENT "NS_DISABLE_METAL=1"
        PASS_REGULAR_EXPRESSION "SKIPPED: no Metal device")
endif()

# tsne_embed.hpp and oblique_embed.hpp (Klusters' feature-view presentations)
# on clouds with known structure.  OpenMP when found, as Klusters builds them.
add_executable(core_test_embed embed_test.cpp)
target_compile_features(core_test_embed PRIVATE cxx_std_20)
target_include_directories(core_test_embed PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
find_package(OpenMP QUIET COMPONENTS CXX)
if(OpenMP_CXX_FOUND)
    target_link_libraries(core_test_embed PRIVATE OpenMP::OpenMP_CXX)
endif()
add_test(NAME core_test_embed COMMAND core_test_embed)

# waveformiou.hpp and mergerecommend.hpp (Klusters' merge recommendations).
add_executable(core_test_merge merge_test.cpp)
target_compile_features(core_test_merge PRIVATE cxx_std_20)
target_include_directories(core_test_merge PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
add_test(NAME core_test_merge COMMAND core_test_merge)

# watershed2d.hpp on clouds with a known number of density basins.
add_executable(core_test_watershed2d watershed2d_test.cpp)
target_compile_features(core_test_watershed2d PRIVATE cxx_std_20)
target_include_directories(core_test_watershed2d PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
add_test(NAME core_test_watershed2d COMMAND core_test_watershed2d)

# contract.yaml (repository root) against version_contract.hpp, and the format
# writers and readers against the versions it names.
add_executable(core_test_contract contract_test.cpp)
target_compile_features(core_test_contract PRIVATE cxx_std_20)
target_include_directories(core_test_contract PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
target_link_libraries(core_test_contract PRIVATE Neurosuite::core)
add_test(NAME core_test_contract
         COMMAND core_test_contract "${CMAKE_CURRENT_SOURCE_DIR}/../../../contract.yaml")

# Run the Python mirror (ndm_resolve_io) against the SAME vectors, so the C++
# and Python implementations are kept in lock-step by `ctest`.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME custody_conformance_python
             COMMAND ${Python3_EXECUTABLE}
                     "${CMAKE_CURRENT_SOURCE_DIR}/../../ndmanager-plugins/test/test_custody_conformance.py")
    add_test(NAME lineage_conformance_python
             COMMAND ${Python3_EXECUTABLE}
                     "${CMAKE_CURRENT_SOURCE_DIR}/../../ndmanager-plugins/test/test_lineage_conformance.py"
                     "${CMAKE_CURRENT_SOURCE_DIR}/lineage_vectors.tsv")
    add_test(NAME databank_conformance_python
             COMMAND ${Python3_EXECUTABLE}
                     "${CMAKE_CURRENT_SOURCE_DIR}/../../ndmanager-plugins/test/test_databank_conformance.py"
                     "${CMAKE_CURRENT_SOURCE_DIR}/databank_vectors.tsv")
endif()

# Run the bash mirror (ndm_custody) against the SAME vectors, completing the
# three-language lock-step (C++ / Python / bash) enforced by `ctest`.
find_program(BASH_PROGRAM bash)
if(BASH_PROGRAM)
    add_test(NAME custody_conformance_bash
             COMMAND ${BASH_PROGRAM}
                     "${CMAKE_CURRENT_SOURCE_DIR}/../../ndmanager-plugins/test/test_custody_conformance.sh"
                     "${CMAKE_CURRENT_SOURCE_DIR}/custody_vectors.tsv")
    add_test(NAME databank_conformance_bash
             COMMAND ${BASH_PROGRAM}
                     "${CMAKE_CURRENT_SOURCE_DIR}/../../ndmanager-plugins/test/test_databank_conformance.sh"
                     "${CMAKE_CURRENT_SOURCE_DIR}/databank_vectors.tsv")
endif()

# The vector tables above are shared, byte for byte, with fiber-kit, and
# contract.yaml records their hashes.  core_shared_contract always checks the
# tables against those hashes; given a fiber-kit checkout
# (-DNS_FIBER_KIT_ROOT=/path/to/fiber-kit) it also compares the two copies and
# the two contract.yaml files.  CI checks fiber-kit out next to this repository.
set(NS_FIBER_KIT_ROOT "" CACHE PATH
    "fiber-kit checkout core_shared_contract compares against (empty: local checks only)")
# neurobox ships a subset of the tables (its contract.yaml lists them):
# -DNS_NEUROBOX_ROOT=/path/to/neurobox compares those too.
set(NS_NEUROBOX_ROOT "" CACHE PATH
    "neurobox checkout core_shared_contract compares against (empty: not compared)")
if(Python3_Interpreter_FOUND)
    add_test(NAME core_shared_contract
             COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/test_shared_contract.py")
    set(_ns_contract_env "")
    if(NS_FIBER_KIT_ROOT)
        list(APPEND _ns_contract_env "FK_ROOT=${NS_FIBER_KIT_ROOT}")
    endif()
    if(NS_NEUROBOX_ROOT)
        list(APPEND _ns_contract_env "NB_ROOT=${NS_NEUROBOX_ROOT}")
    endif()
    if(_ns_contract_env)
        set_tests_properties(core_shared_contract PROPERTIES
            ENVIRONMENT "${_ns_contract_env}")
    endif()
endif()

# Every core header must compile inside a Qt translation unit, where Qt defines
# emit, signals, slots, foreach and forever as macros (an identifier named emit
# broke the Klusters build once).  The test TU defines them the way Qt does and
# includes every header; it is generated, so a new header is covered without
# editing this file.
file(GLOB _core_headers CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/../src/neurosuite/core/*.h"
     "${CMAKE_CURRENT_SOURCE_DIR}/../src/neurosuite/core/*.hpp"
     "${CMAKE_CURRENT_SOURCE_DIR}/../src/neurosuite/spectral/*.h")
set(_qtkw_src "${CMAKE_CURRENT_BINARY_DIR}/qt_keywords_test.cpp")
set(_qtkw "// generated by libneurosuite-core/test/CMakeLists.txt\n#define emit\n#define signals public\n#define slots\n#define foreach for\n#define forever for (;;)\n")
foreach(_h IN LISTS _core_headers)
    get_filename_component(_n "${_h}" NAME)
    get_filename_component(_d "${_h}" DIRECTORY)
    get_filename_component(_d "${_d}" NAME)
    string(APPEND _qtkw "#include <neurosuite/${_d}/${_n}>\n")
endforeach()
string(APPEND _qtkw "int main() { return 0; }\n")
file(GENERATE OUTPUT "${_qtkw_src}" CONTENT "${_qtkw}")
add_executable(core_test_qt_keywords "${_qtkw_src}")
target_compile_features(core_test_qt_keywords PRIVATE cxx_std_20)
target_include_directories(core_test_qt_keywords PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
add_test(NAME core_test_qt_keywords COMMAND core_test_qt_keywords)

# mappedfile.hpp + fileio64.hpp: whole-file read-only mapping and 64-bit file
# positions / sizes, the portable layer under the processing programs.
# fileio64 is header-only; MappedFile lives in the library (no <windows.h> in
# the header).
add_executable(core_test_mappedfile mappedfile_test.cpp)
target_compile_features(core_test_mappedfile PRIVATE cxx_std_20)
target_include_directories(core_test_mappedfile PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
target_link_libraries(core_test_mappedfile PRIVATE Neurosuite::core)
add_test(NAME core_test_mappedfile COMMAND core_test_mappedfile)

# stagetimer.hpp: the processing programs' timing line.  Header-only.
add_executable(core_test_stagetimer stagetimer_test.cpp)
target_compile_features(core_test_stagetimer PRIVATE cxx_std_20)
target_include_directories(core_test_stagetimer PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
add_test(NAME core_test_stagetimer COMMAND core_test_stagetimer)

# fileops.hpp: replacing a file (also over an existing one, which std::rename
# refuses on Windows), flushing to disk, the process id.  Header-only.
add_executable(core_test_fileops fileops_test.cpp)
target_compile_features(core_test_fileops PRIVATE cxx_std_20)
target_include_directories(core_test_fileops PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
add_test(NAME core_test_fileops COMMAND core_test_fileops)
