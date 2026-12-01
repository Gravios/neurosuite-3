# ---------------------------------------------------------------------------
# neuroscope executable
# ---------------------------------------------------------------------------
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/../config-neuroscope.h.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/config-neuroscope.h")

set(_srcs
    main.cpp
    neuroscope.cpp
    neuroscopeview.cpp
    baseframe.cpp
    channelgroupview.cpp
    channeliconview.cpp
    channelpalette.cpp
    channelmimedata.cpp
    clustercolors.cpp
    clusterproperties.cpp
    clustersprovider.cpp
    configuration.cpp
    dataprovider.cpp
    eventsprovider.cpp
    itemgroupview.cpp
    itemiconview.cpp
    itempalette.cpp
    neuroscopedoc.cpp
    neuroscopeyamlreader.cpp
    sessionyamlwriter.cpp
    sessionyamlreader.cpp
    positionproperties.cpp
    positionsprovider.cpp
    positionview.cpp
    prefdefaults.cpp
    prefdialog.cpp
    prefgeneral.cpp
    properties.cpp
    propertiesdialog.cpp
    timer.cpp           # the one definition of timerStart (shared by all timer.h includers)
    tracesprovider.cpp
    traceview.cpp
    spectralview.cpp
    spectralinspector.cpp
    freqbandslider.cpp
    tracewidget.cpp
    imagecreator.cpp
    globaleventsprovider.cpp
    eventdata.cpp
    # AUTOUIC processes these automatically — list them so CMake tracks them
    clusterpropertieslayout.cpp
    positionpropertieslayout.cpp
    prefdefaultslayout.cpp
    prefgenerallayout.cpp
    propertieslayout.cpp)

qt_add_resources(_srcs neuroscope-icons.qrc neuroscope-keymaps.qrc neuroscope-appicon.qrc)   # S6: bundled :/keymaps presets

# The spectral view's rendering layer (Qt).  The DSP it renders is
# Neurosuite::spectral, from libneurosuite-core.  The monorepo build has the
# target already; a standalone neuroscope configure (against an installed
# libklustersshared) builds it from the source tree, as it always did.
if(NOT TARGET Neurosuite::spectral)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../libneurosuite-core/src/neurosuite/spectral"
                     "${CMAKE_CURRENT_BINARY_DIR}/neurosuite-spectral")
endif()
add_subdirectory(spectral)

# WIN32: a windowed program (no console) on Windows; ignored on Linux/macOS.
# It must be the literal keyword: a generator expression is read as a source file.
add_executable(neuroscope WIN32 ${_srcs})

# The executable's icon (Explorer, Start menu, shortcuts).
if(WIN32)
    target_sources(neuroscope PRIVATE neuroscope.rc)
endif()

target_include_directories(neuroscope PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_BINARY_DIR}")   # for config-neuroscope.h and AUTOUIC output

target_link_libraries(neuroscope PRIVATE
    KlustersShared::klustersshared
    Neurosuite::spectral
    neuroscope-spectral-render
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::PrintSupport
    Qt6::Concurrent)

# The event-file save, the position-file reader and the cluster colours, against their own sources (no GUI).
if(NS_BUILD_TESTS)
    add_executable(neuroscope_test_event_save
        ../test/eventsave_test.cpp eventsprovider.cpp dataprovider.cpp timer.cpp)
    target_include_directories(neuroscope_test_event_save PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(neuroscope_test_event_save PRIVATE KlustersShared::klustersshared Qt6::Core Qt6::Gui)
    add_test(NAME neuroscope_test_event_save COMMAND neuroscope_test_event_save)

    add_executable(neuroscope_test_positions
        ../test/positions_test.cpp positionsprovider.cpp dataprovider.cpp timer.cpp)
    target_include_directories(neuroscope_test_positions PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(neuroscope_test_positions PRIVATE KlustersShared::klustersshared Qt6::Core Qt6::Gui)
    add_test(NAME neuroscope_test_positions COMMAND neuroscope_test_positions)

    add_executable(neuroscope_test_cluster_colors ../test/clustercolors_test.cpp clustercolors.cpp)
    target_include_directories(neuroscope_test_cluster_colors PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(neuroscope_test_cluster_colors PRIVATE KlustersShared::klustersshared Qt6::Core Qt6::Gui)
    add_test(NAME neuroscope_test_cluster_colors COMMAND neuroscope_test_cluster_colors)
endif()

# ---------------------------------------------------------------------------
# Install
# ---------------------------------------------------------------------------
install(TARGETS neuroscope
    DESTINATION "${CMAKE_INSTALL_BINDIR}")

# Application icons
foreach(_size IN ITEMS 16 22 32 48 64)
    install(FILES "hi${_size}-nphys-nrs.png"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/${_size}x${_size}/mimetypes"
        RENAME application-nphys-nrs.png)
endforeach()
foreach(_size IN ITEMS 16 22 32 48 64 128 256)
    install(FILES "hi${_size}-app-neuroscope.png"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/${_size}x${_size}/apps"
        RENAME neuroscope.png)
endforeach()
install(FILES app-neuroscope.svg
    DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps"
    RENAME neuroscope.svg)

install(FILES neuroscope.desktop
    DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
install(FILES neuroscope.xml
    DESTINATION "${CMAKE_INSTALL_DATADIR}/mime/packages")
