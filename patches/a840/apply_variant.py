#!/usr/bin/env python3
"""Fail-closed application of one pinned A840 patch variant."""
from __future__ import annotations

import hashlib
import json
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MANIFEST_PATH = ROOT / "patches" / "a840" / "rebased" / "manifest.json"
EXPECTED_MESA_COMMIT = "6bdce2d3e53f35b3bed209688bffe83c0757b272"
EXPECTED_SOURCE_SHA256 = "fd128d8bd7de88aca83ef914c581004f27774eba5a37cce20333f18204ca71d8"


def fail(message: str) -> None:
    print(f"[A840v2][FATAL] {message}", file=sys.stderr)
    raise SystemExit(1)


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def scope_a840_concurrent_binning_block(source: str) -> str:
    """Put the A840 opt-in local inside its own scope to keep gotos legal."""
    unscoped = (
        '   /*\n'
        '    * Concurrent binning remains disabled by the conservative A8xx default.\n'
        '    * On the exact Adreno 840 KGSL device, allow an explicit opt-in so it can\n'
        '    * be benchmarked without changing behavior on other GPUs or by default.\n'
        '    * Set TU_A840_CONCURRENT_BINNING=1 to enable this experimental path.\n'
        '    */\n'
        '   const char *a840_concurrent_binning = os_get_option("TU_A840_CONCURRENT_BINNING");\n'
        '   if (device->dev_id.chip_id == 0xffff44050A31 && is_kgsl(instance) &&\n'
        '       a840_concurrent_binning && strcmp(a840_concurrent_binning, "1") == 0)\n'
        '      instance->drirc.perf.allow_concurrent_binning = true;\n'
    )
    scoped = (
        '   {\n'
        '      /*\n'
        '       * Concurrent binning remains disabled by the conservative A8xx default.\n'
        '       * On the exact Adreno 840 KGSL device, allow an explicit opt-in so it can\n'
        '       * be benchmarked without changing behavior on other GPUs or by default.\n'
        '       * Set TU_A840_CONCURRENT_BINNING=1 to enable this experimental path.\n'
        '       */\n'
        '      const char *a840_concurrent_binning = os_get_option("TU_A840_CONCURRENT_BINNING");\n'
        '      if (device->dev_id.chip_id == 0xffff44050A31 && is_kgsl(instance) &&\n'
        '          a840_concurrent_binning && strcmp(a840_concurrent_binning, "1") == 0)\n'
        '         instance->drirc.perf.allow_concurrent_binning = true;\n'
        '   }\n'
    )

    scoped_count = source.count(scoped)
    if scoped_count == 1:
        return source
    if scoped_count != 0:
        fail("A840 concurrent-binning scope guard appears more than once")

    unscoped_count = source.count(unscoped)
    if unscoped_count != 1:
        fail(
            "expected exactly one unscoped A840 concurrent-binning block; "
            f"found {unscoped_count}; refusing an ambiguous source rewrite"
        )

    return source.replace(unscoped, scoped, 1)


