# ---------------------------------------------------------------------------
# ndmanager executable
# ---------------------------------------------------------------------------
set(_srcs
    acquisitionsystempage.cpp
    anatomypage.cpp
    channelcolors.cpp
    channelcolorspage.cpp
    channeloffsetspage.cpp
    clusterspage.cpp
    fileinformation.cpp
    filepage.cpp
    filespage.cpp
    generalinfopage.cpp
    generalinformation.cpp
    helper.cpp
    launcherpage.cpp
    lfppage.cpp
    main.cpp
    managerview.cpp
    miscellaneouspage.cpp
    ndmanager.cpp
    ndmanagerdoc.cpp
    neuroscopevideoinfo.cpp
    neuroscopevideopage.cpp
    parameterpage.cpp
    parameterview.cpp
    programspage.cpp
    programpage.cpp
    pipelinedefs.cpp
    pipelinetheme.cpp
    pipelinegraph.cpp
    pipelinerun.cpp
    pipelinecanvas.cpp
    pipelinepalette.cpp
    pipelineconsole.cpp
    pipelineinspector.cpp
    pipelinecommands.cpp
    pipelinedesignerpage.cpp
    focusaudit.cpp
    datamanagementpage.cpp
    sdiffpatterns.cpp
    probemakerpage.cpp
    probemakeritems.cpp
    probemakerviews.cpp
    queryinputdialog.cpp
    queryoutputdialog.cpp
    spikepage.cpp
    probepage.cpp
    tags.cpp
    unitlistpage.cpp
    unittable.cpp
    videopage.cpp
    ndmanageryamlreader.cpp
    descriptionyamlwriter.cpp
    descriptionyamlreader.cpp
    safetablewidget.cpp
    cellguard.cpp               # puts an invalid table entry back instead of trapping the focus
    parametervaluedelegate.cpp  # typed editors for a plugin parameter's Value cell
    parametercatalog.cpp        # the parameters each shipped plugin reads (generated from the template)
    addparameterdialog.cpp      # Add on a plugin's page: pick from the catalog
    templatedialogs.cpp         # File > Export Session as Template / Apply Template to Session
    ndmanagerutils.cpp
    colortable.cpp
    parametertree.cpp
    # AUTOUIC processes .ui files automatically when listed as sources
    acquisitionsystemlayout.cpp
    anatomylayout.cpp
    channelcolorslayout.cpp
    channeloffsetslayout.cpp
    clusterslayout.cpp
    filelayout.cpp
    generalinfolayout.cpp
    launcherlayout.cpp
    lfplayout.cpp
    neuroscopemisclayout.cpp
    neuroscopevideolayout.cpp
    parameterlayout.cpp
    queryinputdialogbase.cpp
    spikelayout.cpp
    unitlistlayout.cpp
    videolayout.cpp
    ndmanager-icons.qrc
    ndmanager-appicon.qrc
    ndmanager-html.qrc)

# WIN32: a windowed program (no console) on Windows; ignored on Linux/macOS.
add_executable(ndmanager WIN32 ${_srcs})

# The executable's icon (Explorer, Start menu, shortcuts).
if(WIN32)
    target_sources(ndmanager PRIVATE ndmanager.rc)
endif()

target_include_directories(ndmanager PRIVATE
    # KlustersShared headers first so moved types (GeneralInformation etc)
    # are found in libklustersshared rather than stale local copies.
    "$<TARGET_PROPERTY:KlustersShared::klustersshared,INTERFACE_INCLUDE_DIRECTORIES>"
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_BINARY_DIR}"
    "${CMAKE_CURRENT_BINARY_DIR}/..")   # for config-ndmanager.h

target_link_libraries(ndmanager PRIVATE
    KlustersShared::klustersshared
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    yaml-cpp
)

if(TARGET Qt6::Svg)
    target_link_libraries(ndmanager PRIVATE Qt6::Svg)
    target_compile_definitions(ndmanager PRIVATE ND_HAVE_QT_SVG)
endif()

# ---------------------------------------------------------------------------
# Install
# ---------------------------------------------------------------------------
install(TARGETS ndmanager
    DESTINATION "${CMAKE_INSTALL_BINDIR}")

install(FILES ndManagerDefault.yaml
    DESTINATION "${CMAKE_INSTALL_DATADIR}/applications/ndmanager")

# Application and mimetype icons
foreach(_size IN ITEMS 16 22 32 48 64 128 256)
    install(FILES "hi${_size}-app-ndmanager.png"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/${_size}x${_size}/apps"
        RENAME ndmanager.png)
endforeach()
install(FILES app-ndmanager.svg
    DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps"
    RENAME ndmanager.svg)

install(FILES ndmanager.desktop
    DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
install(FILES ndmanager.xml
    DESTINATION "${CMAKE_INSTALL_DATADIR}/mime/packages")

# The MIME database and icon cache are refreshed once, after every install
# rule: ns_refresh_desktop_caches() (cmake/NsDesktopCaches.cmake).

file(GLOB _templates "${CMAKE_CURRENT_SOURCE_DIR}/Template*.yaml")
install(FILES ${_templates}
    DESTINATION "${CMAKE_INSTALL_DATADIR}/ndmanager/templates")

# The project template behind File > New from Project Template (every plugin
# parameter with its documentation); ndmanager looks for it under this name.
set(_session_template "${CMAKE_CURRENT_SOURCE_DIR}/../../../templates/template.yaml")
if(EXISTS "${_session_template}")
    install(FILES "${_session_template}"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/ndmanager/templates"
        RENAME session-template.yaml)
endif()

# The Pipeline tab's presets that are whole pipeline files (loops, rows, values).
file(GLOB _pipelines "${CMAKE_CURRENT_SOURCE_DIR}/../../../templates/pipelines/*.pipeline")
install(FILES ${_pipelines} DESTINATION "${CMAKE_INSTALL_DATADIR}/ndmanager/templates/pipelines")
