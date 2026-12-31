#!/usr/bin/env python3
"""Use linear local-invocation order for shared-memory A840 compute shaders."""
from __future__ import annotations

import argparse
from pathlib import Path
import sys

SOURCE = Path("src/freedreno/ir3/ir3_nir.c")
ANCHOR = """      if (s->info.derivative_group == DERIVATIVE_GROUP_LINEAR)
         shader->cs.force_linear_dispatch = true;
"""
MARKER = "A840 FORGE: linearize shared-memory compute work items"
REPLACEMENT = """      /* A840 FORGE: linearize shared-memory compute work items. */
      if (s->info.derivative_group == DERIVATIVE_GROUP_LINEAR ||
          (shader->compiler->dev_id->chip_id == 0xffff44050A31 &&
           s->info.shared_size &&
           s->info.derivative_group != DERIVATIVE_GROUP_QUADS))
         shader->cs.force_linear_dispatch = true;
"""


class ApplyError(RuntimeError):
    pass


def transform_source(source: str) -> str:
    marker_count = source.count(MARKER)
    if marker_count:
        required = (
            "shader->compiler->dev_id->chip_id == 0xffff44050A31",
            "s->info.shared_size",
            "s->info.derivative_group != DERIVATIVE_GROUP_QUADS",
            "s->info.derivative_group == DERIVATIVE_GROUP_LINEAR",
            "shader->cs.force_linear_dispatch = true;",
        )
        missing = [part for part in required if source.count(part) != 1]
        if marker_count != 1 or missing:
            raise ApplyError(f"existing A840 shared-compute-order patch is incomplete or duplicated: {missing}")
        return source

    if source.count(ANCHOR) != 1:
        raise ApplyError(f"expected exactly one pinned compute-dispatch anchor, found {source.count(ANCHOR)}")
    result = source.replace(ANCHOR, REPLACEMENT, 1)
    if result.count(MARKER) != 1:
        raise ApplyError("A840 shared-compute-order marker was not installed exactly once")
    return result


def apply_to_mesa(mesa_dir: Path) -> None:
    target = mesa_dir / SOURCE
    if not target.is_file():
        raise ApplyError(f"pinned IR3 NIR source is missing: {target}")
    original = target.read_text(encoding="utf-8")
    updated = transform_source(original)
    if updated != original:
        target.write_text(updated, encoding="utf-8")
        print("[A840-FORGE] shared-memory A840 compute shaders use linear work-item order")
    else:
        print("[A840-FORGE] shared-memory linear work-item order already installed")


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
