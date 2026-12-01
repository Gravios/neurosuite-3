#!/usr/bin/env bash
# run-ctest.sh — the tests of an NS_TSAN build, with each process's ThreadSanitizer reports in a
# log of its own, then the reports in our code grouped by the two places that race.
#
#   scripts/tsan/run-ctest.sh <build dir> [ctest regex]
#
# The environment it sets, and why:
#   TSAN_OPTIONS   suppressions=qt.supp (races inside the uninstrumented Qt and system
#                  libraries); ignore_noninstrumented_modules=1 (their accesses are not checked);
#                  exitcode=0 halt_on_error=0 (a report does not fail the test: a test fails only
#                  as it would in a normal build, and the reports are read afterwards);
#                  log_path, log_exe_name (one log per process, named after the program).
#   LD_PRELOAD     clone_vfork_as_fork.so, built here: QProcess's vfork-style clone() otherwise
#                  aborts the TSan runtime in every program that starts another (see its header).
#   OMP_TOOL_LIBRARIES  LLVM's archer, when the compiler has one: it tells TSan the order OpenMP
#                  makes (barriers, the ends of parallel regions), which is otherwise invisible.
#   QT_QPA_PLATFORM=offscreen, and the sanitizer runtime's directory on LD_LIBRARY_PATH (Clang
#                  links it shared, see the NS_TSAN block of CMakeLists.txt).
#
# Output: <build dir>/tsan/logs/ (the logs), <build dir>/tsan/ctest.log, and the summary on
# stdout (summarize.py; rerun it with -x N to see the N-th pair's report in full).
# Exit status: ctest's when a test failed, else 3 when there is a report in our code or a
# runtime failure (summarize.py --check), else 0.
# Slow: several times a normal run, so a test with a time limit of its own can trip it
# (ndm_test_medianfilter's 120 s per case, with chunks of one frame).
set -u
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
build="$(cd "${1:?usage: run-ctest.sh <build dir> [ctest regex]}" && pwd)" || exit 2
regex="${2:-}"
grep -q '^NS_TSAN:BOOL=ON' "$build/CMakeCache.txt" 2>/dev/null \
    || { echo "run-ctest.sh: $build is not an NS_TSAN build (configure with -DNS_TSAN=ON)" >&2; exit 2; }

out="$build/tsan"
logs="$out/logs"
rm -rf "${logs:?}"
mkdir -p "$logs" || exit 2

cxx=$(sed -n 's/^CMAKE_CXX_COMPILER:[A-Z]*=//p' "$build/CMakeCache.txt")
cc=$(sed -n 's/^CMAKE_C_COMPILER:[A-Z]*=//p' "$build/CMakeCache.txt")
"${cc:-cc}" -shared -fPIC -O1 -o "$out/clone_vfork_as_fork.so" "$here/clone_vfork_as_fork.c" -ldl \
    || { echo "run-ctest.sh: could not build clone_vfork_as_fork.so" >&2; exit 2; }

export TSAN_OPTIONS="suppressions=$here/qt.supp ignore_noninstrumented_modules=1 exitcode=0 halt_on_error=0 report_signal_unsafe=0 second_deadlock_stack=1 history_size=4 log_path=$logs/tsan log_exe_name=1"
export LD_PRELOAD="$out/clone_vfork_as_fork.so${LD_PRELOAD:+:$LD_PRELOAD}"
export QT_QPA_PLATFORM=offscreen
rt=$("$cxx" -print-file-name=libclang_rt.tsan-x86_64.so 2>/dev/null)
if [ -f "$rt" ]; then
    rtdir=$(dirname "$rt")
    export LD_LIBRARY_PATH="$rtdir${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
fi
archer=$("$cxx" -print-file-name=libarcher.so 2>/dev/null)
if [ ! -f "$archer" ]; then
    # Debian/Ubuntu install it with the LLVM libraries, not in the compiler's resource directory.
    archer="$(dirname "$(dirname "$(dirname "$(dirname "$(dirname "$rt")")")")")/libarcher.so"
fi
if [ -f "$archer" ]; then
    export OMP_TOOL_LIBRARIES="$archer" ARCHER_OPTIONS="verbose=0"
else
    echo "run-ctest.sh: no libarcher.so: OpenMP regions will show false races" >&2
fi

(cd "$build" && ctest ${regex:+-R "$regex"}) > "$out/ctest.log" 2>&1
rc=$?
tail -n 15 "$out/ctest.log"
echo
python3 "$here/summarize.py" "$logs" --check
found=$?
[ $rc -ne 0 ] && exit $rc
exit $found
