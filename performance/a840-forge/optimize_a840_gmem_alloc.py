#!/usr/bin/env python3
"""Install the opt-in A840 max-min GMEM allocation improvement.

The upstream proportional allocator is retained verbatim for every non-A840
GPU and as a fail-safe fallback when the A840 constraints cannot be satisfied.
For A840, binary search finds the largest common pixel capacity that can be
provided to every live GMEM allocation while respecting each allocation's
block-alignment requirement.
"""
from __future__ import annotations

import argparse
from pathlib import Path
import sys

A840_CHIP_ID = "0xffff44050A31"
MARKER = "A840 FORGE: exact max-min GMEM block allocation"

ORIGINAL = """      uint32_t gmem_blocks = gmem_size / gmem_align;
      uint32_t offset = 0, pixels = ~0u, i;
      for (i = 0; i < num_gmem_alloc; i++) {
         struct tu_gmem_alloc *alloc = &gmem_alloc[i];

         uint32_t align = MAX2(1, alloc->cpp >> block_align_shift);
         uint32_t nblocks = MAX2((gmem_blocks * alloc->cpp / cpp_total) & ~(align - 1), align);

         if (nblocks > gmem_blocks) {
            /* gmem layout impossible */
            pass->gmem_pixels[layout] = 0;
            continue;
         }

         gmem_blocks -= nblocks;
         cpp_total -= alloc->cpp;
         alloc->gmem_offset = offset;
         offset += nblocks * gmem_align;
         pixels = MIN2(pixels, nblocks * gmem_align / alloc->cpp);
      }

      pass->gmem_pixels[layout] = pixels;
"""

REPLACEMENT = f"""      uint32_t gmem_blocks = gmem_size / gmem_align;
      uint32_t offset = 0, pixels = ~0u, i;

      /* Preserve Mesa's conservative proportional allocator for other GPUs. */
      auto allocate_legacy = [&]() {{
         uint32_t remaining_blocks = gmem_blocks;
         uint32_t remaining_cpp = cpp_total;
         for (i = 0; i < num_gmem_alloc; i++) {{
            struct tu_gmem_alloc *alloc = &gmem_alloc[i];

            uint32_t align = MAX2(1, alloc->cpp >> block_align_shift);
            uint32_t nblocks = MAX2((remaining_blocks * alloc->cpp / remaining_cpp) & ~(align - 1), align);

            if (nblocks > remaining_blocks) {{
               /* gmem layout impossible */
               pass->gmem_pixels[layout] = 0;
               continue;
            }}

            remaining_blocks -= nblocks;
            remaining_cpp -= alloc->cpp;
            alloc->gmem_offset = offset;
            offset += nblocks * gmem_align;
            pixels = MIN2(pixels, nblocks * gmem_align / alloc->cpp);
         }}
         pass->gmem_pixels[layout] = pixels;
      }};

      if (phys_dev->dev_id.chip_id == {A840_CHIP_ID}) {{
         /* {MARKER}
          * Maximize the minimum pixel capacity across all simultaneously-live
          * allocations. The old proportional split can lose whole GMEM blocks
          * to rounding and produce a smaller tile than necessary.
          */
         const uint32_t total_gmem_blocks = gmem_blocks;
         auto required_blocks = [&](uint64_t pixel_count, const struct tu_gmem_alloc *alloc) -> uint64_t {{
            const uint64_t align = MAX2(1u, alloc->cpp >> block_align_shift);
            const uint64_t bytes = pixel_count * alloc->cpp;
            const uint64_t raw_blocks = (bytes + gmem_align - 1) / gmem_align;
            return MAX2(align, ((raw_blocks + align - 1) / align) * align);
         }};
         auto fits = [&](uint64_t pixel_count) -> bool {{
            uint64_t used_blocks = 0;
            for (uint32_t j = 0; j < num_gmem_alloc; j++) {{
               used_blocks += required_blocks(pixel_count, &gmem_alloc[j]);
               if (used_blocks > total_gmem_blocks)
                  return false;
            }}
            return true;
         }};

         bool power_of_two_alignments = true;
         for (uint32_t j = 0; j < num_gmem_alloc; j++) {{
            const uint32_t align = MAX2(1u, gmem_alloc[j].cpp >> block_align_shift);
            if ((align & (align - 1)) != 0) {{
               power_of_two_alignments = false;
               break;
            }}
         }}

         if (power_of_two_alignments && fits(1)) {{
            uint64_t low = 1;
            uint64_t high = (uint64_t) total_gmem_blocks * gmem_align;
            while (low < high) {{
               const uint64_t mid = low + (high - low + 1) / 2;
               if (fits(mid))
                  low = mid;
               else
                  high = mid - 1;
            }}

            uint32_t allocation_offset = 0;
            for (uint32_t j = 0; j < num_gmem_alloc; j++) {{
               struct tu_gmem_alloc *alloc = &gmem_alloc[j];
               const uint64_t nblocks = required_blocks(low, alloc);
               alloc->gmem_offset = allocation_offset;
               allocation_offset += (uint32_t) (nblocks * gmem_align);
            }}
            pass->gmem_pixels[layout] = (uint32_t) low;
         }} else {{
            /* Non-power-of-two alignment or no feasible tile: keep upstream behavior. */
            allocate_legacy();
         }}
      }} else {{
         allocate_legacy();
      }}
"""


