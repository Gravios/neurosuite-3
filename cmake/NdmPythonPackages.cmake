# NdmPythonPackages.cmake - the Python packages the ndm_* steps need at run time.
#
# Nothing here is needed to build.  The steps written in Python (and the
# Python programs the bash steps call, such as process_spikefilter.py after an
# extraction) import these when they run, and a missing one fails the step
# only then - minutes into a pipeline.  So the configure step looks for them
# with the python3 on PATH and says which are missing and how to get them.
# It never fails the configure: the packages may live in an environment that
# is active when the steps run and not now (see doc/INSTALL.md).
#
#   NDM_PYTHON_PACKAGES   import name = how the package is called in apt / pip

set(NDM_PYTHON_PACKAGES
    "numpy=python3-numpy=numpy"
    "yaml=python3-yaml=pyyaml"
    "scipy=python3-scipy=scipy")

function(ndm_check_python_packages)
    find_program(_ndm_python3 NAMES python3 python)
    if(NOT _ndm_python3)
        message(WARNING "python3 was not found: the ndm_* steps and ndm_start need it at run time "
                        "(with NumPy, PyYAML and SciPy).")
        return()
    endif()
    set(_missing_apt "")
    set(_missing_pip "")
    foreach(_entry IN LISTS NDM_PYTHON_PACKAGES)
        string(REPLACE "=" ";" _parts "${_entry}")
        list(GET _parts 0 _import)
        list(GET _parts 1 _apt)
        list(GET _parts 2 _pip)
        execute_process(COMMAND "${_ndm_python3}" -c "import ${_import}"
                        RESULT_VARIABLE _result OUTPUT_QUIET ERROR_QUIET)
        if(NOT _result EQUAL 0)
            list(APPEND _missing_apt "${_apt}")
            list(APPEND _missing_pip "${_pip}")
        endif()
    endforeach()
    if(_missing_apt)
        list(JOIN _missing_apt " " _apt_line)
        list(JOIN _missing_pip " " _pip_line)
        message(WARNING
            "Python packages the ndm_* steps need at run time are not available to ${_ndm_python3}: "
            "${_pip_line}.\n"
            "  The build does not need them; steps such as ndm_extractspikes fail without them.\n"
            "  Debian/Ubuntu:  sudo apt install ${_apt_line}\n"
            "  elsewhere:      ${_ndm_python3} -m pip install ${_pip_line}\n"
            "  (or make them available in the environment the steps run in; doc/INSTALL.md)")
    else()
        message(STATUS "Python packages for the ndm_* steps: numpy, PyYAML, SciPy found (${_ndm_python3})")
    endif()
endfunction()
