# =============================================================================
# klusters unit tests (regression suite)
#
# Header-only tests for the SpikeAssignment sparse-set store, the
# SelectionGrid2D spatial index, and the PCA row-projection kernel.  Built only when NS_BUILD_TESTS=ON; run with
# `ctest`.  No Qt dependency — these exercise the Qt-free data structures.
# =============================================================================
set(_klu_src "${CMAKE_CURRENT_SOURCE_DIR}/../src")
# The sources are in one subdirectory per layer and include one another by bare file
# name: a test that includes them needs every subdirectory on its include path.
set(_klu_inc "${_klu_src}")
foreach(_d app document data views jobs compute dialogs prefs)
    list(APPEND _klu_inc "${_klu_src}/${_d}")
endforeach()
set(_shared  "${CMAKE_CURRENT_SOURCE_DIR}/../../libklustersshared/src/klustersshared")

add_executable(klusters_test_selectiongrid2d selectiongrid2d_test.cpp)
add_executable(klusters_test_spikeassignment spikeassignment_test.cpp)
add_executable(klusters_test_pcarowprojection pcarowprojection_test.cpp)
add_executable(klusters_test_burstfollowers burstfollowers_test.cpp)
add_executable(klusters_test_corecut corecut_test.cpp)
add_executable(klusters_test_waveformquality waveformquality_test.cpp)
add_executable(klusters_test_residualtwins residualtwins_test.cpp)
add_executable(klusters_test_duplicatespikes duplicatespikes_test.cpp)
add_executable(klusters_test_resorder resorder_test.cpp)

set(_core "${CMAKE_CURRENT_SOURCE_DIR}/../../libneurosuite-core/src")
# Input binding core now lives in libklustersshared (moved there in the neuroscope
# input-overhaul S0).  The three input unit tests still compile its Qt-light sources
# directly (standalone, no libklustersshared link), so they point at the new location
# and define KLUSTERSSHARED_STATICLIB to neutralise the export macro in a direct build.
set(_shared_root "${CMAKE_CURRENT_SOURCE_DIR}/../../libklustersshared/src")

foreach(_t klusters_test_selectiongrid2d klusters_test_spikeassignment
          klusters_test_pcarowprojection klusters_test_burstfollowers klusters_test_corecut
          klusters_test_waveformquality klusters_test_residualtwins
          klusters_test_duplicatespikes klusters_test_resorder)
    target_compile_features(${_t} PRIVATE cxx_std_20)
    # _core carries the header-only PcaBasis the projection kernel reads; it is
    # an include path only, no library and no contract change.
    target_include_directories(${_t} PRIVATE ${_klu_inc} "${_shared}" "${_core}")
    add_test(NAME ${_t} COMMAND ${_t})
endforeach()

# GPU kernels against their CPU loops (core cut, PCA refine) on whichever backend
# the build has and the machine can use; passes, saying so, without a GPU.
add_executable(klusters_test_gpu_parity gpu_parity_test.cpp
    "${_klu_src}/compute/corecut_gpu_dispatch.cpp"
    "${_klu_src}/compute/pca_refine_gpu_dispatch.cpp")
target_compile_features(klusters_test_gpu_parity PRIVATE cxx_std_20)
target_include_directories(klusters_test_gpu_parity PRIVATE ${_klu_inc} "${_shared}" "${_core}")
if(USE_CUDA)
    target_sources(klusters_test_gpu_parity PRIVATE
        "${_klu_src}/compute/corecut_cuda.cu" "${_klu_src}/compute/pca_refine_cuda.cu")
    target_compile_definitions(klusters_test_gpu_parity PRIVATE USE_CUDA)
    target_link_libraries(klusters_test_gpu_parity PRIVATE CUDA::cudart)
endif()
if(USE_HIP)
    set(_klu_hip_parity "${_klu_src}/compute/corecut_hip.hip" "${_klu_src}/compute/pca_refine_hip.hip")
    set_source_files_properties(${_klu_hip_parity} PROPERTIES LANGUAGE HIP COMPILE_OPTIONS "-Wno-unused-result")
    target_sources(klusters_test_gpu_parity PRIVATE ${_klu_hip_parity})
    target_compile_definitions(klusters_test_gpu_parity PRIVATE USE_HIP)
    target_link_libraries(klusters_test_gpu_parity PRIVATE hip::host)
    set_target_properties(klusters_test_gpu_parity PROPERTIES LINKER_LANGUAGE CXX)
