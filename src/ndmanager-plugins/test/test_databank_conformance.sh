#!/usr/bin/env bash
# bash runner for the databank layout vectors (databank_vectors.tsv), against
# ndm_custody's ndm_group_base / ndm_locate_session / ndm_group_files.
#
#   bash src/ndmanager-plugins/test/test_databank_conformance.sh [vectors]
set -u
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "$HERE/../scripts/ndm_custody"
VECTORS="${1:-$HERE/../../libneurosuite-core/test/databank_vectors.tsv}"

split_tab() {
    local s="$1"
    F=()
    while true; do
        F+=("${s%%$'\t'*}")
        case "$s" in
            *$'\t'*) s="${s#*$'\t'}" ;;
            *) break ;;
        esac
    done
}

touch_with() { mkdir -p "$(dirname "$1")"; printf '%b' "${2:-x}" > "$1"; }
rel() { local r; r="$(realpath -m --relative-to="$1" "$2")"; [ "$r" = . ] && r=""; echo "$r"; }

ran=0; fail=0; row=0
TMP="$(mktemp -d)" || exit 1
trap 'rm -rf "$TMP"' EXIT
bad() { echo "FAIL $*"; fail=$((fail+1)); }

while IFS= read -r line; do
    [ -z "$line" ] && continue
    [[ "$line" == \#* ]] && continue
    split_tab "$line"
    row=$((row+1)); ran=$((ran+1))
    C="$TMP/r$row"; mkdir -p "$C"
    case "${F[0]}" in
        databank)
            got="$(ndm_databank_text "${F[1]}")"
            want="${F[2]} ${F[3]} ${F[4]} ${F[5]} ${F[6]}"
            [ "$got" = "$want" ] || bad "databank [${F[1]}] -> $want (got $got)"
            ;;
        group_dir)
            got="$(ndm_group_dir_of "${F[1]}" "${F[2]}" "${F[3]}" "${F[4]}")"
            [ "$got" = "${F[5]}" ] || bad "group_dir ${F[1]} ${F[3]}/${F[4]} -> '${F[5]}' (got '$got')"
            ;;
        session_dir_of)
            got="$(ndm_session_dir_of "${F[1]}" "${F[2]}")"
            [ "$got" = "${F[3]}" ] || bad "session_dir_of ${F[1]} ${F[2]} -> ${F[3]} (got $got)"
            ;;
        locate)
            [ "${F[1]}" != - ] && touch_with "$C/${F[1]}" "${F[2]}"
            touch_with "$C/${F[3]}"
            ndm_locate_session "$C/${F[3]}" 2>/dev/null
            got="$(rel "$C" "$NDM_S_DIR") $NDM_S_NAME $NDM_S_LAYOUT $NDM_S_OK"
            want="${F[4]} ${F[5]} ${F[6]} ${F[7]}"
            [ "$got" = "$want" ] || bad "locate ${F[3]} -> '$want' (got '$got')"
            ;;
        group_base)
            touch_with "$C/s.yaml" "${F[1]}"
            IFS=',' read -r -a dirs <<< "${F[2]}"
            for d in "${dirs[@]}"; do [ -n "$d" ] && mkdir -p "$C/$d"; done
            got="$(rel "$C" "$(ndm_group_base "$C/s" "${F[3]}" "${F[4]}")")"
            [ "$got" = "${F[5]}" ] || bad "group_base [${F[1]}] [${F[2]}] ${F[3]} {${F[4]}} -> ${F[5]} (got $got)"
            ;;
        group_files)
            touch_with "$C/s.yaml" "${F[1]}"
            IFS=',' read -r -a files <<< "${F[2]}"
            for p in "${files[@]}"; do [ -n "$p" ] && touch_with "$C/$p"; done
            got="$(ndm_group_files "$C/s" "${F[3]}" | xargs -r -n1 basename | paste -sd, -)"
            [ "$got" = "${F[4]}" ] || bad "group_files [${F[2]}] ${F[3]} -> ${F[4]} (got $got)"
            ;;
        group_of_file)
            got="$(_ndm_resolve_io group-of-file "${F[1]}" "${F[2]}")"
            [ "$got" = "${F[3]}" ] || bad "group_of_file ${F[1]} (${F[2]}) -> ${F[3]} (got $got)"
            ;;
        flat_files)
            IFS=',' read -r -a files <<< "${F[1]}"
            for p in "${files[@]}"; do [ -n "$p" ] && touch_with "$C/$p"; done
            got="$(ndm_flat_group_files "$C" "${F[2]}")"
            [ "$got" = "${F[3]}" ] || bad "flat_files [${F[1]}] ${F[2]} -> ${F[3]} (got $got)"
            ;;
        *)
            bad "unknown vector kind '${F[0]}'"
            ;;
    esac
done < "$VECTORS"

# a writer's directory: made in a units session, refused in one this program does not know
C="$TMP/ensure"; mkdir -p "$C"
touch_with "$C/s.yaml" 'databank: {layout: units, version: 1}'
got="$(ndm_group_dir_ensure "$C/s" 4)"; ran=$((ran+1))
[ -d "$C/units/probe_0001/spk_group_0004" ] && [ "$(rel "$C" "$got")" = units/probe_0001/spk_group_0004 ] \
    || bad "ndm_group_dir_ensure makes the group's directory (got $got)"
touch_with "$C/s.yaml" 'databank: {layout: units, version: 9}'; ran=$((ran+1))
if ndm_group_dir_ensure "$C/s" 5 2>/dev/null; then bad "ndm_group_dir_ensure refuses a layout version not known"; fi

echo "databank conformance (bash): $ran checks, $fail failed"
[ "$fail" = 0 ] && echo "ALL DATABANK CONFORMANCE TESTS PASS"
[ "$fail" = 0 ]
