#!/usr/bin/env bash
set -Eeuo pipefail

HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"

# Only the explicitly selected A840v2 workflow enters the fail-closed patch path.
# All old build workflows continue to use their original common patch logic.
if [[ "${A840V2_SAFE_PIPELINE:-0}" == "1" ]]; then
    : "${A840_VARIANT:?A840_VARIANT is required for the A840v2 safe patch path}"
    [[ $# -eq 1 ]] || {
        echo "[A840v2][FATAL] usage: apply_common.sh <mesa-source-dir>" >&2
        exit 2
    }

    MESA_DIR="$1"
    python3 "$HERE/../a840/apply_variant.py" "$A840_VARIANT" "$MESA_DIR"

    FORGE_DIR="$HERE/../../performance/a840-forge"
    if [[ "$A840_VARIANT" == "gen8-universal-plus" ]]; then
        # This context-aware fixer operates only inside tu_CreateDevice() and
        # uses the physical_device handle, not tu_device locals from another scope.
        python3 "$FORGE_DIR/fix_concurrent_binning.py" --mesa-dir "$MESA_DIR"
        REQUIRE_A840_OPTIN=(--require-a840-optin)
    else
        REQUIRE_A840_OPTIN=()
    fi

    AUDIT_DIR="${A840_OUTPUT_DIR:-$PWD}"
    mkdir -p "$AUDIT_DIR"
    python3 "$FORGE_DIR/audit_a840.py" \
        --mesa-dir "$MESA_DIR" \
        --output "$AUDIT_DIR/a840-forge-audit.json" \
        "${REQUIRE_A840_OPTIN[@]}"
    exit 0
fi

exec bash "$HERE/apply_common_legacy.sh" "$@"