endif()
if(USE_SYCL)
    target_sources(klusters_test_gpu_parity PRIVATE
        "${_klu_src}/compute/corecut_sycl.cpp" "${_klu_src}/compute/pca_refine_sycl.cpp")
    target_compile_definitions(klusters_test_gpu_parity PRIVATE USE_SYCL)
    target_compile_options(klusters_test_gpu_parity PRIVATE -fsycl -fsycl-targets=spir64)
    target_link_options(klusters_test_gpu_parity PRIVATE -fsycl -fsycl-targets=spir64)
endif()
add_test(NAME klusters_test_gpu_parity COMMAND klusters_test_gpu_parity)

# TemplateLineageStore — the Qt-free manual-lineage model (phase 5).  Unlike the
# header-only suites above it compiles the store source and LINKS Neurosuite::core
# (readWtl/writeWti/writeSpk + the renderLineage* engine live out of line there).
add_executable(klusters_test_templatelineagestore
    templatelineagestore_test.cpp "${_klu_src}/data/templatelineagestore.cpp")
target_compile_features(klusters_test_templatelineagestore PRIVATE cxx_std_20)
target_include_directories(klusters_test_templatelineagestore
    PRIVATE ${_klu_inc} "${_shared}" "${_core}")
target_link_libraries(klusters_test_templatelineagestore PRIVATE Neurosuite::core)
add_test(NAME klusters_test_templatelineagestore COMMAND klusters_test_templatelineagestore)

# hierarchyfiles -- the Qt-free .clu/.clc/.clp helpers shared by Save and
# "Promote to Hierarchical Session" (nesting scan, promotion, staged writes).
add_executable(klusters_test_hierarchyfiles
    hierarchyfiles_test.cpp "${_klu_src}/document/hierarchyfiles.cpp")
target_compile_features(klusters_test_hierarchyfiles PRIVATE cxx_std_20)
target_include_directories(klusters_test_hierarchyfiles PRIVATE ${_klu_inc} "${_shared}")
add_test(NAME klusters_test_hierarchyfiles COMMAND klusters_test_hierarchyfiles)

# filecommit -- the save's all-or-nothing commit (journal, rollback, roll
# forward) and the parity stamps that let it skip unchanged files.
add_executable(klusters_test_filecommit filecommit_test.cpp "${_klu_src}/document/filecommit.cpp")
target_compile_features(klusters_test_filecommit PRIVATE cxx_std_20)
target_include_directories(klusters_test_filecommit PRIVATE ${_klu_inc})
add_test(NAME klusters_test_filecommit COMMAND klusters_test_filecommit)

# DirtyFlag -- the "modified" flag a background save clears only if no edit
# happened after its snapshot (header-only).
find_package(Threads)
add_executable(klusters_test_dirtyflag dirtyflag_test.cpp)
target_compile_features(klusters_test_dirtyflag PRIVATE cxx_std_20)
target_include_directories(klusters_test_dirtyflag PRIVATE ${_klu_inc})
target_link_libraries(klusters_test_dirtyflag PRIVATE Threads::Threads)
add_test(NAME klusters_test_dirtyflag COMMAND klusters_test_dirtyflag)

# The undo history -- steps, commands, the depth (no session).
add_executable(klusters_test_undohistory undohistory_test.cpp "${_klu_src}/document/undohistory.cpp")
target_compile_features(klusters_test_undohistory PRIVATE cxx_std_20)
target_include_directories(klusters_test_undohistory PRIVATE ${_klu_inc} "${_shared}")
target_link_libraries(klusters_test_undohistory PRIVATE Qt6::Core)
add_test(NAME klusters_test_undohistory COMMAND klusters_test_undohistory)

# The waveforms behind a merge decision, after alignment (compute/mergeshape.h; no Qt).
add_executable(klusters_test_mergeshape mergeshape_test.cpp)
target_compile_features(klusters_test_mergeshape PRIVATE cxx_std_20)
target_include_directories(klusters_test_mergeshape PRIVATE ${_klu_inc})
add_test(NAME klusters_test_mergeshape COMMAND klusters_test_mergeshape)

