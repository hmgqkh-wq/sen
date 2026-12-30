#!/usr/bin/env python3
"""Install A8XX LRZ colour-component and resolve-state optimizations."""
from __future__ import annotations

import argparse
import sys
from pathlib import Path

def _replace(source: str, old: str, new: str, marker: str, label: str) -> str:
    count = source.count(marker)
    if count == 1:
        return source
    if count > 1:
        raise RuntimeError(f"{label}: marker appears more than once")
    count = source.count(old)
    if count != 1:
        raise RuntimeError(f"{label}: expected one exact source anchor, found {count}")
    return source.replace(old, new, 1)

def patch_pipeline(source: str) -> str:
    markers = (
        "CHIP >= A8XX ? 2 : 0",
        "uint32_t lrz_color_comp_mask = 0;",
        "lrz_color_comp_mask |= (att->write_mask",
        "GRAS_LRZ_COLOR_COMP_MASK(CHIP",
    )
    present = [m in source for m in markers]
    if any(present) and not all(present):
        raise RuntimeError("partial A8XX LRZ color-mask patch; refusing to layer")
    if all(present):
        if any(source.count(m) != 1 for m in markers):
            raise RuntimeError("duplicate A8XX LRZ color-mask markers")
        return source

    source = _replace(
        source,
        "      MAX2(cb->attachment_count, 1) : cb->attachment_count;\n"
        "   return 8 + 5 * num_rts;\n",
        "      MAX2(cb->attachment_count, 1) : cb->attachment_count;\n"
        "   return 8 + (CHIP >= A8XX ? 2 : 0) + 5 * num_rts;\n",
        markers[0], "A8XX blend-state allocation",
    )
    source = _replace(
        source,
        "   unsigned num_remapped_rts = 0;\n",
        "   unsigned num_remapped_rts = 0;\n"
        "   uint32_t lrz_color_comp_mask = 0;\n",
        markers[1], "LRZ color-mask accumulator",
    )
    source = _replace(
        source,
        "      if ((cb->color_write_enables & (1u << i)) && i < cb->attachment_count) {\n"
        "         const enum a3xx_rb_blend_opcode color_op",
        "      if ((cb->color_write_enables & (1u << i)) && i < cb->attachment_count) {\n"
        "         if (CHIP >= A8XX && remapped_idx < 8)\n"
        "            lrz_color_comp_mask |= (att->write_mask & 0xf) << (remapped_idx * 4);\n"
        "         const enum a3xx_rb_blend_opcode color_op",
        markers[2], "MRT write-mask accumulation",
    )
    source = _replace(
        source,
        "   tu_cs_emit_regs(cs, A6XX_RB_PS_MRT_CNTL(.mrt = num_remapped_rts));\n}\n",
        "   tu_cs_emit_regs(cs, A6XX_RB_PS_MRT_CNTL(.mrt = num_remapped_rts));\n"
        "   if (CHIP >= A8XX)\n"
        "      tu_cs_emit_regs(cs, GRAS_LRZ_COLOR_COMP_MASK(CHIP, .dword = lrz_color_comp_mask));\n"
        "}\n",
        markers[3], "LRZ color-mask register emission",
    )
    return source

def patch_devices(source: str) -> str:
    marker = "A6XXRegs.REG_A8XX_RB_RESOLVE_CR_CNTL"
    if marker in source:
        if source.count(marker) != 1:
            raise RuntimeError("A8XX resolve-control marker is duplicated")
        return source
    old = "        [A6XXRegs.REG_A8XX_RB_RESOLVE_CNTL_5, 0x00000001],\n"
    if source.count(old) != 1:
        raise RuntimeError("expected exactly one A8XX resolve preamble anchor")
    return source.replace(
        old,
        "        [A6XXRegs.REG_A8XX_RB_RESOLVE_CR_CNTL, 0x00000001],\n"
        + old,
        1,
    )

def apply(mesa: Path) -> None:
    pipeline_path = mesa / "src/freedreno/vulkan/tu_pipeline.cc"
    devices_path = mesa / "src/freedreno/common/freedreno_devices.py"
    pipeline = patch_pipeline(pipeline_path.read_text(encoding="utf-8"))
    devices = patch_devices(devices_path.read_text(encoding="utf-8"))
    if pipeline.count("GRAS_LRZ_COLOR_COMP_MASK(CHIP") != 1:
        raise RuntimeError("final A8XX LRZ register check failed")
    if devices.count("A6XXRegs.REG_A8XX_RB_RESOLVE_CR_CNTL") != 1:
        raise RuntimeError("final A8XX resolve register check failed")
    # Write only after both source files passed their structural checks.
    pipeline_path.write_text(pipeline, encoding="utf-8")
    devices_path.write_text(devices, encoding="utf-8")
    print("[A840-FORGE] A8XX LRZ color mask + resolve-control state installed")

def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mesa-dir", required=True, type=Path)
    args = parser.parse_args()
    try:
        apply(args.mesa_dir.resolve())
    except (OSError, RuntimeError) as exc:
        print(f"[A840-FORGE][ERROR] {exc}", file=sys.stderr)
        return 2
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
