#!/usr/bin/env python3
"""Canonical fail-closed A840v2 variant applier and source validator."""
from __future__ import annotations

import hashlib
import json
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MANIFEST_PATH = ROOT / "patches" / "a840" / "rebased" / "manifest.json"
EXPECTED_MESA_COMMIT = "6bdce2d3e53f35b3bed209688bffe83c0757b272"
EXPECTED_SOURCE_SHA256 = "fd128d8bd7de88aca83ef914c581004f27774eba5a37cce20333f18204ca71d8"
A840_CONCURRENT_BINNING_MARKER = (
    "Concurrent binning remains disabled by the conservative A8xx default."
)


def fail(message: str) -> None:
    print(f"[A840v2][FATAL] {message}", file=sys.stderr)
    raise SystemExit(1)


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def _matching_delimiter(source: str, opening_index: int, opening: str, closing: str) -> int:
    """Find a matching C/C++ delimiter while ignoring comments and literals."""
    depth = 0
    i = opening_index
    state = "code"
    while i < len(source):
        ch = source[i]
        nxt = source[i + 1] if i + 1 < len(source) else ""

        if state == "line_comment":
            if ch == "\n":
                state = "code"
            i += 1
            continue
        if state == "block_comment":
            if ch == "*" and nxt == "/":
                state = "code"
                i += 2
            else:
                i += 1
            continue
        if state in ("string", "char"):
            if ch == "\\":
                i += 2
                continue
            if (state == "string" and ch == '"') or (state == "char" and ch == "'"):
                state = "code"
            i += 1
            continue

        if ch == "/" and nxt == "/":
            state = "line_comment"
            i += 2
            continue
        if ch == "/" and nxt == "*":
            state = "block_comment"
            i += 2
            continue
        if ch == '"':
            state = "string"
            i += 1
            continue
        if ch == "'":
            state = "char"
            i += 1
            continue
        if ch == opening:
            depth += 1
        elif ch == closing:
            depth -= 1
            if depth == 0:
                return i
        i += 1
    return -1


def _function_body_range(source: str, function_name: str) -> tuple[int, int] | None:
    """Return the brace range for a function definition, not a call/prototype."""
    pattern = re.compile(r"\b" + re.escape(function_name) + r"\s*\(")
    for match in pattern.finditer(source):
        open_paren = source.find("(", match.start())
        close_paren = _matching_delimiter(source, open_paren, "(", ")")
        if close_paren < 0:
            continue
        open_brace = source.find("{", close_paren + 1)
        semicolon = source.find(";", close_paren + 1)
        if open_brace < 0 or (semicolon >= 0 and semicolon < open_brace):
            continue
        close_brace = _matching_delimiter(source, open_brace, "{", "}")
        if close_brace >= 0:
            return open_brace, close_brace
    return None


def a840_concurrent_binning_is_in_init(source: str) -> bool:
    """Verify the opt-in block is inside tu_physical_device_init()."""
    if source.count(A840_CONCURRENT_BINNING_MARKER) != 1:
        return False
    marker_pos = source.index(A840_CONCURRENT_BINNING_MARKER)
    body = _function_body_range(source, "tu_physical_device_init")
    return body is not None and body[0] < marker_pos < body[1]


def scope_a840_concurrent_binning_block(source: str) -> str:
    """Idempotently isolate the A840 opt-in block in its own local C++ scope."""
    marker = A840_CONCURRENT_BINNING_MARKER
    if source.count(marker) != 1:
        raise SystemExit(
            "expected exactly one A840 concurrent-binning block; "
            f"found {source.count(marker)}"
        )

    marker_pos = source.index(marker)
    comment_open = source.rfind("/*", 0, marker_pos)
    if comment_open < 0:
        raise SystemExit("A840 concurrent-binning comment opener is missing")
    block_start = source.rfind("\n", 0, comment_open) + 1

    assignment = "instance->drirc.perf.allow_concurrent_binning = true;"
    assignment_pos = source.find(assignment, marker_pos)
    if assignment_pos < 0:
        raise SystemExit("A840 concurrent-binning assignment is missing")
    line_end = source.find("\n", assignment_pos)
    block_end = len(source) if line_end < 0 else line_end + 1

    before = source[:block_start]
    previous_line = before.rstrip("\n").split("\n")[-1].strip() if before.strip() else ""
    following = source[block_end:]
    next_line = following.split("\n", 1)[0].strip() if following else ""
    if previous_line == "{" and next_line == "}":
        return source

    raw = source[block_start:block_end]
    indent = raw[: len(raw) - len(raw.lstrip())]
    inner = indent + "   "
    scoped = (
        indent
        + "{\n"
        + "".join(
            inner + line[len(indent) :] if line.strip() else line
            for line in raw.splitlines(keepends=True)
        )
        + indent
        + "}\n"
    )
    return source[:block_start] + scoped + source[block_end:]


