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
    if [[ "$A840_VARIANT" == "gen8-universal-plus" ]]; then
        # This context-aware fixer operates only inside tu_CreateDevice() and
        # uses the physical_device handle, not tu_device locals from another scope.
        python3 "$FORGE_DIR/fix_concurrent_binning.py" --mesa-dir "$MESA_DIR"
        # A840 compute compiler optimization: forward branch stores to matching post-merge loads.
        python3 "$FORGE_DIR/apply_a840_compute_store_forward.py" --mesa-dir "$MESA_DIR"
        # A840-only LDIB selection for proven uniform-address 32-bit SSBO loads.
        python3 "$FORGE_DIR/apply_a840_uniform_ssbo_ldib.py" --mesa-dir "$MESA_DIR"
        # A840 compute register allocation: target up to 32 waves where hardware permits it.
        python3 "$FORGE_DIR/apply_a840_compute_wave_pressure.py" --mesa-dir "$MESA_DIR"
        # A840-only affine integer-multiply strength reduction before compute loop unrolling.
        python3 "$FORGE_DIR/apply_a840_loop_strength_reduce.py" --project-root "$HERE/../.." --mesa-dir "$MESA_DIR"
        # A840 compute: aggressively unroll known loops to expose memory-level parallelism.
        python3 "$FORGE_DIR/apply_a840_aggressive_unroll.py" --mesa-dir "$MESA_DIR"
        # A840 compute: linear work-item order only for shared-memory, non-quad shaders.
        python3 "$FORGE_DIR/apply_a840_shared_compute_order.py" --mesa-dir "$MESA_DIR"
        # Exact-A840 scheduling candidates: scalar-ALU policy and linear compute workgroup launch.
        python3 "$FORGE_DIR/apply_a840_compute_candidates.py" --mesa-dir "$MESA_DIR"
        # A840-only branch selection for leaf blocks containing expensive SFU operations.
        python3 "$FORGE_DIR/apply_a840_sfu_branch.py" --mesa-dir "$MESA_DIR"
        # A8XX graphics state: use the per-MRT LRZ component mask and Qualcomm-matched resolve control.
        python3 "$FORGE_DIR/apply_a840_graphics_state.py" --mesa-dir "$MESA_DIR"
        # Contextual per-render-pass history partitioning; runtime opt-in.
        python3 "$FORGE_DIR/apply_a840_workload_genome.py" --mesa-dir "$MESA_DIR"
        # Hardware-timestamp telemetry, exact A840 guard, no extra GPU commands.
        python3 "$FORGE_DIR/apply_a840_telemetry.py" --mesa-dir "$MESA_DIR"
        # SAGE: sample-balanced, confidence-aware GMEM/SYSMEM policy; opt-in at runtime.
        python3 "$FORGE_DIR/apply_a840_sage_policy.py" --mesa-dir "$MESA_DIR"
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
        python3 "$FORGE_DIR/optimize_a840_gmem_alloc.py" --mesa-dir "$MESA_DIR"
    fi

    # Experimental GMEM transient-attachment lifetime-slot capacity promotion.
    # Default off; installed only for the exact A840 chip and explicit opt-in.
    if [[ "${A840_GMEM_LIFETIME_ALIAS:-false}" == "true" || "${A840_GMEM_LIFETIME_ALIAS:-0}" == "1" ]]; then
        [[ "$A840_VARIANT" == "gen8-universal-plus" ]] || {
            echo "[A840v2][FATAL] A840_GMEM_LIFETIME_ALIAS requires gen8-universal-plus" >&2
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
