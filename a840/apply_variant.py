#!/usr/bin/env python3
"""Fail-closed application of one pinned A840 patch variant."""
from __future__ import annotations

import hashlib
import json
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MANIFEST_PATH = ROOT / "patches" / "a840" / "rebased" / "manifest.json"
EXPECTED_MESA_COMMIT = "6bdce2d3e53f35b3bed209688bffe83c0757b272"
EXPECTED_SOURCE_SHA256 = "fd128d8bd7de88aca83ef914c581004f27774eba5a37cce20333f18204ca71d8"
A840_MARKER = "Concurrent binning remains disabled by the conservative A8xx default."
A840_INIT_SIGNATURE = re.compile(
    r"\btu_physical_device_init\s*\(\s*"
    r"struct\s+tu_physical_device\s*\*\s*device\s*,\s*"
    r"struct\s+tu_instance\s*\*\s*instance\s*\)\s*\{",
    re.MULTILINE,
)
A840_INIT_CALL = "tu_physical_device_compiler_options_init(device, instance);"


def fail(message: str) -> None:
    print(f"[A840v2][FATAL] {message}", file=sys.stderr)
    raise SystemExit(1)


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def _line_start(source: str, pos: int) -> int:
    return source.rfind("\n", 0, pos) + 1


def _find_matching_brace(source: str, opening: int) -> int:
    """Find a C/C++ closing brace while ignoring comments and quoted strings."""
    depth = 0
    i = opening
    state = "code"
    while i < len(source):
        ch = source[i]
        nxt = source[i + 1] if i + 1 < len(source) else ""

        if state == "line_comment":
            if ch == "\n":
                state = "code"
        elif state == "block_comment":
            if ch == "*" and nxt == "/":
                state = "code"
                i += 1
        elif state in ("string", "char"):
            if ch == "\\":
                i += 1
            elif (state == "string" and ch == '"') or (state == "char" and ch == "'"):
                state = "code"
        else:
            if ch == "/" and nxt == "/":
                state = "line_comment"
                i += 1
            elif ch == "/" and nxt == "*":
                state = "block_comment"
                i += 1
            elif ch == '"':
                state = "string"
            elif ch == "'":
                state = "char"
            elif ch == "{":
                depth += 1
            elif ch == "}":
                depth -= 1
                if depth == 0:
                    return i
        i += 1
    fail("could not find the closing brace of tu_physical_device_init()")
    raise AssertionError("unreachable")


def _a840_function_span(source: str) -> tuple[int, int, int]:
    matches = list(A840_INIT_SIGNATURE.finditer(source))
    if len(matches) != 1:
        fail(
            "expected exactly one tu_physical_device_init(struct tu_physical_device *device, "
            f"struct tu_instance *instance) definition; found {len(matches)}"
        )
    opening = matches[0].end() - 1
    closing = _find_matching_brace(source, opening)
    return matches[0].start(), opening, closing


def _extract_a840_block(source: str) -> tuple[str, str, str]:
    """Extract the patch-added block, wherever the short-context hunk placed it."""
    if source.count(A840_MARKER) != 1:
        fail(
            "expected exactly one A840 concurrent-binning block in tu_device.cc; "
            f"found {source.count(A840_MARKER)}"
        )

    marker_pos = source.index(A840_MARKER)
    comment_open = source.rfind("/*", 0, marker_pos)
    if comment_open < 0:
        fail("A840 concurrent-binning comment opener is missing")
    comment_start = _line_start(source, comment_open)
    comment_line = source[comment_start:source.find("\n", comment_start)]
    indent = comment_line[: len(comment_line) - len(comment_line.lstrip())]

    assignment = "instance->drirc.perf.allow_concurrent_binning = true;"
    assignment_pos = source.find(assignment, marker_pos)
    if assignment_pos < 0:
        fail("A840 concurrent-binning block is incomplete: final assignment is missing")
    block_end = source.find("\n", assignment_pos)
    if block_end < 0:
        block_end = len(source)
    else:
        block_end += 1

    # The earlier implementation may already have wrapped the declaration in
    # a local scope. Remove that wrapper as well, then reinsert at the correct site.
    block_start = comment_start
    previous_end = comment_start - 1
    previous_start = _line_start(source, previous_end)
    previous_raw = source[previous_start:previous_end]
    previous_line = previous_raw.strip()
    previous_indent = previous_raw[: len(previous_raw) - len(previous_raw.lstrip())]
    insertion_indent = indent
    if previous_line == "{" and len(previous_indent) < len(indent):
        block_start = previous_start
        insertion_indent = previous_indent
        closing_line_start = _line_start(source, block_end)
        closing_line_end = source.find("\n", closing_line_start)
        if closing_line_end < 0:
            closing_line_end = len(source)
        closing_line = source[closing_line_start:closing_line_end]
        closing_indent = closing_line[: len(closing_line) - len(closing_line.lstrip())]
        if closing_line.strip() == "}" and closing_indent == previous_indent:
            block_end = min(len(source), closing_line_end + (1 if closing_line_end < len(source) else 0))

    old_block = source[block_start:block_end]
    if "device->dev_id.chip_id == 0xffff44050A31" not in old_block or "is_kgsl(instance)" not in old_block:
        fail("A840 concurrent-binning block does not match the expected exact-device guard")
    return source[:block_start] + source[block_end:], insertion_indent, old_block