def place_a840_concurrent_binning_block(source: str) -> str:
    """Require the hunk to be in the physical-device init scope, then isolate it."""
    if not a840_concurrent_binning_is_in_init(source):
        raise SystemExit(
            "A840 concurrent-binning opt-in is not inside "
            "tu_physical_device_init(struct tu_physical_device *, struct tu_instance *)"
        )
    scoped = scope_a840_concurrent_binning_block(source)
    if not a840_concurrent_binning_is_in_init(scoped):
        raise SystemExit("A840 concurrent-binning scope validation failed")
    return scoped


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
        "suspended_chain_flush": "if (suspending && !resuming)" in cmd_header
        + (freedreno / "vulkan" / "tu_cmd_buffer.cc").read_text()
        and "tu_emit_cache_flush<CHIP>(cmd);"
        in (freedreno / "vulkan" / "tu_cmd_buffer.cc").read_text(),
        "serialized_retained_nir": "struct tu_serialized_nir" in tu_pipeline_h
        and "tu_serialize_nir" in tu_pipeline
        and "nir_serialize(&blob" in tu_pipeline,
        "cs_bo_reclaim": "initial_size" in tu_cs_h
        and "last_size / 4 > used" in tu_cs
        and "cs->next_bo_size" in tu_cs,
        "pipeline_layout_slots": "tu_pipeline_layout_slot" in tu_layout
        and "tu_pipeline_layout_entry" in tu_layout,
        "a2_alpha_fixup": "a2_alpha_fixup" in tu_device_path.read_text()
        and "FDL6_A2_MASK_DWORD" in fd6_view,
        "device_local_only_memory": 'B("tu_expose_device_local_only_memory_type", True,' in tu_drirc
        and "tu_expose_device_local_only_memory_type" in turnip_defaults,
        "descriptor_heap": "VK_EXT_descriptor_heap" in tu_device_path.read_text()
        and (freedreno / "vulkan" / "tu_embedded_sampler_heap.cc").is_file(),
        "descriptor_heap_64byte_guard": "if (!TU_EXPERIMENTAL(DESCRIPTOR_HEAP))"
        in tu_device_path.read_text()
        and "enable_64byte_ssbo = false" in tu_device_path.read_text(),
        "mesh_embedded_samplers": "embedded_samplers" in tu_shader
        and "tu_embedded_sampler_heap_get" in tu_shader,
        "a840_concurrent_binning_optin": "TU_A840_CONCURRENT_BINNING" in tu_device_path.read_text()
        and "device->dev_id.chip_id == 0xffff44050A31" in tu_device_path.read_text()
        and "instance->drirc.perf.allow_concurrent_binning = true;" in tu_device_path.read_text()
        and a840_concurrent_binning_is_in_init(tu_device_path.read_text()),
    }


def main() -> None:
    if len(sys.argv) != 3:
        fail("usage: apply_variant.py <variant> <mesa-source-dir>")

    variant = sys.argv[1]
    mesa = Path(sys.argv[2]).resolve()
    if not mesa.is_dir() or not (mesa / "src" / "freedreno" / "vulkan").is_dir():
        fail(f"Mesa source directory is missing or invalid: {mesa}")

    pin_file = ROOT / "MESA_SOURCE_COMMIT.txt"
    if not pin_file.is_file() or pin_file.read_text().strip() != EXPECTED_MESA_COMMIT:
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
        result = subprocess.run(
            command,
            cwd=mesa,
            input=patch_path.read_bytes(),
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
        )
        output = result.stdout.decode("utf-8", errors="replace")
        print(output, end="")
        if result.returncode != 0:
            fail(f"strict patch application failed for variant {variant} (exit {result.returncode})")
    elif variant != "upstream-minimal":
        fail("an empty patch is permitted only for upstream-minimal")

    leftovers = list(mesa.rglob("*.rej")) + list(mesa.rglob("*.orig"))
    if leftovers:
        fail(f"patch rejects or backup files exist: {leftovers[:8]}")

    if variant == "gen8-universal-plus":
        tu_device_path = mesa / "src" / "freedreno" / "vulkan" / "tu_device.cc"
        try:
            source = tu_device_path.read_text()
        except Exception as exc:
            fail(f"cannot read patched tu_device.cc: {exc}")
        if not a840_concurrent_binning_is_in_init(source):
            fail("A840 concurrent-binning block is outside tu_physical_device_init")
        source = place_a840_concurrent_binning_block(source)
        tu_device_path.write_text(source)

    profile = subprocess.run(
        [sys.executable, str(ROOT / "patches" / "a840v2_profile.py")],
        cwd=mesa,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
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
            fail(
                f"{variant}: feature '{feature}' expected {expected}, "
                f"found {actual_features.get(feature)}"
            )

    print(f"[A840v2] Variant '{variant}' applied and verified (fuzz=0).")
    print(f"[A840v2] Mesa commit: {EXPECTED_MESA_COMMIT}")
    print(f"[A840v2] Patch SHA-256: {actual_sha}")


if __name__ == "__main__":
    main()
