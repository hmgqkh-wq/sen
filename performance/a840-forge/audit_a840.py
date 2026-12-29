#!/usr/bin/env python3
"""Fail-closed source audit for the A840 FORGE build path.

This audit verifies the exact A840 profile and, when requested for the
universal-plus variant, the two halves of the concurrent-binning opt-in:
(1) device-scoped debug gating in tu_CreateDevice(), and
(2) the A840/KGSL DRIRC opt-in in tu_physical_device_init().
"""
from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path
from typing import Any

A840_CHIP_ID = "0xffff44050a31"


class AuditError(RuntimeError):
    pass


def _read(path: Path) -> str:
    try:
        return path.read_text(encoding="utf-8")
    except OSError as exc:
        raise AuditError(f"cannot read {path}: {exc}") from exc


def _matching_delimiter(source: str, opening: int, left: str, right: str) -> int:
    depth = 0
    i = opening
    state = "code"
    while i < len(source):
        ch = source[i]
        nxt = source[i + 1] if i + 1 < len(source) else ""
        if state == "line":
            if ch == "\n":
                state = "code"
        elif state == "block":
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
                state = "line"
                i += 1
            elif ch == "/" and nxt == "*":
                state = "block"
                i += 1
            elif ch == '"':
                state = "string"
            elif ch == "'":
                state = "char"
            elif ch == left:
                depth += 1
            elif ch == right:
                depth -= 1
                if depth == 0:
                    return i
        i += 1
    return -1


def _function_body(source: str, name: str) -> str:
    """Return one C/C++ function definition body, ignoring calls/declarations."""
    definitions: list[str] = []
    for match in re.finditer(rf"\b{re.escape(name)}\s*\(", source):
        opening_paren = source.find("(", match.start())
        closing_paren = _matching_delimiter(source, opening_paren, "(", ")")
        if closing_paren < 0:
            continue
        pos = closing_paren + 1
        while pos < len(source) and source[pos].isspace():
            pos += 1
        if pos >= len(source) or source[pos] != "{":
            continue
        closing_brace = _matching_delimiter(source, pos, "{", "}")
        if closing_brace < 0:
            raise AuditError(f"cannot parse body of {name}()")
        definitions.append(source[pos + 1:closing_brace])
    if len(definitions) != 1:
        raise AuditError(f"expected exactly one {name}() definition, found {len(definitions)}")
    return definitions[0]


def _extract_a840_device_block(source: str) -> str:
    needles = (
        'GPUId(chip_id=0xffff44050A31, name="Adreno (TM) 840")',
        'GPUId(chip_id=0xFFFF44050A31, name="Adreno (TM) 840")',
    )
    positions = [source.find(needle) for needle in needles]
    positions = [pos for pos in positions if pos >= 0]
    if len(positions) != 1:
        raise AuditError(f"expected exactly one A840 GPUId entry, found {len(positions)}")
    pos = positions[0]
    start = source.rfind("add_gpus([", 0, pos)
    end = source.find("\n    ))", pos)
    if start < 0 or end < 0:
        raise AuditError("cannot isolate the A840 add_gpus() block")
    return source[start:end]


def _int_property(block: str, name: str) -> int | None:
    patterns = (
        rf"\b{re.escape(name)}\s*=\s*(\d+)\s*(?:,|$)",
        rf"\b{re.escape(name)}\s*=\s*(\d+)\s*\*\s*1024\s*\*\s*1024",
        rf"\b{re.escape(name)}\s*=\s*(\d+)\s*\*\s*1024",
    )
    for pattern in patterns:
        match = re.search(pattern, block, re.M)
        if match:
            value = int(match.group(1))
            if "* 1024 * 1024" in match.group(0):
                return value * 1024 * 1024
            if "* 1024" in match.group(0):
                return value * 1024
            return value
    return None


def _create_device_guard_is_valid(body: str) -> bool:
    required = (
        'os_get_option("TU_A840_CONCURRENT_BINNING")',
        "physical_device->dev_id.chip_id == 0xffff44050A31",
        "is_kgsl(physical_device->instance)",
        'strcmp(a840_concurrent_binning_override, "1") == 0',
    )
    guarded_disable = re.search(
        r"if\s*\(\s*!\s*a840_concurrent_binning_allowed\s*\)\s*"
        r"tu_env\.debug\s*\|=\s*TU_DEBUG_NO_CONCURRENT_BINNING\s*;",
        body,
    )
    return all(token in body for token in required) and guarded_disable is not None


def _physical_init_optin_is_valid(body: str) -> bool:
    required = (
        'os_get_option("TU_A840_CONCURRENT_BINNING")',
        "device->dev_id.chip_id == 0xffff44050A31",
        "is_kgsl(instance)",
        'strcmp(a840_concurrent_binning, "1") == 0',
        "instance->drirc.perf.allow_concurrent_binning = true;",
    )
    return all(token in body for token in required)