# What a merge of units does to their curator's fields (document/unitannotation.h; QtCore).
add_executable(klusters_test_unitannotation unitannotation_test.cpp)
target_compile_features(klusters_test_unitannotation PRIVATE cxx_std_20)
target_include_directories(klusters_test_unitannotation PRIVATE ${_klu_inc})
target_link_libraries(klusters_test_unitannotation PRIVATE Qt6::Core)
add_test(NAME klusters_test_unitannotation COMMAND klusters_test_unitannotation)

# What a realign reads of one cluster from .spk / .res / .fet (no session, no Qt).
add_executable(klusters_test_realignio realignio_test.cpp "${_klu_src}/data/realignio.cpp")
target_compile_features(klusters_test_realignio PRIVATE cxx_std_20)
target_include_directories(klusters_test_realignio PRIVATE ${_klu_inc} "${_core}")
add_test(NAME klusters_test_realignio COMMAND klusters_test_realignio)

# Reserved clusters -- what an edit may do to the clusters a fiber-kit chunk
# run reserved (header-only; types.h from libklustersshared).
# The colour a cluster id is given (clustercolor.h), against the formulas it replaced.
if(Qt6_FOUND)
    add_executable(klusters_test_clustercolor clustercolor_test.cpp)
    target_compile_features(klusters_test_clustercolor PRIVATE cxx_std_20)
    target_include_directories(klusters_test_clustercolor PRIVATE ${_klu_inc})
    target_link_libraries(klusters_test_clustercolor PRIVATE Qt6::Gui)
    add_test(NAME klusters_test_clustercolor COMMAND klusters_test_clustercolor)
endif()

# The .clu a command line names by group, stage and method (app/cluargument.h; header-only,
# custody.hpp and databank.hpp from libneurosuite-core).
add_executable(klusters_test_cluargument cluargument_test.cpp)
target_compile_features(klusters_test_cluargument PRIVATE cxx_std_20)
target_include_directories(klusters_test_cluargument PRIVATE ${_klu_inc} "${_core}")
add_test(NAME klusters_test_cluargument COMMAND klusters_test_cluargument)

add_executable(klusters_test_reservedclusters reservedclusters_test.cpp)
target_compile_features(klusters_test_reservedclusters PRIVATE cxx_std_20)
target_include_directories(klusters_test_reservedclusters PRIVATE ${_klu_inc} "${_shared}")
add_test(NAME klusters_test_reservedclusters COMMAND klusters_test_reservedclusters)

# TemplateClassStore — the Qt-free EAP template-class model (phase 4).  Same
# shape as the lineage-store test: compiles the store source and LINKS
# Neurosuite::core (readEap/readTcl/writeEap/writeTcl + the templateclass engine
# live out of line there).
add_executable(klusters_test_templateclassstore
    templateclassstore_test.cpp "${_klu_src}/data/templateclassstore.cpp")
target_compile_features(klusters_test_templateclassstore PRIVATE cxx_std_20)
target_include_directories(klusters_test_templateclassstore
    PRIVATE ${_klu_inc} "${_shared}" "${_core}")
target_link_libraries(klusters_test_templateclassstore PRIVATE Neurosuite::core)
add_test(NAME klusters_test_templateclassstore COMMAND klusters_test_templateclassstore)

# MatrixTemplateStrip geometry — the §11.5 marked-node template region's pixel
# <-> cell math and click hit-test (matrixtemplatecols.h).  Unlike the Qt-free
# suites above this one pulls QPointF/QColor, so it links Qt6 Core+Gui; guarded
# so a Qt-less configure just skips it.  The per-cell shade (computeShade) needs
# a live KlustersDoc and is not covered here.
find_package(Qt6 COMPONENTS Core Gui QUIET)
# CurationLogger -- the JSON-Lines curation log: deferred flush, checkpoint
# on Save (final:false, ring kept) and the final rewrite at close; the JSON
# writer (NaN -> null, lists); SESSION_OPEN's context.  QtCore only.
if (Qt6_FOUND)
add_executable(klusters_test_curationlogger curationlogger_test.cpp "${_klu_src}/document/curationlogger.cpp")
target_compile_features(klusters_test_curationlogger PRIVATE cxx_std_20)
target_include_directories(klusters_test_curationlogger PRIVATE ${_klu_inc})
target_link_libraries(klusters_test_curationlogger PRIVATE Qt6::Core)
add_test(NAME klusters_test_curationlogger COMMAND klusters_test_curationlogger)
endif()

