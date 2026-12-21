#!/usr/bin/env bash
# lint.sh — the fast checks that need no build: run before sending a patch,
# and by the `lint` job in .github/workflows/ci-linux.yml.
#
#   scripts/lint.sh            # from anywhere inside the repository
#
# 1. bash -n (zsh -n for zsh scripts, when zsh is installed) on every tracked
#    shell script, found by shebang or, without one, by .sh.
# 2. ruff on every tracked Python file (found by .py or shebang), with the
#    rules of ruff.toml at the top -- fiber-kit's, so both repositories are
#    held to one style.  The tree is clean against them; keep it so.
# 3. No tracked file matches .gitignore (generated output committed by hand).
# 4. The build-system invariants (tests/cmake_invariants.cmake), which need
#    only cmake.
# 5. The Metal kernels (*.metal), with scripts/msl_lint.py: the signature rules
#    only Apple's run-time compiler enforces (position/size attributes all of
#    one vector width; no repeated buffer/threadgroup index), so they fail
#    here and not first on a Mac.
#
# Vendored code (libsamplerate) is skipped.  Exits non-zero if any check fails.
set -u
root=$(git -C "$(dirname "$0")" rev-parse --show-toplevel) || exit 2
cd "$root" || exit 2

fail=0
section() { printf '\n== %s\n' "$1"; }

# Tracked files, NUL-safe, without the vendored tree.
mapfile -d '' files < <(git ls-files -z | grep -zv 'libsamplerate')

# The shebang decides the language; without one, the extension does.
shells=() zshs=() pys=()
for f in "${files[@]}"; do
    [ -f "$f" ] || continue
    first=$(head -c 128 "$f" 2>/dev/null | head -n 1 | tr -d '\0')
    case "$first" in
        '#!'*python*) pys+=("$f"); continue ;;
        '#!'*zsh*)    zshs+=("$f"); continue ;;
        '#!'*bash*|'#!'*/sh|'#!'*/sh' '*) shells+=("$f"); continue ;;
    esac
    case "$f" in
        *.sh) shells+=("$f") ;;
        *.py) pys+=("$f") ;;
    esac
done

section "bash -n (${#shells[@]} scripts)"
bad=0
for f in "${shells[@]}"; do
    if ! out=$(bash -n "$f" 2>&1); then
        printf 'FAIL %s\n%s\n' "$f" "$out"; bad=1
    fi
done
[ $bad -eq 0 ] && echo "ok" || fail=1

section "bash scripts use #!/usr/bin/env bash"
# /bin/bash is bash 3.2 on macOS; the scripts need 4+, which Homebrew puts
# first on PATH (doc/INSTALL.md, macOS).
bad=0
for f in "${shells[@]}"; do
    IFS= read -r first < "$f" || true
    case "$first" in
        '#!/bin/bash'*|'#! /bin/bash'*|'#!/usr/bin/bash'*)
            printf 'FAIL %s: %s (use #!/usr/bin/env bash)\n' "$f" "$first"; bad=1 ;;
    esac
done
[ $bad -eq 0 ] && echo "ok" || fail=1