def audit_mesa_tree(mesa_dir: Path, *, require_a840_optin: bool = False) -> dict[str, Any]:
    devices_path = mesa_dir / "src/freedreno/common/freedreno_devices.py"
    tu_device_path = mesa_dir / "src/freedreno/vulkan/tu_device.cc"
    devices = _read(devices_path)
    tu_device = _read(tu_device_path)
    device_block = _extract_a840_device_block(devices)

    base_start = devices.find("a8xx_base = GPUProps(")
    base_end = devices.find("\na8xx_base_raw_magic_regs", base_start)
    if base_start < 0 or base_end < 0:
        raise AuditError("cannot isolate Mesa's a8xx_base GPUProps block")
    base_block = devices[base_start:base_end]

    props: dict[str, Any] = {
        "gmem_bytes": _int_property(device_block, "gmem_size"),
        "num_ccu": _int_property(device_block, "num_ccu"),
        "num_slices": _int_property(device_block, "num_slices"),
        "cs_shared_mem_bytes": _int_property(device_block, "cs_shared_mem_size"),
        "max_waves": _int_property(device_block, "max_waves"),
        "max_workgroup_waves": _int_property(device_block, "max_wg_waves"),
        "supports_double_threadsize_false": base_block.count("supports_double_threadsize = False,") == 1,
        "supports_double_threadsize_true": "supports_double_threadsize = True," in base_block,
    }

    findings: list[dict[str, str]] = []

    def finding(severity: str, code: str, message: str) -> None:
        findings.append({"severity": severity, "code": code, "message": message})

    missing = [key for key, value in props.items() if value is None]
    if missing:
        finding("error", "A840_PROFILE_FIELDS_MISSING", "Missing profile fields: " + ", ".join(missing))

    profile = (props["num_slices"], props["num_ccu"], props["gmem_bytes"])
    reviewed_profiles = {
        (2, 4, 12 * 1024 * 1024),
        (3, 6, 18 * 1024 * 1024),
    }
    if all(value is not None for value in profile) and profile not in reviewed_profiles:
        finding("error", "A840_SKU_PROFILE_UNRECOGNIZED", f"Unreviewed slice/CCU/GMEM tuple: {profile}")

    if props["supports_double_threadsize_true"] or not props["supports_double_threadsize_false"]:
        finding("error", "A840_UNSAFE_DOUBLE_THREADSIZE", "A8xx base must retain supports_double_threadsize=False")

    try:
        create_body = _function_body(tu_device, "tu_CreateDevice")
    except AuditError as exc:
        create_body = ""
        finding("error", "A840_CREATE_DEVICE_FUNCTION_INVALID", str(exc))

    try:
        physical_init_body = _function_body(tu_device, "tu_physical_device_init")
    except AuditError as exc:
        physical_init_body = ""
        if require_a840_optin:
            finding("error", "A840_PHYSICAL_INIT_FUNCTION_INVALID", str(exc))

    create_guard = bool(create_body) and _create_device_guard_is_valid(create_body)
    physical_init_optin = bool(physical_init_body) and _physical_init_optin_is_valid(physical_init_body)
    create_env_seen = 'TU_A840_CONCURRENT_BINNING' in create_body
    legacy_hack = re.search(
        r"/\*\s*HACK:\s*disable concurrent binning for now\s*\*/\s*"
        r"tu_env\.debug\s*\|=\s*TU_DEBUG_NO_CONCURRENT_BINNING\s*;",
        create_body,
    ) is not None

    if create_env_seen and not create_guard:
        finding("error", "A840_CONCURRENT_BINNING_BAD_COMPILE_CONTEXT",
                "A840 opt-in text exists in tu_CreateDevice(), but the physical_device/KGSL guard is not valid")
    if create_guard and legacy_hack:
        finding("error", "A840_CONCURRENT_BINNING_STILL_FORCE_DISABLED",
                "The upstream unconditional disable remains after the A840 opt-in guard")
    if require_a840_optin and not create_guard:
        finding("error", "A840_CONCURRENT_BINNING_CREATE_GUARD_MISSING",
                "gen8-universal-plus requires the exact A840/KGSL guard in tu_CreateDevice()")
    if require_a840_optin and not physical_init_optin:
        finding("error", "A840_CONCURRENT_BINNING_PHYSICAL_INIT_OPTIN_MISSING",
                "gen8-universal-plus requires the exact A840/KGSL DRIRC opt-in in tu_physical_device_init()")

    if not require_a840_optin and not create_guard and legacy_hack:
        finding("info", "A840_CONCURRENT_BINNING_CONSERVATIVE_DEFAULT",
                "This variant retains Mesa's conservative concurrent-binning disable; no A840 opt-in is required")

    return {
        "schema": "a840-forge-audit-v2",
        "target": {"name": "Adreno 840", "chip_id": A840_CHIP_ID, "mesa_source": str(mesa_dir.resolve())},
        "device_profile": props,
        "concurrent_binning": {
            "require_a840_optin": require_a840_optin,
            "tu_create_device_guard_valid": create_guard,
            "physical_device_init_optin_valid": physical_init_optin,
            "upstream_unconditional_hack_found": legacy_hack,
            "policy": "a840-opt-in-guarded" if create_guard and physical_init_optin else "conservative-default",
        },
        "status": "blocked" if any(item["severity"] == "error" for item in findings) else "pass",
        "findings": findings,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Audit the Adreno 840 Turnip source profile and opt-in guards")
    parser.add_argument("--mesa-dir", required=True, type=Path)
    parser.add_argument("--output", type=Path, default=Path("-"))
    parser.add_argument("--require-a840-optin", action="store_true",
                        help="require both guarded Concurrent Binning opt-in sites (use for gen8-universal-plus)")
    args = parser.parse_args(argv)
    try:
        report = audit_mesa_tree(args.mesa_dir, require_a840_optin=args.require_a840_optin)
    except AuditError as exc:
        print(f"[A840-FORGE][ERROR] {exc}", file=sys.stderr)
        return 2
    rendered = json.dumps(report, indent=2, sort_keys=True) + "\n"
    if str(args.output) == "-":
        sys.stdout.write(rendered)
    else:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(rendered, encoding="utf-8")
    if report["status"] == "blocked":
        print("[A840-FORGE] source audit blocked the build", file=sys.stderr)
        return 2
    print("[A840-FORGE] A840 source audit passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