# pluginregistry + pluginsettings -- the plugin descriptor contract (typed parameters, the
# command: template, buildArgv) and the per-plugin defaults store.  QtCore and yaml-cpp.
if (Qt6_FOUND)
# The package must be found in this directory: libklustersshared's find_package() makes the
# yaml-cpp target visible only in its own, and an unknown name links as a plain library --
# -lyaml-cpp with no include directory, which builds on Linux (/usr/include) and not with
# Homebrew or vcpkg.  The imported target is yaml-cpp::yaml-cpp from 0.8 on (some packages
# keep the bare name beside it, some do not) and yaml-cpp before.
find_package(yaml-cpp REQUIRED)
if (TARGET yaml-cpp::yaml-cpp)
    set(_klu_yaml yaml-cpp::yaml-cpp)
else()
    set(_klu_yaml yaml-cpp)
endif()
# probesites -- each channel of a group placed on its probe, and the probe copied whole, for the
# curation log.  QtCore, yaml-cpp and libklustersshared (readProbesSection).
add_executable(klusters_test_probesites probesites_test.cpp "${_klu_src}/compute/probesites.cpp")
target_compile_features(klusters_test_probesites PRIVATE cxx_std_20)
target_include_directories(klusters_test_probesites PRIVATE ${_klu_inc})
target_link_libraries(klusters_test_probesites PRIVATE klustersshared Qt6::Core ${_klu_yaml})
add_test(NAME klusters_test_probesites COMMAND klusters_test_probesites)

add_executable(klusters_test_pluginregistry pluginregistry_test.cpp
    "${_klu_src}/app/pluginregistry.cpp" "${_klu_src}/prefs/pluginsettings.cpp")
target_compile_features(klusters_test_pluginregistry PRIVATE cxx_std_20)
target_include_directories(klusters_test_pluginregistry PRIVATE ${_klu_inc})
target_link_libraries(klusters_test_pluginregistry PRIVATE Qt6::Core ${_klu_yaml})
target_compile_definitions(klusters_test_pluginregistry PRIVATE
    KLUSTERS_SHIPPED_DESCRIPTORS="${CMAKE_CURRENT_SOURCE_DIR}/../plugins/descriptions")
add_test(NAME klusters_test_pluginregistry COMMAND klusters_test_pluginregistry)
endif()

# subsessionfiles -- the recluster sub-session's file operations (row subsets of the group's
# .res/.spk/.fet, the seed .clu, names, removal).  QtCore only.
if (Qt6_FOUND)
add_executable(klusters_test_subsessionfiles subsessionfiles_test.cpp "${_klu_src}/document/subsessionfiles.cpp")
target_compile_features(klusters_test_subsessionfiles PRIVATE cxx_std_20)
target_include_directories(klusters_test_subsessionfiles PRIVATE ${_klu_inc})
target_link_libraries(klusters_test_subsessionfiles PRIVATE Qt6::Core)
add_test(NAME klusters_test_subsessionfiles COMMAND klusters_test_subsessionfiles)
endif()

# matrixviewport -- the pan/zoom viewport the four curation matrices share: the follow
# mode (centre on a diagonal cell) and the out-of-view check (back to the corner).
add_executable(klusters_test_matrixviewport matrixviewport_test.cpp)
target_compile_features(klusters_test_matrixviewport PRIVATE cxx_std_20)
target_include_directories(klusters_test_matrixviewport PRIVATE ${_klu_inc})
target_link_libraries(klusters_test_matrixviewport PRIVATE Qt6::Core)
add_test(NAME klusters_test_matrixviewport COMMAND klusters_test_matrixviewport)

# matrixdisplayorder -- the display permutation the four curation matrices derive from the
# document's held child-scope sort order (header-only, QtCore only).
if (Qt6_FOUND)
add_executable(klusters_test_matrixdisplayorder matrixdisplayorder_test.cpp)
target_compile_features(klusters_test_matrixdisplayorder PRIVATE cxx_std_20)
target_include_directories(klusters_test_matrixdisplayorder PRIVATE ${_klu_inc})
target_link_libraries(klusters_test_matrixdisplayorder PRIVATE Qt6::Core)
add_test(NAME klusters_test_matrixdisplayorder COMMAND klusters_test_matrixdisplayorder)
endif()