section "no GNU-only tool options in the installed scripts (macOS has the BSD tools)"
# The scripts under src/ are installed and run on macOS too (the developer
# tools in scripts/ are not checked).  Each pattern is GNU-only, or read
# differently by the BSD tool; the portable forms are in ndm_functions
# ("Portable stand-ins").
gnuisms=(
    'sed -i( |$)'          # BSD -i takes the next word as the suffix: ndm_sed_inplace / sed -i.bak
    'sed -r'               # -E on both
    'grep -[a-zA-Z]*P'     # no -P in BSD grep: sed -nE 's/.../\1/p'
    'stat -c'              # ndm_file_size, or wc -c <
    'mktemp -p'            # mktemp ./name.XXXXXX
    'readlink -f'          # no -f on older macOS
    '(^|[^_])nproc'        # ndm_ncpus, or getconf _NPROCESSORS_ONLN
)
bad=0
for f in "${shells[@]}"; do
    [[ "$f" == src/* ]] || continue
    for re in "${gnuisms[@]}"; do
        # code only: drop comment lines and the stand-ins' own fallbacks
        hits=$(grep -nE -- "$re" "$f" | grep -vE '^[0-9]+:[[:space:]]*#' | grep -v 'ndm-lint: allow')
        [ -n "$hits" ] && { printf 'FAIL %s: %s\n' "$f" "$hits"; bad=1; }
    done
done
[ $bad -eq 0 ] && echo "ok" || fail=1

section "a failed mktemp stops the script"
# With /tmp full (or not writable) mktemp prints an error and the name comes
# back empty: "$TMP/out" is then /out, and a test's "$TMP/bin/<engine>" stub
# overwrote the installed engine in /bin (2026-12-20).  Every $(mktemp ...)
# goes with "|| exit" (or another handler) on its line.
bad=0
for f in "${shells[@]}" ${zshs[@]+"${zshs[@]}"}; do
    hits=$(grep -nE '\$\(mktemp|`mktemp' "$f" | grep -vE '^[0-9]+:[[:space:]]*#' | grep -v '||' | grep -v 'ndm-lint: allow')
    [ -n "$hits" ] && { printf 'FAIL %s: %s\n' "$f" "$hits"; bad=1; }
done
[ $bad -eq 0 ] && echo "ok" || fail=1

if [ ${#zshs[@]} -gt 0 ]; then
    section "zsh -n (${#zshs[@]} scripts)"
    if command -v zsh >/dev/null 2>&1; then
        bad=0
        for f in "${zshs[@]}"; do
            if ! out=$(zsh -n "$f" 2>&1); then
                printf 'FAIL %s\n%s\n' "$f" "$out"; bad=1
            fi
        done
        [ $bad -eq 0 ] && echo "ok" || fail=1
    else
        echo "skipped: zsh not installed"
    fi
fi

section "ruff, the rules of ruff.toml (fiber-kit's) (${#pys[@]} files)"
if command -v ruff >/dev/null 2>&1; then
    ruff check --no-cache --quiet "${pys[@]}" && echo "ok" || fail=1
else
    echo "FAIL ruff not installed (python3 -m pip install ruff)"; fail=1
fi

section "no Python reads a pickle (${#pys[@]} files)"
# np.load(..., allow_pickle=True), pickle.load and joblib.load run whatever code a file carries: a .npz
# or a model from a shared folder could run code when it is opened (security review 2026-12-21).  What
# neurosuite-3 writes holds numbers and text; the one conversion of an old pickled model the user
# trusts is marked "ndm-lint: allow-pickle".
bad=0
for f in "${pys[@]}"; do
    hits=$(grep -nE 'allow_pickle *= *True|pickle\.loads?\(|joblib\.load\(|dill\.load|shelve\.open' "$f" \
           | grep -vE '^[0-9]+:[[:space:]]*#' | grep -v 'ndm-lint: allow-pickle')
    [ -n "$hits" ] && { printf 'FAIL %s: %s\n' "$f" "$hits"; bad=1; }
done
[ $bad -eq 0 ] && echo "ok" || fail=1

section "no generated files tracked"
# A tracked file that .gitignore would ignore is generated output that was
# committed by hand (configure logs, Doxygen HTML, compile databases, ...).
mapfile -t ignored < <(git ls-files -ci --exclude-standard)
if [ ${#ignored[@]} -eq 0 ]; then
    echo "ok"
else
    printf 'FAIL tracked but ignored (generated?): %s\n' "${ignored[@]:0:20}"
    [ ${#ignored[@]} -gt 20 ] && echo "     ... and $(( ${#ignored[@]} - 20 )) more"
    fail=1
fi

section "build-system invariants"
if out=$(cmake -DREPO="$root" -P tests/cmake_invariants.cmake 2>&1); then
    echo "ok"
else
    printf '%s\n' "$out" | grep -E 'FAIL|Error|error' ; fail=1
fi

mapfile -t metals < <(git ls-files '*.metal')
section "Metal kernel signatures (${#metals[@]} files)"
if [ ${#metals[@]} -eq 0 ]; then
    echo "ok (none)"
elif python3 scripts/msl_lint.py "${metals[@]}"; then
    echo "ok"
else
    fail=1
fi

printf '\n%s\n' "$([ $fail -eq 0 ] && echo 'lint: all checks passed' || echo 'lint: FAILED')"
exit $fail
