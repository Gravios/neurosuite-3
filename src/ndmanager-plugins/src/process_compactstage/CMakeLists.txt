# process_compactstage — make a stage holding full copies of its group's .res/.spk/.fet keep only
# the rows it added (formats/addedrows.md).  Links the Qt-free core lib.
add_executable(process_compactstage process_compactstage.cpp)
target_compile_features(process_compactstage PRIVATE cxx_std_20)
target_link_libraries(process_compactstage PRIVATE Neurosuite::core)
install(TARGETS process_compactstage DESTINATION "${CMAKE_INSTALL_BINDIR}")
