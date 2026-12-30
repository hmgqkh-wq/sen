#!/usr/bin/env python3
"""Select LDIB for narrow, uniform-address SSBO loads on the exact A840."""
from __future__ import annotations

import argparse
from pathlib import Path
import sys

SOURCE = Path("src/freedreno/ir3/ir3_compiler_nir.c")
ANCHOR = "       !ctx->compiler->has_isam_ssbo) {"
MARKER = "A840 FORGE: uniform-address SSBO LDIB candidate"
REPLACEMENT = """       !ctx->compiler->has_isam_ssbo ||
       /* A840 FORGE: uniform-address SSBO LDIB candidate.
        * The normal SSBO callback emits LDIB; restrict this to addresses
        * proven uniform, 32-bit values and a 7-bit base immediate.
        */
       (ctx->compiler->dev_id->chip_id == 0xffff44050A31 &&
        !intr->def.divergent &&
        intr->def.bit_size == 32 &&
        nir_intrinsic_base(intr) < 128)) {"""


class ApplyError(RuntimeError):
    pass


def transform_source(source: str) -> str:
    marker_count = source.count(MARKER)
    if marker_count:
        if marker_count != 1:
            raise ApplyError(f"expected one LDIB marker, found {marker_count}")
        required = (
            "ctx->compiler->dev_id->chip_id == 0xffff44050A31",
            "!intr->def.divergent",
            "intr->def.bit_size == 32",
            "nir_intrinsic_base(intr) < 128",
        )
        missing = [item for item in required if source.count(item) != 1]
        if missing:
            raise ApplyError(f"existing LDIB marker has incomplete or duplicated guards: {missing}")
        return source

    anchor_count = source.count(ANCHOR)
    if anchor_count != 1:
        raise ApplyError(
            "expected exactly one pinned SSBO/ISAM selection anchor; "
            f"found {anchor_count}"
        )
    updated = source.replace(ANCHOR, REPLACEMENT, 1)
    if updated.count(MARKER) != 1:
        raise ApplyError("LDIB transformation did not install exactly one marker")
    return updated


def apply_to_mesa(mesa_dir: Path) -> None:
    target = mesa_dir / SOURCE
    if not target.is_file():
        raise ApplyError(f"pinned IR3 source is missing: {target}")
    original = target.read_text(encoding="utf-8")
    updated = transform_source(original)
    if updated != original:
        target.write_text(updated, encoding="utf-8")
        print("[A840-FORGE] uniform-address SSBO loads use LDIB on exact A840")
    else:
        print("[A840-FORGE] uniform-address SSBO LDIB selection already installed")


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