if(Qt6_FOUND)
    add_executable(klusters_test_matrixtemplatestrip matrixtemplatestrip_test.cpp)
    target_compile_features(klusters_test_matrixtemplatestrip PRIVATE cxx_std_20)
    target_include_directories(klusters_test_matrixtemplatestrip
        PRIVATE ${_klu_inc} "${_shared}" "${_core}")
    target_link_libraries(klusters_test_matrixtemplatestrip PRIVATE Qt6::Core Qt6::Gui)
    add_test(NAME klusters_test_matrixtemplatestrip COMMAND klusters_test_matrixtemplatestrip)

    # MatrixViewBase: the grid geometry, pan / zoom and follow the four curation matrices
    # share, on a view that is not a widget (QPainter is linked, never used).
    add_executable(klusters_test_matrixviewbase matrixviewbase_test.cpp "${_klu_src}/views/matrixviewbase.cpp")
    target_compile_features(klusters_test_matrixviewbase PRIVATE cxx_std_20)
    target_include_directories(klusters_test_matrixviewbase PRIVATE ${_klu_inc} "${_shared}" "${_core}")
    target_link_libraries(klusters_test_matrixviewbase PRIVATE Qt6::Core Qt6::Gui)
    add_test(NAME klusters_test_matrixviewbase COMMAND klusters_test_matrixviewbase)

    # ProcessLineMaker: a child's stdout and stderr cut into lines for the output pane.
    # Runs /bin/sh, so POSIX only.
    if(UNIX)
        add_executable(klusters_test_processlinemaker
            processlinemaker_test.cpp
            "${_klu_src}/jobs/processlinemaker.cpp"
            "${_klu_src}/jobs/processlinemaker.h")
        set_target_properties(klusters_test_processlinemaker PROPERTIES AUTOMOC ON)
        target_compile_features(klusters_test_processlinemaker PRIVATE cxx_std_20)
        target_include_directories(klusters_test_processlinemaker PRIVATE ${_klu_inc})
        target_link_libraries(klusters_test_processlinemaker PRIVATE Qt6::Core)
        add_test(NAME klusters_test_processlinemaker COMMAND klusters_test_processlinemaker)
    endif()

    # Input binding core (input-remapping plan §3/§4): Chord round-trip + the
    # BindingRegistry resolver/override/conflict logic.  Compiles the two Qt-light
    # module sources directly; links Qt6 Core+Gui (QString/Qt flags + QKeySequence
    # in Chord::displayString).  No widgets, no KlustersDoc.
    add_executable(klusters_test_bindingregistry
        bindingregistry_test.cpp
        "${_shared_root}/input/chord.cpp"
        "${_shared_root}/input/bindingregistry.cpp")
    target_compile_features(klusters_test_bindingregistry PRIVATE cxx_std_20)
    target_compile_definitions(klusters_test_bindingregistry PRIVATE KLUSTERSSHARED_STATICLIB)
    target_include_directories(klusters_test_bindingregistry
        PRIVATE ${_klu_inc} "${_shared}" "${_shared_root}" "${_core}")
    target_link_libraries(klusters_test_bindingregistry PRIVATE Qt6::Core Qt6::Gui)
    add_test(NAME klusters_test_bindingregistry COMMAND klusters_test_bindingregistry)

    # Input dispatcher (input-remapping plan decision #1): chordFromEvent's QEvent ->
    # Chord mapping + dispatch() end-to-end.  Constructs QKeyEvent/QMouseEvent/
    # QWheelEvent without a QApplication (the view pointer is only stored, never
    # dereferenced), so it links Qt6 Core+Gui only — no widgets.
    add_executable(klusters_test_inputdispatcher
        inputdispatcher_test.cpp
        "${_shared_root}/input/chord.cpp"
        "${_shared_root}/input/bindingregistry.cpp"
        "${_shared_root}/input/inputdispatcher.cpp")
    target_compile_features(klusters_test_inputdispatcher PRIVATE cxx_std_20)
    target_compile_definitions(klusters_test_inputdispatcher PRIVATE KLUSTERSSHARED_STATICLIB)
    target_include_directories(klusters_test_inputdispatcher
        PRIVATE ${_klu_inc} "${_shared}" "${_shared_root}" "${_core}")
    target_link_libraries(klusters_test_inputdispatcher PRIVATE Qt6::Core Qt6::Gui)
    add_test(NAME klusters_test_inputdispatcher COMMAND klusters_test_inputdispatcher)

    # Keymap profiles (input-remapping plan "Keymap profiles"): serialize <-> parse
    # round-trip + capture/apply of the registry's override set.  Compiles the Qt-light
    # module sources directly; links Qt6 Core+Gui (QString/Qt flags + QKeySequence in
    # Chord::displayString).  No widgets, no KlustersDoc.
    add_executable(klusters_test_keymapprofile
        keymapprofile_test.cpp
        "${_shared_root}/input/chord.cpp"
        "${_shared_root}/input/bindingregistry.cpp"
        "${_shared_root}/input/keymapprofile.cpp")
    target_compile_features(klusters_test_keymapprofile PRIVATE cxx_std_20)
    target_compile_definitions(klusters_test_keymapprofile PRIVATE KLUSTERSSHARED_STATICLIB)
    target_include_directories(klusters_test_keymapprofile
        PRIVATE ${_klu_inc} "${_shared}" "${_shared_root}" "${_core}")
    target_link_libraries(klusters_test_keymapprofile PRIVATE Qt6::Core Qt6::Gui)
    add_test(NAME klusters_test_keymapprofile COMMAND klusters_test_keymapprofile)

    # Radial menu layout (radiallayout.h): the wheel's tree as data -- JSON round
    # trip, settings fallback, malformed / wrong-version rejection, ring counting,
    # and the action ids it stores (actionid.h).  Qt Core only (QJson); no widgets.
    add_executable(klusters_test_radiallayout
        radiallayout_test.cpp "${_klu_src}/app/radiallayout.cpp" "${_klu_src}/app/actionid.cpp")
    target_compile_features(klusters_test_radiallayout PRIVATE cxx_std_20)
    target_include_directories(klusters_test_radiallayout PRIVATE ${_klu_inc})
    target_link_libraries(klusters_test_radiallayout PRIVATE Qt6::Core)
    add_test(NAME klusters_test_radiallayout COMMAND klusters_test_radiallayout)

    # Action icons (actionicons.h): every row of the one icon table against the
    # icons the application ships -- both .qrc files are compiled in -- plus the
    # drawn icons' palette dependence.  Qt Gui on the offscreen platform.
    add_executable(klusters_test_actionicons
        actionicons_test.cpp "${_klu_src}/app/actionicons.cpp"
        "${_klu_src}/klusters-icons.qrc"
        "${_shared_root}/gui/libklustersshared-icons.qrc")
    set_target_properties(klusters_test_actionicons PROPERTIES AUTORCC ON)
    target_compile_features(klusters_test_actionicons PRIVATE cxx_std_20)
    target_include_directories(klusters_test_actionicons PRIVATE ${_klu_inc})
    target_link_libraries(klusters_test_actionicons PRIVATE Qt6::Core Qt6::Gui)
    add_test(NAME klusters_test_actionicons COMMAND klusters_test_actionicons)
