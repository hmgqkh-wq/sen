#!/usr/bin/env python3
"""Raise the register-allocation occupancy target for A840 compute shaders only."""
from __future__ import annotations

import argparse
from pathlib import Path
import sys

SOURCE = Path("src/freedreno/ir3/ir3_ra.c")
ANCHOR = """   unsigned reg_independent_max_waves =
      ir3_get_reg_independent_max_waves(v, double_threadsize);
   unsigned reg_dependent_max_waves = ir3_get_reg_dependent_max_waves(
"""
MARKER = "A840 FORGE: target 32 waves for compute register pressure"
REPLACEMENT = """   unsigned reg_independent_max_waves =
      ir3_get_reg_independent_max_waves(v, double_threadsize);
   /* A840 FORGE: target 32 waves for compute register pressure. */
   if (v->type == MESA_SHADER_COMPUTE &&
       v->compiler->dev_id->chip_id == 0xffff44050A31 &&
       reg_independent_max_waves == v->compiler->info->max_waves)
      reg_independent_max_waves *= 2;
   unsigned reg_dependent_max_waves = ir3_get_reg_dependent_max_waves(
"""


class ApplyError(RuntimeError):
    pass


def transform_source(source: str) -> str:
    marker_count = source.count(MARKER)
    if marker_count:
        if marker_count != 1:
            raise ApplyError(f"expected one A840 wave-pressure marker, found {marker_count}")
        required = (
            "v->type == MESA_SHADER_COMPUTE",
            "v->compiler->dev_id->chip_id == 0xffff44050A31",
            "reg_independent_max_waves == v->compiler->info->max_waves",
            "reg_independent_max_waves *= 2;",
        )
        missing = [item for item in required if source.count(item) != 1]
        if missing:
            raise ApplyError(f"existing A840 wave-pressure patch is incomplete: {missing}")
        return source

    count = source.count(ANCHOR)
    if count != 1:
        raise ApplyError(f"expected exactly one pinned IR3 RA anchor, found {count}")

    updated = source.replace(ANCHOR, REPLACEMENT, 1)
    if updated.count(MARKER) != 1:
        raise ApplyError("A840 wave-pressure marker was not installed exactly once")
    if updated.count("reg_independent_max_waves *= 2;") != 1:
        raise ApplyError("A840 wave-pressure target update is not unique")
    return updated


def apply_to_mesa(mesa_dir: Path) -> None:
    target = mesa_dir / SOURCE
    if not target.is_file():
        raise ApplyError(f"pinned IR3 register allocator source is missing: {target}")
    original = target.read_text(encoding="utf-8")
    updated = transform_source(original)
    if updated != original:
        target.write_text(updated, encoding="utf-8")
        print("[A840-FORGE] A840 compute register-pressure target raised to 32-wave occupancy")
    else:
        print("[A840-FORGE] A840 compute wave-pressure candidate already installed")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mesa-dir", type=Path, required=True)
    args = parser.parse_args()
    try:
        apply_to_mesa(args.mesa_dir)
    except (ApplyError, OSError) as exc:
        print(f"[A840-FORGE][FATAL] {exc}", file=sys.stderr)
        raise SystemExit(2) from exc


if __name__ == "__main__":
    main()
