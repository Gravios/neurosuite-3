# =============================================================================
# RequireX64.cmake — refuse a 32-bit build on Windows, before anything looks for Qt
#
# On Windows the compiler is whatever the prompt set up: a plain cmd window or the
# "Developer Command Prompt for VS 2022" puts the 32-bit MSVC (bin\Hostx86\x86\cl.exe)
# on PATH, and a 32-bit configure then fails much later, in find_package(Qt6), with
#   Could not find a configuration file for package "Qt6" that is compatible with
#   requested version "6.4" ... Qt6Config.cmake, version: 6.8.3 (64bit)
# which reads like a Qt problem.  Qt for MSVC is 64-bit only, so say what it is, here.
#
#   ns_windows_arch_problem(<out> <sizeof_void_p> <cxx_compiler>)
#     sets <out> to the message when <sizeof_void_p> is 4, else to "".
#     A function of its arguments only, so tests/cmake_invariants.cmake can call it.
# =============================================================================
include_guard(GLOBAL)

function(ns_windows_arch_problem out sizeof_void_p cxx_compiler)
    if(NOT "${sizeof_void_p}" STREQUAL "4")
        set(${out} "" PARENT_SCOPE)
        return()
    endif()
    # message() reflows unindented lines and keeps indented ones: one paragraph per line.
    string(CONCAT _msg
        "neurosuite-3 builds 64-bit only, and this configure is 32-bit. The C++ compiler is\n"
        "  ${cxx_compiler}\n"
        "the x86 compiler that a plain cmd window or the \"Developer Command Prompt for VS 2022\" sets up. "
        "Qt for MSVC is 64-bit, so the Qt6 lookup would fail later with \"Could not find a configuration "
        "file for package Qt6 ... (64bit)\".\n"
        "To fix it:\n"
        "  1. Open the \"x64 Native Tools Command Prompt for VS 2022\" (Start menu), or run\n"
        "     \"C:\\Program Files\\Microsoft Visual Studio\\2022\\Community\\VC\\Auxiliary\\Build\\vcvars64.bat\"\n"
        "     (BuildTools in place of Community for a Build Tools install).\n"
        "  2. Delete this build directory, or its CMakeCache.txt and CMakeFiles: the cache keeps\n"
        "     the x86 compiler even in the right prompt.\n"
        "  3. Configure again (cmake --preset windows); the compiler line then reads Hostx64\\x64\\cl.exe.\n"
        "See doc/BUILD.md, section 9 (Troubleshooting).")
    set(${out} "${_msg}" PARENT_SCOPE)
endfunction()