def read_features(mesa: Path) -> dict[str, bool]:
    freedreno = mesa / "src" / "freedreno"
    devices = (freedreno / "common" / "freedreno_devices.py").read_text()
    tu_device = (freedreno / "vulkan" / "tu_device.cc").read_text()
    tu_util = (freedreno / "vulkan" / "tu_util.cc").read_text()
    tu_util_h = (freedreno / "vulkan" / "tu_util.h").read_text()
    subgroup = (freedreno / "ir3" / "ir3_lower_subgroups.c").read_text()
    cmd_header = (freedreno / "vulkan" / "tu_cmd_buffer.h").read_text()
    kgsl_h = (freedreno / "vulkan" / "tu_knl.h").read_text()
    kgsl_cc = (freedreno / "vulkan" / "tu_knl_kgsl.cc").read_text()
    ubwc = (mesa / "src" / "util" / "u_gralloc" / "u_gralloc_fallback.c").read_text()
    tu_pipeline_h = (freedreno / "vulkan" / "tu_pipeline.h").read_text()
    tu_pipeline = (freedreno / "vulkan" / "tu_pipeline.cc").read_text()
    tu_cs_h = (freedreno / "vulkan" / "tu_cs.h").read_text()
    tu_cs = (freedreno / "vulkan" / "tu_cs.cc").read_text()
    tu_layout = (freedreno / "vulkan" / "tu_descriptor_set.h").read_text()
    fd6_view = (mesa / "src" / "freedreno" / "fdl" / "fd6_view.cc").read_text()
    tu_drirc = (freedreno / "vulkan" / "tu_drirc_gen.py").read_text()
    turnip_defaults = (freedreno / "vulkan" / "00-turnip-defaults.conf").read_text()
    tu_shader = (freedreno / "vulkan" / "tu_shader.cc").read_text()
    tu_device_path = freedreno / "vulkan" / "tu_device.cc"

    base_start = devices.find("a8xx_base = GPUProps(")
    base_end = devices.find("\na8xx_base_raw_magic_regs", base_start)
    base_block = devices[base_start:base_end] if base_start >= 0 and base_end >= 0 else ""

    return {
        "mesh": (freedreno / "vulkan" / "tu_mesh.cc").is_file()
                and "tu_mesh.cc" in (freedreno / "vulkan" / "meson.build").read_text(),
        "wave32": "HALF_SUBGROUP_SIZE 32" in subgroup,
        "cube": "cube_coord_hang_quirk = True" in devices,
        "bindless": "SP_GFX_BINDLESS_INVALIDATE" in cmd_header,
        "vbo": "alias_handle" in kgsl_h and "kgsl_bo_create_alias" in kgsl_cc,
        "shuffle": "make_shuffle_mixed" in subgroup,
        "deckemu": "TU_DEBUG_DECK_EMU" in tu_util_h and "deck_emu" in tu_util,
        "ubwc_forced": "if (hnd->handle->numInts >= 2) {" in ubwc,
        "nocb_forced": "tu_env.debug |= TU_DEBUG_NO_CONCURRENT_BINNING;" in tu_device,
        "double_threadsize_off": base_block.count("supports_double_threadsize = False,") == 1
                                 and "supports_double_threadsize = True," not in base_block,
        "suspended_chain_flush": "if (suspending && !resuming)" in cmd_header + (freedreno / "vulkan" / "tu_cmd_buffer.cc").read_text()
                                 and "tu_emit_cache_flush<CHIP>(cmd);" in (freedreno / "vulkan" / "tu_cmd_buffer.cc").read_text(),
        "serialized_retained_nir": "struct tu_serialized_nir" in tu_pipeline_h
                                  and "tu_serialize_nir" in tu_pipeline
                                  and "nir_serialize(&blob" in tu_pipeline,
        "cs_bo_reclaim": "initial_size" in tu_cs_h and "last_size / 4 > used" in tu_cs
                         and "cs->next_bo_size" in tu_cs,
        "pipeline_layout_slots": "tu_pipeline_layout_slot" in tu_layout
                                 and "tu_pipeline_layout_entry" in tu_layout,
        "a2_alpha_fixup": "a2_alpha_fixup" in tu_device_path.read_text()
                          and "FDL6_A2_MASK_DWORD" in fd6_view,
        "device_local_only_memory": 'B("tu_expose_device_local_only_memory_type", True,' in tu_drirc
                                    and "tu_expose_device_local_only_memory_type" in turnip_defaults,
        "descriptor_heap": "VK_EXT_descriptor_heap" in tu_device_path.read_text()
                           and (freedreno / "vulkan" / "tu_embedded_sampler_heap.cc").is_file(),
        "descriptor_heap_64byte_guard": "if (!TU_EXPERIMENTAL(DESCRIPTOR_HEAP))" in tu_device_path.read_text()
                                        and "enable_64byte_ssbo = false" in tu_device_path.read_text(),
        "mesh_embedded_samplers": "embedded_samplers" in tu_shader
                                  and "tu_embedded_sampler_heap_get" in tu_shader,
        "a840_concurrent_binning_optin": 'os_get_option("TU_A840_CONCURRENT_BINNING")' in tu_device_path.read_text()
                                         and "device->dev_id.chip_id == 0xffff44050A31" in tu_device_path.read_text()
                                         and "instance->drirc.perf.allow_concurrent_binning = true;" in tu_device_path.read_text(),
    }


