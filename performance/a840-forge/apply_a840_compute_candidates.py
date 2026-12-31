#!/usr/bin/env python3
"""Install narrowly scoped A840 compute scheduling candidates."""
from __future__ import annotations

import argparse
from pathlib import Path
import sys

DEVICE_SOURCE = Path("src/freedreno/common/freedreno_devices.py")
COMMAND_SOURCE = Path("src/freedreno/vulkan/tu_cmd_buffer.cc")

DEVICE_LINE = 'GPUId(chip_id=0xffff44050A31, name="Adreno (TM) 840"),'
PROFILE_MARKER = "A840 FORGE: disable scalar ALU on the exact A840 profile"
PROFILE_ANCHOR = "GPUProps(shading_rate_matches_vk = True)"
PROFILE_REPLACEMENT = """# A840 FORGE: disable scalar ALU on the exact A840 profile.
         GPUProps(shading_rate_matches_vk = True,
                  has_scalar_alu = False)"""

WGE_MARKER = "A840 FORGE: linear workgroup launch for exact A840"
WGE_ANCHOR = """   unsigned tile_height = ir3_cs_wg_tile_height(v->local_size[1], z_column_order);
   return SP_CS_WGE_CNTL(CHIP, .linearlocalidregid = regid(63, 0), .threadsize = thrsz_cs,
                         .workgrouprastorderzfirsten = z_column_order, .wgtilewidth = 4, .wgtileheight = tile_height);
"""
WGE_REPLACEMENT = """   unsigned tile_height = ir3_cs_wg_tile_height(v->local_size[1], z_column_order);
   /* A840 FORGE: linear workgroup launch for exact A840. */
   bool tile_wgs = dev->physical_device->dev_id.chip_id != 0xffff44050A31;
   return SP_CS_WGE_CNTL(CHIP, .linearlocalidregid = regid(63, 0), .threadsize = thrsz_cs,
                         .workgrouprastorderzfirsten = z_column_order,
                         .wgtilewidth = tile_wgs ? 4 : 0,
                         .wgtileheight = tile_wgs ? tile_height : 0);
"""


class ApplyError(RuntimeError):
    pass


def _a840_profile_span(source: str) -> tuple[int, int]:
    count = source.count(DEVICE_LINE)
    if count != 1:
        raise ApplyError(f"expected exactly one exact A840 device entry, found {count}")
    device_at = source.index(DEVICE_LINE)
    start = source.rfind("add_gpus([", 0, device_at)
    end = source.find("\nadd_gpus([", device_at + len(DEVICE_LINE))
    if start < 0 or end < 0:
        raise ApplyError("could not isolate the exact A840 profile block")
    return start, end


def transform_scalar_alu(source: str) -> str:
    start, end = _a840_profile_span(source)
    block = source[start:end]
    marker_count = block.count(PROFILE_MARKER)
    if marker_count:
        if marker_count != 1 or block.count("has_scalar_alu = False") != 1:
            raise ApplyError("existing exact-A840 scalar-ALU override is incomplete or duplicated")
        return source

    if block.count(PROFILE_ANCHOR) != 1:
        raise ApplyError("expected exactly one scalar-ALU property anchor in the A840 profile")
    updated_block = block.replace(PROFILE_ANCHOR, PROFILE_REPLACEMENT, 1)
    updated = source[:start] + updated_block + source[end:]
    if updated.count(PROFILE_MARKER) != 1:
        raise ApplyError("scalar-ALU marker was not installed exactly once")
    return updated


def transform_linear_workgroup(source: str) -> str:
    marker_count = source.count(WGE_MARKER)
    if marker_count:
        if marker_count != 1:
            raise ApplyError(f"expected one linear-workgroup marker, found {marker_count}")
        required = (
            "dev->physical_device->dev_id.chip_id != 0xffff44050A31",
            ".wgtilewidth = tile_wgs ? 4 : 0",
            ".wgtileheight = tile_wgs ? tile_height : 0",
        )
        missing = [item for item in required if source.count(item) != 1]
        if missing:
            raise ApplyError(f"existing linear-workgroup patch is incomplete: {missing}")
        return source

    if source.count(WGE_ANCHOR) != 1:
        raise ApplyError(f"expected exactly one pinned WGE control anchor, found {source.count(WGE_ANCHOR)}")
    updated = source.replace(WGE_ANCHOR, WGE_REPLACEMENT, 1)
    if updated.count(WGE_MARKER) != 1:
        raise ApplyError("linear-workgroup marker was not installed exactly once")
    return updated


def apply_to_mesa(mesa_dir: Path) -> None:
    device_path = mesa_dir / DEVICE_SOURCE
    command_path = mesa_dir / COMMAND_SOURCE
    if not device_path.is_file() or not command_path.is_file():
        raise ApplyError("pinned Mesa device database or Turnip command-buffer source is missing")

    original_device = device_path.read_text(encoding="utf-8")
    original_command = command_path.read_text(encoding="utf-8")

    # Validate both transforms before writing either file.
    updated_device = transform_scalar_alu(original_device)
    updated_command = transform_linear_workgroup(original_command)

    if updated_device != original_device:
        device_path.write_text(updated_device, encoding="utf-8")
        print("[A840-FORGE] scalar ALU disabled for exact three-slice A840 profile")
    else:
        print("[A840-FORGE] exact A840 scalar-ALU override already installed")

    if updated_command != original_command:
        command_path.write_text(updated_command, encoding="utf-8")
        print("[A840-FORGE] compute workgroup tiling disabled for exact A840")
    else:
        print("[A840-FORGE] exact A840 linear workgroup mode already installed")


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