def solve_max_min_pixels(gmem_blocks: int, gmem_align: int, cpp_values: list[int], block_align_shift: int = 3) -> tuple[int, list[int]]:
    """Reference model of the exact allocator; returns max pixels and block counts."""
    if gmem_blocks < 0 or gmem_align <= 0 or not cpp_values or any(cpp <= 0 for cpp in cpp_values):
        raise ValueError("invalid GMEM allocation dimensions")

    alignments = [max(1, cpp >> block_align_shift) for cpp in cpp_values]
    if any(align & (align - 1) for align in alignments):
        raise ValueError("exact reference solver requires power-of-two block alignments")

    def required(pixel_count: int, cpp: int, alignment: int) -> int:
        raw = (pixel_count * cpp + gmem_align - 1) // gmem_align
        return max(alignment, ((raw + alignment - 1) // alignment) * alignment)

    def fits(pixel_count: int) -> bool:
        return sum(required(pixel_count, cpp, align) for cpp, align in zip(cpp_values, alignments)) <= gmem_blocks

    if not fits(1):
        return 0, [0 for _ in cpp_values]

    low, high = 1, gmem_blocks * gmem_align
    while low < high:
        mid = low + (high - low + 1) // 2
        if fits(mid):
            low = mid
        else:
            high = mid - 1

    return low, [required(low, cpp, align) for cpp, align in zip(cpp_values, alignments)]


def solve_legacy_pixels(gmem_blocks: int, gmem_align: int, cpp_values: list[int], block_align_shift: int = 3) -> tuple[int, list[int]]:
    """Reference model of Mesa's old greedy proportional allocator."""
    remaining_blocks = gmem_blocks
    remaining_cpp = sum(cpp_values)
    blocks: list[int] = []
    pixels = 0xFFFFFFFF
    for cpp in cpp_values:
        align = max(1, cpp >> block_align_shift)
        nblocks = max((remaining_blocks * cpp // remaining_cpp) & ~(align - 1), align)
        if nblocks > remaining_blocks:
            return 0, blocks
        remaining_blocks -= nblocks
        remaining_cpp -= cpp
        blocks.append(nblocks)
        pixels = min(pixels, nblocks * gmem_align // cpp)
    return pixels, blocks


def patch_source(source: str) -> str:
    """Apply once, fail closed on unknown source, and keep the A840 guard exact."""
    marker_count = source.count(MARKER)
    if marker_count == 1:
        required = (
            MARKER,
            f"phys_dev->dev_id.chip_id == {A840_CHIP_ID}",
            "power_of_two_alignments",
            "auto required_blocks =",
            "auto allocate_legacy =",
            "pass->gmem_pixels[layout] = (uint32_t) low;",
        )
        missing = [token for token in required if token not in source]
        if missing:
            raise RuntimeError("existing A840 GMEM marker has incomplete implementation: " + ", ".join(missing))
        return source
    if marker_count > 1:
        raise RuntimeError(f"{MARKER!r} appears {marker_count} times")
    original_count = source.count(ORIGINAL)
    if original_count != 1:
        raise RuntimeError(
            "expected exactly one upstream proportional GMEM allocator block; "
            f"found {original_count}; refusing to patch an unreviewed Mesa source"
        )

    updated = source.replace(ORIGINAL, REPLACEMENT, 1)
    required = (
        MARKER,
        f"phys_dev->dev_id.chip_id == {A840_CHIP_ID}",
        "auto required_blocks =",
        "auto allocate_legacy =",
        "pass->gmem_pixels[layout] = (uint32_t) low;",
    )
    missing = [token for token in required if token not in updated]
    if missing:
        raise RuntimeError("post-patch validation failed: " + ", ".join(missing))
    if updated.count(MARKER) != 1:
        raise RuntimeError("post-patch marker is not unique")
    return updated


def apply_to_mesa(mesa_dir: Path) -> bool:
    path = mesa_dir / "src/freedreno/vulkan/tu_pass.cc"
    try:
        source = path.read_text(encoding="utf-8")
    except OSError as exc:
        raise RuntimeError(f"cannot read {path}: {exc}") from exc

    updated = patch_source(source)
    changed = updated != source
    if changed:
        path.write_text(updated, encoding="utf-8")
    print("[A840-FORGE] A840 exact max-min GMEM allocator " + ("installed" if changed else "already installed"))
    return changed


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Install the opt-in A840 exact GMEM block allocator")
    parser.add_argument("--mesa-dir", required=True, type=Path)
    args = parser.parse_args(argv)
    try:
        apply_to_mesa(args.mesa_dir)
    except Exception as exc:
        print(f"[A840-FORGE][ERROR] {exc}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
