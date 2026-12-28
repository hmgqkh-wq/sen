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
    exec python3 "$HERE/../a840/apply_variant.py" "$A840_VARIANT" "$1"
fi

exec bash "$HERE/apply_common_legacy.sh" "$@"