endif()

# Radial menu widget (radialmenu.h): the rings' response to cursor movement -- a
# ring-closing retarget is held until the cursor settles.  Needs Qt Widgets; runs
# on the offscreen platform.
find_package(Qt6 COMPONENTS Widgets QUIET)
if(TARGET Qt6::Widgets)
    add_executable(klusters_test_radialmenu
        radialmenu_test.cpp "${_klu_src}/app/radialmenu.cpp" "${_klu_src}/app/radialmenu.h")
    set_target_properties(klusters_test_radialmenu PROPERTIES AUTOMOC ON)
    target_compile_features(klusters_test_radialmenu PRIVATE cxx_std_20)
    target_include_directories(klusters_test_radialmenu PRIVATE ${_klu_inc})
    target_link_libraries(klusters_test_radialmenu PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets)
    add_test(NAME klusters_test_radialmenu COMMAND klusters_test_radialmenu)
    set_tests_properties(klusters_test_radialmenu PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    # Input preferences page (input/prefinput.h): the per-row Reset button -- the
    # first press restores the shipped default, the second unbinds -- and the unbound
    # override's round trip through commit, the store and a reload.  Compiles the page
    # and the binding core directly, like the input tests above.
    add_executable(klusters_test_prefinput
        prefinput_test.cpp
        "${_shared_root}/input/prefinput.cpp"       "${_shared_root}/input/prefinput.h"
        "${_shared_root}/input/buttonchordedit.cpp" "${_shared_root}/input/buttonchordedit.h"
        "${_shared_root}/input/wheelchordedit.cpp"  "${_shared_root}/input/wheelchordedit.h"
        "${_shared_root}/input/chord.cpp"
        "${_shared_root}/input/bindingregistry.cpp"
        "${_shared_root}/input/inputdispatcher.cpp"
        "${_shared_root}/input/keymapprofile.cpp")
    set_target_properties(klusters_test_prefinput PROPERTIES AUTOMOC ON)
    target_compile_features(klusters_test_prefinput PRIVATE cxx_std_20)
    target_compile_definitions(klusters_test_prefinput PRIVATE KLUSTERSSHARED_STATICLIB)
    target_include_directories(klusters_test_prefinput
        PRIVATE ${_klu_inc} "${_shared}" "${_shared_root}" "${_shared_root}/input" "${_core}")
    target_link_libraries(klusters_test_prefinput PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets)
    add_test(NAME klusters_test_prefinput COMMAND klusters_test_prefinput)
    set_tests_properties(klusters_test_prefinput PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

# The Grouping Assistant's Metal FP32 error matrix against an FP64 reference
# (macOS with USE_METAL; SKIPPED without a Metal device).
if(TARGET Neurosuite::metal)
    add_executable(klusters_test_groupingassistant_metal
        groupingassistant_metal_test.cpp "${_klu_src}/compute/groupingassistant_metal.cpp")
    ns_metal_embed(klusters_test_groupingassistant_metal groupingassistant_kernels
                   "${_klu_src}/compute/groupingassistant.metal")
    target_compile_definitions(klusters_test_groupingassistant_metal PRIVATE USE_METAL)
    target_include_directories(klusters_test_groupingassistant_metal PRIVATE ${_klu_inc})
    target_link_libraries(klusters_test_groupingassistant_metal PRIVATE Neurosuite::metal)
    add_test(NAME klusters_test_groupingassistant_metal COMMAND klusters_test_groupingassistant_metal)
    set_tests_properties(klusters_test_groupingassistant_metal PROPERTIES
        SKIP_REGULAR_EXPRESSION "SKIPPED")
endif()

# ── The headless self-test harness (test/selftest, klusters_selftest.cpp) ─────
# Runs the BUILT klusters binary with QT_QPA_PLATFORM=offscreen over a synthetic session
# (NS3_KLUSTERS_SELFTEST=<spec.json>) and checks the files it wrote: the one way realign,
# nudge, the follow of other spaces, super-sampling and Save are exercised without a person
# at the GUI.  Needs python3 with numpy; each test SKIPs (exit 77) without them.
#
# EVERY selftest/test_*.py is a test: a new one is registered by being there (until 2026-11-24
# six were listed by name and the other thirty ran only when someone ran them by hand).
#   ctest -L selftest        the self-tests alone (about three minutes, one at a time)
# The reclustering ones find KiloKlustaKwik_cpu in the build tree (or KKK_BIN) and SKIP without.
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND AND TARGET klusters)
    file(GLOB _klu_selftests CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/selftest/test_*.py")
    # These read the clock or catch a job while it runs: not beside other tests on a busy machine.
    set(_klu_selftests_timed cancel_job curation_log edit_lock)
    foreach(_f IN LISTS _klu_selftests)
        get_filename_component(_t "${_f}" NAME_WE)
        string(REGEX REPLACE "^test_" "" _t "${_t}")
        add_test(NAME klusters_selftest_${_t} COMMAND "${Python3_EXECUTABLE}" -I "${_f}")
        set_tests_properties(klusters_selftest_${_t} PROPERTIES
            ENVIRONMENT "KLUSTERS_BIN=$<TARGET_FILE:klusters>"
            SKIP_RETURN_CODE 77
            TIMEOUT 1800
            LABELS "selftest")
        # test_compact_stage runs process_compactstage (ndmanager-plugins); evaluated when the build
        # is generated, so a target of a subproject added after this one counts too.
        if(_t STREQUAL "compact_stage")
            set_property(TEST klusters_selftest_${_t} APPEND PROPERTY ENVIRONMENT
                "$<$<TARGET_EXISTS:process_compactstage>:COMPACTSTAGE_BIN=$<TARGET_FILE:process_compactstage>>")
        endif()
        if(_t IN_LIST _klu_selftests_timed)
            set_tests_properties(klusters_selftest_${_t} PROPERTIES RUN_SERIAL TRUE)
        endif()
    endforeach()
endif()
