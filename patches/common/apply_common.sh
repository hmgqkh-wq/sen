#!/usr/bin/env bash
set -Eeuo pipefail

HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"

# Only the explicitly selected A840v2 workflow enters the fail-closed patch path.
# All old build workflows continue to run the original common patch logic.
if [[ "${A840V2_SAFE_PIPELINE:-0}" == "1" ]]; then
    : "${A840_VARIANT:?A840_VARIANT is required for the A840v2 safe patch path}"
    [[ $# -eq 1 ]] || {
        echo "[A840v2][FATAL] usage: apply_common.sh <mesa-source-dir>" >&2
        exit 2
    }

    MESA_DIR="$1"
    python3 "$HERE/../a840/apply_variant.py" "$A840_VARIANT" "$MESA_DIR"

    FORGE_DIR="$HERE/../../performance/a840-forge"
    A840_EXPERIMENT_PROFILE="${A840_EXPERIMENT_PROFILE:-full}"
    case "$A840_EXPERIMENT_PROFILE" in
        baseline|compute|graphics|full) ;;
        *) echo "[A840v2][FATAL] unknown A840_EXPERIMENT_PROFILE: $A840_EXPERIMENT_PROFILE" >&2; exit 2 ;;
    esac

    if [[ "$A840_VARIANT" != "gen8-universal-plus" && "$A840_EXPERIMENT_PROFILE" != "full" ]]; then
        echo "[A840v2][FATAL] experiment profiles require gen8-universal-plus" >&2
        exit 2
    fi

    if [[ "$A840_VARIANT" == "gen8-universal-plus" ]]; then
        # The conservative concurrent-binning guard is common to all profiles;
        # it remains disabled unless the exact A840 KGSL opt-in is requested.
        python3 "$FORGE_DIR/fix_concurrent_binning.py" --mesa-dir "$MESA_DIR"

        # Compute-only experiments: compiler scheduling and NIR transformations.
        if [[ "$A840_EXPERIMENT_PROFILE" == "compute" || "$A840_EXPERIMENT_PROFILE" == "full" ]]; then
            python3 "$FORGE_DIR/apply_a840_compute_store_forward.py" --mesa-dir "$MESA_DIR"
            python3 "$FORGE_DIR/apply_a840_uniform_ssbo_ldib.py" --mesa-dir "$MESA_DIR"
            python3 "$FORGE_DIR/apply_a840_loop_strength_reduce.py" --project-root "$HERE/../.." --mesa-dir "$MESA_DIR"
            python3 "$FORGE_DIR/apply_a840_aggressive_unroll.py" --mesa-dir "$MESA_DIR"
            python3 "$FORGE_DIR/apply_a840_shared_compute_order.py" --mesa-dir "$MESA_DIR"
            python3 "$FORGE_DIR/apply_a840_compute_candidates.py" --mesa-dir "$MESA_DIR"
            python3 "$FORGE_DIR/apply_a840_sfu_branch.py" --mesa-dir "$MESA_DIR"
        fi

        # Graphics-only experiments: GMEM policy, pass history and LRZ/resolve state.
        if [[ "$A840_EXPERIMENT_PROFILE" == "graphics" || "$A840_EXPERIMENT_PROFILE" == "full" ]]; then
            python3 "$FORGE_DIR/apply_a840_graphics_state.py" --mesa-dir "$MESA_DIR"
            python3 "$FORGE_DIR/apply_a840_workload_genome.py" --mesa-dir "$MESA_DIR"
        fi

        # Identical opt-in telemetry is present in every profile for fair comparison.
        python3 "$FORGE_DIR/apply_a840_telemetry.py" --mesa-dir "$MESA_DIR"

        # SAGE consumes the existing timestamp history; install it after telemetry.
        if [[ "$A840_EXPERIMENT_PROFILE" == "graphics" || "$A840_EXPERIMENT_PROFILE" == "full" ]]; then
            python3 "$FORGE_DIR/apply_a840_sage_policy.py" --mesa-dir "$MESA_DIR"
        fi
        REQUIRE_A840_OPTIN=(--require-a840-optin)
    else
        REQUIRE_A840_OPTIN=()
    fi
    # Optional, isolated A840-only compiler candidate. The default workflow
    # keeps the stable universal-plus code path unchanged.
    if [[ "${A840_UBO_COALESCE_64:-false}" == "true" || "${A840_UBO_COALESCE_64:-0}" == "1" ]]; then
        [[ "$A840_VARIANT" == "gen8-universal-plus" ]] || {
            echo "[A840v2][FATAL] A840_UBO_COALESCE_64 requires gen8-universal-plus" >&2
            exit 2
        }
        [[ "$A840_EXPERIMENT_PROFILE" == "compute" || "$A840_EXPERIMENT_PROFILE" == "full" ]] || {
            echo "[A840v2][FATAL] UBO coalescing requires compute or full experiment profile" >&2
            exit 2
        }
        python3 "$FORGE_DIR/apply_ubo_candidate.py" \
            --project-root "$HERE/../.." \
            --mesa-dir "$MESA_DIR" \
            --variant "$A840_VARIANT" \
            --report "${A840_OUTPUT_DIR:-$PWD}/a840-ubo64-candidate.json"
    fi

    # Experimental exact GMEM block packing. Default off; A840-only at runtime.
    if [[ "${A840_GMEM_MAXIMIZE:-false}" == "true" || "${A840_GMEM_MAXIMIZE:-0}" == "1" ]]; then
        [[ "$A840_VARIANT" == "gen8-universal-plus" ]] || {
            echo "[A840v2][FATAL] A840_GMEM_MAXIMIZE requires gen8-universal-plus" >&2
            exit 2
        }
        [[ "$A840_EXPERIMENT_PROFILE" == "graphics" || "$A840_EXPERIMENT_PROFILE" == "full" ]] || {
            echo "[A840v2][FATAL] A840_GMEM_MAXIMIZE requires graphics or full experiment profile" >&2
            exit 2
        }
        python3 "$FORGE_DIR/optimize_a840_gmem_alloc.py" --mesa-dir "$MESA_DIR"
    fi

    # Experimental GMEM transient-attachment lifetime-slot capacity promotion.
    # Default off; installed only for the exact A840 chip and explicit opt-in.
    if [[ "${A840_GMEM_LIFETIME_ALIAS:-false}" == "true" || "${A840_GMEM_LIFETIME_ALIAS:-0}" == "1" ]]; then
        [[ "$A840_VARIANT" == "gen8-universal-plus" ]] || {
            echo "[A840v2][FATAL] A840_GMEM_LIFETIME_ALIAS requires gen8-universal-plus" >&2
            exit 2
        }
        [[ "$A840_EXPERIMENT_PROFILE" == "graphics" || "$A840_EXPERIMENT_PROFILE" == "full" ]] || {
            echo "[A840v2][FATAL] A840_GMEM_LIFETIME_ALIAS requires graphics or full experiment profile" >&2
            exit 2
        }
        python3 "$FORGE_DIR/optimize_a840_gmem_lifetime.py" --mesa-dir "$MESA_DIR"
    fi

    # Compare deterministic A840 attachment-allocation orders after all selected
    # GMEM allocator candidates have installed their final tu_gmem_alloc API.
    if [[ "${A840_GMEM_MAXIMIZE:-false}" == "true" || "${A840_GMEM_MAXIMIZE:-0}" == "1" || \
          "${A840_GMEM_LIFETIME_ALIAS:-false}" == "true" || "${A840_GMEM_LIFETIME_ALIAS:-0}" == "1" ]]; then
        python3 "$FORGE_DIR/apply_a840_gmem_packing.py" --mesa-dir "$MESA_DIR"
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
