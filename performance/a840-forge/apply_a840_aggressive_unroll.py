#!/usr/bin/env python3
"""Raise the aggressive unroll budget only for the exact Adreno 840 compiler."""
from __future__ import annotations
import argparse
from pathlib import Path
import sys

SOURCE = Path("src/freedreno/ir3/ir3_compiler.c")
ANCHOR = "   compiler->nir_options = ir3_base_options;"
MARKER = "A840 FORGE: aggressive compute loop unrolling"
REPLACEMENT = """   compiler->nir_options = ir3_base_options;
   /* A840 FORGE: aggressive compute loop unrolling. */
   if (dev_id->chip_id == 0xffff44050A31)
      compiler->nir_options.max_unroll_iterations_aggressive = 128;
"""

class ApplyError(RuntimeError):
    pass

def transform_source(source: str) -> str:
    if MARKER in source:
        if source.count(MARKER) != 1 or source.count("compiler->nir_options.max_unroll_iterations_aggressive = 128;") != 1:
            raise ApplyError("existing A840 aggressive-unroll override is incomplete or duplicated")
        if source.count("dev_id->chip_id == 0xffff44050A31") != 1:
            raise ApplyError("aggressive-unroll override lost its exact A840 device guard")
        return source
    if source.count(ANCHOR) != 1:
        raise ApplyError(f"expected exactly one IR3 compiler-options anchor, found {source.count(ANCHOR)}")
    result = source.replace(ANCHOR, REPLACEMENT, 1)
    if result.count(MARKER) != 1:
        raise ApplyError("A840 aggressive-unroll marker was not installed exactly once")
    return result

def apply_to_mesa(mesa_dir: Path) -> None:
    target = mesa_dir / SOURCE
    if not target.is_file():
        raise ApplyError(f"pinned IR3 compiler source is missing: {target}")
    old = target.read_text(encoding="utf-8")
    new = transform_source(old)
    if new != old:
        target.write_text(new, encoding="utf-8")
        print("[A840-FORGE] aggressive NIR loop unroll budget set to 128 for exact A840")
    else:
        print("[A840-FORGE] exact A840 aggressive-unroll option already installed")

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