def _make_scoped_a840_block(indent: str) -> str:
    inner = indent + "   "
    return (
        indent + "{\n"
        + inner + "/*\n"
        + inner + " * Concurrent binning remains disabled by the conservative A8xx default.\n"
        + inner + " * On the exact Adreno 840 KGSL device, allow an explicit opt-in so it can\n"
        + inner + " * be benchmarked without changing behavior on other GPUs or by default.\n"
        + inner + " * Set TU_A840_CONCURRENT_BINNING=1 to enable this experimental path.\n"
        + inner + " */\n"
        + inner + 'const char *a840_concurrent_binning = os_get_option("TU_A840_CONCURRENT_BINNING");\n'
        + inner + "if (device->dev_id.chip_id == 0xffff44050A31 && is_kgsl(instance) &&\n"
        + inner + '    a840_concurrent_binning && strcmp(a840_concurrent_binning, "1") == 0)\n'
        + inner + "   instance->drirc.perf.allow_concurrent_binning = true;\n"
        + indent + "}\n"
    )


def place_a840_concurrent_binning_block(source: str) -> str:
    """Relocate the block into the physical-device init function and verify it."""
    stripped_source, _old_indent, _old_block = _extract_a840_block(source)
    _fn_start, _opening, closing = _a840_function_span(stripped_source)
    call_positions = []
    pos = stripped_source.find(A840_INIT_CALL)
    while pos >= 0:
        if _opening < pos < closing:
            call_positions.append(pos)
        pos = stripped_source.find(A840_INIT_CALL, pos + 1)
    if len(call_positions) != 1:
        fail(
            "could not uniquely locate tu_physical_device_compiler_options_init(device, instance) "
            "inside tu_physical_device_init(); refusing to guess"
        )

    call_pos = call_positions[0]
    indent_start = _line_start(stripped_source, call_pos)
    call_indent = stripped_source[indent_start:call_pos]
    if call_indent.strip():
        fail("unexpected indentation before the physical-device compiler-options call")
    block = _make_scoped_a840_block(call_indent)
    updated = stripped_source[:indent_start] + block + stripped_source[indent_start:]

    if not a840_concurrent_binning_is_in_init(updated):
        fail("A840 concurrent-binning block relocation verification failed")
    return updated


def a840_concurrent_binning_is_in_init(source: str) -> bool:
    if source.count(A840_MARKER) != 1:
        return False
    try:
        _fn_start, opening, closing = _a840_function_span(source)
    except SystemExit:
        return False
    marker_pos = source.index(A840_MARKER)
    if not (opening < marker_pos < closing):
        return False
    # Confirm the target guard and assignment are contained in the same function.
    assignment_pos = source.find("instance->drirc.perf.allow_concurrent_binning = true;", marker_pos)
    guard_pos = source.find("device->dev_id.chip_id == 0xffff44050A31 && is_kgsl(instance)", marker_pos)
    return opening < guard_pos < closing and opening < assignment_pos < closing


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
        "a2_alpha_fixup": "a2_alpha_fixup" in tu_device
                          and "FDL6_A2_MASK_DWORD" in fd6_view,
        "device_local_only_memory": 'B("tu_expose_device_local_only_memory_type", True,' in tu_drirc
                                    and "tu_expose_device_local_only_memory_type" in turnip_defaults,
        "descriptor_heap": "VK_EXT_descriptor_heap" in tu_device
                           and (freedreno / "vulkan" / "tu_embedded_sampler_heap.cc").is_file(),
        "descriptor_heap_64byte_guard": "if (!TU_EXPERIMENTAL(DESCRIPTOR_HEAP))" in tu_device
                                        and "enable_64byte_ssbo = false" in tu_device,
        "mesh_embedded_samplers": "embedded_samplers" in tu_shader
                                  and "tu_embedded_sampler_heap_get" in tu_shader,
        "a840_concurrent_binning_optin": a840_concurrent_binning_is_in_init(tu_device),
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

    # The unified-diff hunk can match a short, repeated context elsewhere in
    # tu_device.cc. Remove that inserted block and anchor it by function scope.
    if variant == "gen8-universal-plus":
        tu_device_path = mesa / "src" / "freedreno" / "vulkan" / "tu_device.cc"
        source = tu_device_path.read_text()
        fixed_source = place_a840_concurrent_binning_block(source)
        if fixed_source != source:
            tu_device_path.write_text(fixed_source)
            print("[A840v2] Relocated concurrent-binning opt-in into tu_physical_device_init().")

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
