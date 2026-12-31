#!/usr/bin/env python3
"""Normalize Rust-GPU SPIR-V modules into stable Android asset names."""
from __future__ import annotations

import argparse
import hashlib
import json
import re
import shutil
import subprocess
import sys
from pathlib import Path

REQUIRED_ENTRY_POINTS = (
    "affine_lsr_probe",
    "divergent_loop_probe",
    "memory_stride_probe",
    "shared_reduce_probe",
)
ENTRY = re.compile(r'\bOpEntryPoint\s+GLCompute\s+%\S+\s+"([^"]+)"')


class AssetError(ValueError):
    pass


def read_entry_points(path: Path, spirv_dis: str) -> list[str]:
    proc = subprocess.run(
        [spirv_dis, str(path)],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        check=False,
    )
    if proc.returncode:
        raise AssetError(f"{path.name}: spirv-dis failed: {proc.stderr.strip()}")
    return list(dict.fromkeys(ENTRY.findall(proc.stdout)))


def prepare(input_dir: Path, output_dir: Path, spirv_dis: str) -> dict:
    modules = sorted(input_dir.rglob("*.spv"))
    if not modules:
        raise AssetError(f"no SPIR-V modules found under {input_dir}")
    output_dir.mkdir(parents=True, exist_ok=True)

    found: dict[str, Path] = {}
    for module in modules:
        entries = read_entry_points(module, spirv_dis)
        if len(entries) != 1:
            raise AssetError(
                f"{module.name}: expected one compute entry point per module; got {entries}"
            )
        name = entries[0]
        if name not in REQUIRED_ENTRY_POINTS:
            raise AssetError(f"{module.name}: unexpected entry point {name!r}")
        if name in found:
            raise AssetError(f"duplicate SPIR-V modules for entry point {name!r}")
        found[name] = module

    missing = sorted(set(REQUIRED_ENTRY_POINTS) - set(found))
    if missing:
        raise AssetError("missing required entry points: " + ", ".join(missing))

    records = []
    for entry in REQUIRED_ENTRY_POINTS:
        source = found[entry]
        raw = source.read_bytes()
        if len(raw) < 20 or len(raw) % 4:
            raise AssetError(f"{source.name}: invalid SPIR-V byte length {len(raw)}")
        destination = output_dir / f"{entry}.spv"
        shutil.copy2(source, destination)
        records.append({
            "entry_point": entry,
            "asset": destination.name,
            "source_module": source.relative_to(input_dir).as_posix(),
            "bytes": len(raw),
            "sha256": hashlib.sha256(raw).hexdigest(),
        })

    manifest = {
        "schema": "a840-shader-assets-v1",
        "intended_gpu": "Adreno 840",
        "entry_point_count": len(records),
        "modules": records,
        "note": "SPIR-V assets are compiler outputs; device/driver identity is verified at runtime.",
    }
    (output_dir / "manifest.json").write_text(
        json.dumps(manifest, indent=2, sort_keys=True) + "\n",
        encoding="utf-8",
    )
    return manifest


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input-dir", required=True, type=Path)
    parser.add_argument("--output-dir", required=True, type=Path)
    parser.add_argument("--spirv-dis", default="spirv-dis")
    args = parser.parse_args(argv)
    try:
        report = prepare(args.input_dir, args.output_dir, args.spirv_dis)
        print(f"[A840-FORGE][ASSETS] prepared {report['entry_point_count']} shader assets")
        return 0
    except (OSError, AssetError) as exc:
        print(f"[A840-FORGE][ASSETS][ERROR] {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