def main() -> None:
    if len(sys.argv) != 3:
        fail("usage: apply_variant.py <variant> <mesa-source-dir>")

    variant = sys.argv[1]
    mesa = Path(sys.argv[2]).resolve()
    if not mesa.is_dir() or not (mesa / "src" / "freedreno" / "vulkan").is_dir():
        fail(f"Mesa source directory is missing or invalid: {mesa}")

    if (ROOT / "MESA_SOURCE_COMMIT.txt").read_text().strip() != EXPECTED_MESA_COMMIT:
        fail("MESA_SOURCE_COMMIT.txt differs from the pinned Mesa commit")

    try:
        manifest = json.loads(MANIFEST_PATH.read_text())
    except Exception as exc:
        fail(f"cannot read patch manifest: {exc}")

    if manifest.get("mesa_commit") != EXPECTED_MESA_COMMIT:
        fail("patch manifest Mesa commit mismatch")
    if manifest.get("mesa_source_sha256") != EXPECTED_SOURCE_SHA256:
        fail("patch manifest source archive SHA-256 mismatch")

    variants = manifest.get("variants", {})
    if variant not in variants:
        fail(f"unknown variant '{variant}'; allowed: {', '.join(variants)}")

    entry = variants[variant]
    rel_patch = Path(entry.get("patch", ""))
    if rel_patch.is_absolute() or ".." in rel_patch.parts:
        fail("unsafe patch path in manifest")
    patch_path = (ROOT / rel_patch).resolve()
    if ROOT.resolve() not in patch_path.parents:
        fail("patch path escaped project root")
    if not patch_path.is_file():
        fail(f"patch file is missing: {rel_patch}")

    actual_sha = sha256(patch_path)
    if actual_sha != entry.get("sha256"):
        fail(f"patch SHA-256 mismatch for {variant}: expected {entry.get('sha256')}, got {actual_sha}")
    if patch_path.stat().st_size != int(entry.get("size", -1)):
        fail(f"patch size mismatch for {variant}")

    if patch_path.stat().st_size:
        command = [
            "patch", "--batch", "-p1", "--fuzz=0", "--forward",
            "--no-backup-if-mismatch",
        ]
        result = subprocess.run(command, cwd=mesa, input=patch_path.read_bytes(),
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        output = result.stdout.decode("utf-8", errors="replace")
        print(output, end="")
        if result.returncode != 0:
            fail(f"strict patch application failed for variant {variant} (exit {result.returncode})")
    elif variant != "upstream-minimal":
        fail("an empty patch is permitted only for upstream-minimal")

    # The A840 concurrent-binning opt-in was added after the fail_free_name
    # goto in tu_physical_device_init(). Give that declaration a nested scope:
    # gotos may skip the entire block, but may not jump across initialization
    # of a variable whose scope extends to the function-level label.
    if variant == "gen8-universal-plus":
        tu_device_path = mesa / "src" / "freedreno" / "vulkan" / "tu_device.cc"
        source = tu_device_path.read_text()
        fixed_source = scope_a840_concurrent_binning_block(source)
        if fixed_source != source:
            tu_device_path.write_text(fixed_source)
            print("[A840v2] Scoped concurrent-binning opt-in to keep fail_free_name goto legal.")

    leftovers = list(mesa.rglob("*.rej")) + list(mesa.rglob("*.orig"))
    if leftovers:
        fail(f"patch rejects or backup files exist: {leftovers[:8]}")

    profile = subprocess.run(
        [sys.executable, str(ROOT / "patches" / "a840v2_profile.py")],
        cwd=mesa, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
    )
    print(profile.stdout, end="")
    if profile.returncode:
        fail("A840 profile validation failed")

    actual_features = read_features(mesa)
    expected_features = entry.get("applied_checks")
    if not isinstance(expected_features, dict):
        fail("manifest entry has no expected feature map")
    for feature, expected in expected_features.items():
        if feature not in actual_features or actual_features[feature] is not expected:
            fail(f"{variant}: feature '{feature}' expected {expected}, found {actual_features.get(feature)}")

    print(f"[A840v2] Variant '{variant}' applied and verified (fuzz=0).")
    print(f"[A840v2] Mesa commit: {EXPECTED_MESA_COMMIT}")
    print(f"[A840v2] Patch SHA-256: {actual_sha}")


if __name__ == "__main__":
    main()
