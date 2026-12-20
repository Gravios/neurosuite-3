#!/usr/bin/env bash
# bash runner for the shared chain-of-custody conformance vectors.
#
# Executes the SAME custody_vectors.tsv that the C++ and Python tests run,
# against the bash mirror ndm_custody.  One table, three runners.
#
# Run from anywhere:  bash src/ndmanager-plugins/test/test_custody_conformance.sh
set -u
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "$HERE/../scripts/ndm_custody"
VECTORS="${1:-$HERE/../../libneurosuite-core/test/custody_vectors.tsv}"

# Split a tab-separated line into array F, preserving empty fields.  (bash's
# read -a collapses runs of tabs because tab is IFS whitespace, so we cannot
# use it here.)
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

ran=0; fail=0
TMP="$(mktemp -d)" || exit 1; B="$TMP/sess"
trap 'rm -rf "$TMP"' EXIT

while IFS= read -r line; do
    [ -z "$line" ] && continue
    [[ "$line" == \#* ]] && continue
    split_tab "$line"
    kind="${F[0]}"
    ran=$((ran+1))
    case "$kind" in
        classify)
            got="$(ndm_classify "${F[1]}")"
            [ "$got" = "${F[2]}" ] || { echo "FAIL classify ${F[1]} -> ${F[2]} (got $got)"; fail=$((fail+1)); }
            ;;
        method_of)
            got="$(ndm_method_of "${F[1]}")"
            [ "$got" = "${F[2]:-}" ] || { echo "FAIL method_of ${F[1]} -> '${F[2]:-}' (got '$got')"; fail=$((fail+1)); }
            ;;
        parse_anchor)
            ndm_parse_anchor "${F[1]}"
            want_ok="${F[7]:-0}"; ok=1
            [ "$NDM_A_OK" = "$want_ok" ] || ok=0
            if [ "$want_ok" = 1 ]; then
                { [ "$NDM_A_BASE" = "${F[2]:-}" ] && [ "$NDM_A_TYPE" = "${F[3]:-}" ] && \
                  [ "$NDM_A_METHOD" = "${F[4]:-}" ] && [ "$NDM_A_GROUP" = "${F[5]:-}" ] && \
                  [ "$NDM_A_SUFFIX" = "${F[6]:-}" ]; } || ok=0
            fi
            [ "$ok" = 1 ] || { echo "FAIL parse_anchor ${F[1]} (ok=$NDM_A_OK base=$NDM_A_BASE type=$NDM_A_TYPE method=$NDM_A_METHOD grp=$NDM_A_GROUP sfx=$NDM_A_SUFFIX)"; fail=$((fail+1)); }
            ;;
        resolve)
            IFS=',' read -r -a sufs <<< "${F[1]}"
            for s in "${sufs[@]}"; do [ -n "$s" ] && : > "$B.$s"; done
            path="$(ndm_resolve "$B" "${F[2]}" "${F[3]}" "${F[4]}")"
            if [ -f "$path" ]; then found=1; else found=0; fi
            want_found="${F[6]:-0}"
            { [ "${path##*/}" = "${F[5]}" ] && [ "$found" = "$want_found" ]; } || \
                { echo "FAIL resolve ${F[2]}/${F[3]}/${F[4]} -> ${F[5]} found=$want_found (got ${path##*/} found=$found)"; fail=$((fail+1)); }
            for s in "${sufs[@]}"; do [ -n "$s" ] && rm -f "$B.$s"; done
            ;;
        resolve_any)
            # Shared artifacts: one physical copy whatever token it carries.
            # Same columns as resolve; F[4] is the PREFERRED method.
            IFS=',' read -r -a sufs <<< "${F[1]}"
            for s in "${sufs[@]}"; do [ -n "$s" ] && : > "$B.$s"; done
            path="$(ndm_resolve_any "$B" "${F[2]}" "${F[3]}" "${F[4]}")"
            if [ -f "$path" ]; then found=1; else found=0; fi
            want_found="${F[6]:-0}"
            { [ "${path##*/}" = "${F[5]}" ] && [ "$found" = "$want_found" ]; } || \
                { echo "FAIL resolve_any [${F[1]}] ${F[2]}/${F[3]}/'${F[4]}' -> ${F[5]} found=$want_found (got ${path##*/} found=$found)"; fail=$((fail+1)); }
            for s in "${sufs[@]}"; do [ -n "$s" ] && rm -f "$B.$s"; done
            ;;
        supersampled_res)
            # ONE tick .res per factor, named after the shared base-rate .res.
            IFS=',' read -r -a sufs <<< "${F[1]}"
            for s in "${sufs[@]}"; do [ -n "$s" ] && : > "$B.$s"; done
            path="$(ndm_supersampled_res "$B" "${F[2]}" "${F[3]}" "${F[4]}")" || true
            if [ -f "$path" ]; then found=1; else found=0; fi
            want_found="${F[6]:-0}"
            { [ "${path##*/}" = "${F[5]}" ] && [ "$found" = "$want_found" ]; } || \
                { echo "FAIL supersampled_res [${F[1]}] ${F[2]}/${F[3]}/'${F[4]}' -> ${F[5]} found=$want_found (got ${path##*/} found=$found)"; fail=$((fail+1)); }
            for s in "${sufs[@]}"; do [ -n "$s" ] && rm -f "$B.$s"; done
            ;;
        method_token)
            ndm_parse_method_token "${F[1]}"
            { [ "$NDM_M_FAMILY" = "${F[2]:-}" ] && [ "$NDM_M_KIND" = "${F[3]:-}" ] && \
              [ "$NDM_M_ORDER" = "${F[4]:-}" ]; } || \
                { echo "FAIL method_token ${F[1]} -> ${F[2]:-}/${F[3]:-}/${F[4]:-} (got $NDM_M_FAMILY/$NDM_M_KIND/$NDM_M_ORDER)"; fail=$((fail+1)); }
            ;;
        is_stderiv)
            if ndm_is_stderiv_method "${F[1]}"; then got=1; else got=0; fi
            [ "$got" = "${F[2]:-0}" ] || { echo "FAIL is_stderiv ${F[1]} -> ${F[2]:-0} (got $got)"; fail=$((fail+1)); }
            ;;
        waveform_token)
            got="$(ndm_waveform_token "${F[1]}")"
            [ "$got" = "${F[2]:-}" ] || { echo "FAIL waveform_token ${F[1]} -> ${F[2]:-} (got $got)"; fail=$((fail+1)); }
            ;;
        supersample_of)
            got="$(ndm_supersample_of "${F[1]}")"
            [ "$got" = "${F[2]:-1}" ] || { echo "FAIL supersample_of ${F[1]} -> ${F[2]:-1} (got $got)"; fail=$((fail+1)); }
            ;;
        base_rate_token)
            got="$(ndm_base_rate_token "${F[1]}")"
            [ "$got" = "${F[2]:-}" ] || { echo "FAIL base_rate_token ${F[1]} -> ${F[2]:-} (got $got)"; fail=$((fail+1)); }
            ;;
        method_lag)
            ndm_parse_method_token "${F[1]}"
            [ "${NDM_M_LAG:-0}/${NDM_M_DIMS:-0}" = "${F[2]:-0}/${F[3]:-0}" ] || \
                { echo "FAIL method_lag ${F[1]} -> ${F[2]:-0}/${F[3]:-0} (got ${NDM_M_LAG:-0}/${NDM_M_DIMS:-0})"; fail=$((fail+1)); }
            ;;
        supersampled_token)
            got="$(ndm_supersampled_token "${F[1]}" "${F[2]}")"
            [ "$got" = "${F[3]:-}" ] || { echo "FAIL supersampled_token ${F[1]} x${F[2]} -> ${F[3]:-} (got $got)"; fail=$((fail+1)); }
            ;;
        drops_last)
            if ndm_sdiff_drops_last "${F[1]}"; then got=1; else got=0; fi
            [ "$got" = "${F[2]:-0}" ] || { echo "FAIL drops_last ${F[1]} -> ${F[2]:-0} (got $got)"; fail=$((fail+1)); }
            ;;
        *)
            echo "FAIL unknown vector kind '$kind'"; fail=$((fail+1)) ;;
    esac
done < "$VECTORS"

echo "custody conformance (bash): $ran checks, $fail failed"
if [ "$fail" = 0 ]; then echo "ALL CUSTODY CONFORMANCE TESTS PASS"; exit 0; else exit 1; fi
