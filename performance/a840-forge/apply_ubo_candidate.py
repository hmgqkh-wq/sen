#!/usr/bin/env python3
"""Apply the opt-in A840 64-byte UBO coalescing candidate fail-closed.

This runs after the pinned gen8-universal-plus base patch was applied. It then
folds the add-on diff into the manifest's base patch identity so the existing
build fingerprint and packaged patch hash cover the complete source change.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import re
import subprocess
import sys
from pathlib import Path
from typing import Any

BASE_VARIANT = "gen8-universal-plus"
ADDON_RELATIVE_PATH = Path("patches/a840/rebased/a840-ubo-coalesce-64.patch")
ADDON_SHA256 = "61efb19b8274029150d476b916dc3066ecdb7d0ad0384a9120564971f16462d9"


class CandidateError(RuntimeError):
    pass


def _sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def validate_source(mesa_dir: Path) -> dict[str, Any]:
    ir3 = mesa_dir / "src/freedreno/ir3"
    header = (ir3 / "ir3_compiler.h").read_text(encoding="utf-8")
    compiler = (ir3 / "ir3_compiler.c").read_text(encoding="utf-8")
    ranges = (ir3 / "ir3_nir_analyze_ubo_ranges.c").read_text(encoding="utf-8")

    checks = {
        "gap_field_exactly_once": header.count("uint32_t ubo_coalesce_gap;") == 1,
        "old_boolean_removed": "bool coalesce_ubo_push_ranges;" not in header,
        "a840_gap_exact": bool(re.search(
            r"compiler->ubo_coalesce_gap\s*=\s*\n\s*dev_id->chip_id\s*==\s*"
            r"0xffff44050A31ull\s*\?\s*64\s*:\s*\n\s*"
            r"dev_id->chip_id\s*==\s*0xffff44010000ull\s*\?\s*128\s*:\s*0\s*;",
            compiler,
        )),
        "range_analysis_uses_device_gap": ranges.count(
            "uint32_t max_coalesce_gap = compiler->ubo_coalesce_gap;"
        ) == 1,
        "old_range_flag_removed": "compiler->coalesce_ubo_push_ranges" not in ranges,
    }
    if not all(checks.values()):
        missing = [name for name, passed in checks.items() if not passed]
        raise CandidateError("A840 UBO coalescing source validation failed: " + ", ".join(missing))

    # The gap is in bytes. A840 receives only a 64-byte allowance; A810 keeps
    # its previous 128-byte value, and every other device receives zero.
    return {
        "schema": "a840-forge-ubo-candidate-v1",
        "target_chip_id": "0xffff44050A31",
        "a840_gap_bytes": 64,
        "a810_gap_bytes_preserved": 128,
        "other_devices_gap_bytes": 0,
        "checks": checks,
        "status": "pass",
    }


def apply_candidate(project_root: Path, mesa_dir: Path, variant: str) -> dict[str, Any]:
    if variant != BASE_VARIANT:
        raise CandidateError(f"candidate requires base variant {BASE_VARIANT!r}; got {variant!r}")

    project_root = project_root.resolve()
    mesa_dir = mesa_dir.resolve()
    manifest_path = project_root / "patches/a840/rebased/manifest.json"
    addon_path = project_root / ADDON_RELATIVE_PATH
    try:
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        addon = addon_path.read_bytes()
    except (OSError, json.JSONDecodeError) as exc:
        raise CandidateError(f"cannot load candidate manifest or patch: {exc}") from exc

    entry = manifest.get("variants", {}).get(BASE_VARIANT)
    if not isinstance(entry, dict):
        raise CandidateError(f"manifest does not define {BASE_VARIANT}")
    base_relative = Path(entry.get("patch", ""))
    if base_relative.is_absolute() or ".." in base_relative.parts:
        raise CandidateError("unsafe base patch path in manifest")
    base_path = (project_root / base_relative).resolve()
    if project_root not in base_path.parents or not base_path.is_file():
        raise CandidateError("base patch path is missing or escapes project root")

    base = base_path.read_bytes()
    if len(base) != int(entry.get("size", -1)) or _sha256(base) != entry.get("sha256"):
        raise CandidateError("base universal-plus patch hash/size no longer matches the manifest")
    if _sha256(addon) != ADDON_SHA256:
        raise CandidateError("A840 UBO add-on patch SHA-256 mismatch")

    # Do not silently layer the candidate twice onto the same Mesa tree.
    current_header = (mesa_dir / "src/freedreno/ir3/ir3_compiler.h").read_text(encoding="utf-8")
    if "uint32_t ubo_coalesce_gap;" in current_header:
        raise CandidateError("A840 UBO candidate is already present in the Mesa source")

    command = [
        "patch", "--batch", "-p1", "--fuzz=0", "--forward",
        "--no-backup-if-mismatch",
    ]
    result = subprocess.run(
        command, cwd=mesa_dir, input=addon,
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
    )
    output = result.stdout.decode("utf-8", errors="replace")
    if output:
        print(output, end="")
    if result.returncode:
        raise CandidateError(f"strict A840 UBO patch application failed (exit {result.returncode})")

    report = validate_source(mesa_dir)

    # Keep the existing builder's hash-validation contract intact while making
    # the cache fingerprint identify both the base patch and this add-on.
    combined = base + (b"\n" if not base.endswith(b"\n") else b"") + addon
    base_path.write_bytes(combined)
    entry["sha256"] = _sha256(combined)
    entry["size"] = len(combined)
    manifest_path.write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n", encoding="utf-8")

    report["base_variant"] = BASE_VARIANT
    report["combined_patch_sha256"] = entry["sha256"]
    report["combined_patch_size"] = entry["size"]
    return report


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Apply the opt-in A840 64-byte UBO coalescing candidate")
    parser.add_argument("--project-root", required=True, type=Path)
    parser.add_argument("--mesa-dir", required=True, type=Path)
    parser.add_argument("--variant", required=True)
    parser.add_argument("--report", type=Path)
    args = parser.parse_args(argv)

    try:
        report = apply_candidate(args.project_root, args.mesa_dir, args.variant)
    except (CandidateError, OSError, ValueError) as exc:
        print(f"[A840-FORGE][ERROR] {exc}", file=sys.stderr)
        return 2

    rendered = json.dumps(report, indent=2, sort_keys=True) + "\n"
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(rendered, encoding="utf-8")
    print(rendered, end="")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
