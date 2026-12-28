#!/usr/bin/env bash
set -Eeuo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"

# The A840v2 path is opt-in. All existing A6xx/A7xx/Wayland/Linux/perf workflows
# continue to run the original builder unchanged unless this exact flag is set.
if [[ "${A840V2_SAFE_PIPELINE:-0}" == "1" ]]; then
    exec bash "$ROOT/build_turnip_a840.sh" "$@"
fi

exec bash "$ROOT/build_turnip_legacy.sh" "$@"
