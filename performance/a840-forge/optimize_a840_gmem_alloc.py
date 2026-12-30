#!/usr/bin/env python3
"""Install the opt-in A840 max-min GMEM allocator for the pinned Mesa source.

Only the Adreno 840 path uses the exact max-min solver. The upstream greedy
allocator remains byte-for-byte equivalent inside the fallback branch for
all other GPUs and for A840 layouts whose alignment constraints are unsupported.
"""
from __future__ import annotations

import argparse
from pathlib import Path
import sys

A840_CHIP_ID = "0xffff44050A31"
MARKER = "A840 FORGE: exact max-min GMEM block allocation"
FUNCTION = "tu_render_pass_gmem_config"

# Exact allocator region from MESA_COMMIT 6bdce2d3e53f35b3bed209688bffe83c0757b272.
# The pinned revision also has AVOID_CCU/custom-resolve handling immediately
# before this block; that code deliberately remains untouched by this patch.
ORIGINAL_REGION = """      /* TODO: this algorithm isn't optimal
       * for example, two attachments with cpp = {1, 4}
       * result:  nblocks = {12, 52}, pixels = 196608
       * optimal: nblocks = {13, 51}, pixels = 208896
       */
      uint32_t gmem_size = phys_dev->usable_gmem_size_gmem;
      if (layout == TU_GMEM_LAYOUT_AVOID_CCU) {
         gmem_size = MIN2(gmem_size, phys_dev->config_gmem.color_ccu_offset);
         if (custom_resolve_depth_stencil)
            gmem_size = MIN2(gmem_size, phys_dev->config_gmem.depth_ccu_offset);
      }
      uint32_t gmem_blocks = gmem_size / gmem_align;
      uint32_t offset = 0, pixels = ~0u, i;
      bool layout_impossible = false;
      for (i = 0; i < num_gmem_alloc; i++) {
         struct tu_gmem_alloc *alloc = &gmem_alloc[i];

         uint32_t align = MAX2(1, alloc->cpp >> block_align_shift);
         uint32_t nblocks = MAX2((gmem_blocks * alloc->cpp / cpp_total) & ~(align - 1), align);

         if (nblocks > gmem_blocks) {
            /* gmem layout impossible */
            layout_impossible = true;
            break;
         }

         gmem_blocks -= nblocks;
         cpp_total -= alloc->cpp;
         alloc->gmem_offset = offset;
         offset += nblocks * gmem_align;
         pixels = MIN2(pixels, nblocks * gmem_align / alloc->cpp);
      }

      /* Impossible layouts have no valid GMEM offsets. */
      if (layout_impossible) {
         pass->gmem_pixels[layout] = 0;
         continue;
      }

      pass->gmem_pixels[layout] = pixels;
"""

LEGACY_BODY = """bool layout_impossible = false;
for (i = 0; i < num_gmem_alloc; i++) {
   struct tu_gmem_alloc *alloc = &gmem_alloc[i];

   uint32_t align = MAX2(1, alloc->cpp >> block_align_shift);
   uint32_t nblocks = MAX2((gmem_blocks * alloc->cpp / cpp_total) & ~(align - 1), align);

   if (nblocks > gmem_blocks) {
      /* gmem layout impossible */
      layout_impossible = true;
      break;
   }

   gmem_blocks -= nblocks;
   cpp_total -= alloc->cpp;
   alloc->gmem_offset = offset;
   offset += nblocks * gmem_align;
   pixels = MIN2(pixels, nblocks * gmem_align / alloc->cpp);
}

/* Impossible layouts have no valid GMEM offsets. */
if (layout_impossible) {
   pass->gmem_pixels[layout] = 0;
   continue;
}

pass->gmem_pixels[layout] = pixels;"""


def _matching_delimiter(source: str, opening: int, left: str, right: str) -> int:
    """Find a matching delimiter while ignoring C/C++ comments and literals."""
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


def _function_body_span(source: str, name: str) -> tuple[int, int]:
    import re

    definitions: list[tuple[int, int]] = []
    for match in re.finditer(rf"\b{name}\s*\(", source):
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
            raise RuntimeError(f"cannot find closing brace of {name}()")
        definitions.append((pos, closing_brace))
    if len(definitions) != 1:
        raise RuntimeError(f"expected exactly one {name}() definition, found {len(definitions)}")
    return definitions[0]


def _build_replacement() -> str:
    legacy = "\n".join("         " + line if line else "" for line in LEGACY_BODY.splitlines())
    return f"""      /* {MARKER}
       * Maximize the minimum pixel capacity across all simultaneously-live
       * GMEM allocations. Other GPUs retain the upstream proportional split.
       */
      uint32_t gmem_size = phys_dev->usable_gmem_size_gmem;
      if (layout == TU_GMEM_LAYOUT_AVOID_CCU) {{
         gmem_size = MIN2(gmem_size, phys_dev->config_gmem.color_ccu_offset);
         if (custom_resolve_depth_stencil)
            gmem_size = MIN2(gmem_size, phys_dev->config_gmem.depth_ccu_offset);
      }}
      uint32_t gmem_blocks = gmem_size / gmem_align;
      uint32_t offset = 0, pixels = ~0u, i;
      bool use_exact_a840 = phys_dev->dev_id.chip_id == {A840_CHIP_ID};

      /* The exact solver relies on power-of-two block-alignment quanta. */
      for (uint32_t j = 0; use_exact_a840 && j < num_gmem_alloc; j++) {{
         const uint32_t cpp = gmem_alloc[j].cpp;
         const uint32_t align = MAX2(1u, cpp >> block_align_shift);
         if (cpp == 0 || (align & (align - 1)) != 0)
            use_exact_a840 = false;
      }}

      if (use_exact_a840) {{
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

         if (!fits(1)) {{
            /* Even a one-pixel tile cannot satisfy every alignment. */
            pass->gmem_pixels[layout] = 0;
            continue;
         }}

         uint64_t low = 1;
         uint64_t high = (uint64_t) total_gmem_blocks * gmem_align;
         while (low < high) {{
            const uint64_t mid = low + (high - low + 1) / 2;
            if (fits(mid))
               low = mid;
            else
               high = mid - 1;
         }}

         uint64_t allocation_offset = 0;
         for (uint32_t j = 0; j < num_gmem_alloc; j++) {{
            struct tu_gmem_alloc *alloc = &gmem_alloc[j];
            const uint64_t nblocks = required_blocks(low, alloc);
            alloc->gmem_offset = (uint32_t) allocation_offset;
            allocation_offset += nblocks * gmem_align;
         }}
         pass->gmem_pixels[layout] = (uint32_t) low;
      }} else {{
{legacy}
      }}
"""


def solve_max_min_pixels(
    gmem_blocks: int,
    gmem_align: int,
    cpp_values: list[int],
    block_align_shift: int = 3,
) -> tuple[int, list[int]]:
    """Return the max common pixel capacity and aligned block counts."""
    if gmem_blocks < 0 or gmem_align <= 0 or not cpp_values or any(cpp <= 0 for cpp in cpp_values):
        raise ValueError("invalid GMEM allocation dimensions")
    alignments = [max(1, cpp >> block_align_shift) for cpp in cpp_values]
    if any(align & (align - 1) for align in alignments):
        raise ValueError("exact solver requires power-of-two block alignments")

    def required(pixel_count: int, cpp: int, alignment: int) -> int:
        raw = (pixel_count * cpp + gmem_align - 1) // gmem_align
        return max(alignment, ((raw + alignment - 1) // alignment) * alignment)

    def fits(pixel_count: int) -> bool:
        used = 0
        for cpp, alignment in zip(cpp_values, alignments):
            used += required(pixel_count, cpp, alignment)
            if used > gmem_blocks:
                return False
        return True

    if not fits(1):
        return 0, [0 for _ in cpp_values]

    low, high = 1, gmem_blocks * gmem_align
    while low < high:
        mid = low + (high - low + 1) // 2
        if fits(mid):
            low = mid
        else:
            high = mid - 1
    return low, [required(low, cpp, alignment) for cpp, alignment in zip(cpp_values, alignments)]


def solve_legacy_pixels(
    gmem_blocks: int,
    gmem_align: int,
    cpp_values: list[int],
    block_align_shift: int = 3,
) -> tuple[int, list[int]]:
    """Reference model of Mesa's pinned proportional allocator."""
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
    """Patch the one allocator block from the pinned Mesa revision; idempotent."""
    marker_count = source.count(MARKER)
    if marker_count:
        if marker_count != 1:
            raise RuntimeError(f"{MARKER!r} appears {marker_count} times")
        required = (
            f"phys_dev->dev_id.chip_id == {A840_CHIP_ID}",
            "auto required_blocks =",
            "auto fits =",
            "pass->gmem_pixels[layout] = (uint32_t) low;",
            "bool layout_impossible = false;",
            "phys_dev->config_gmem.color_ccu_offset",
            "phys_dev->config_gmem.depth_ccu_offset",
        )
        missing = [token for token in required if token not in source]
        if missing:
            raise RuntimeError("existing A840 GMEM patch is incomplete: " + ", ".join(missing))
        return source

    fn_open, fn_close = _function_body_span(source, FUNCTION)
    function = source[fn_open:fn_close]
    if "TU_GMEM_LAYOUT_AVOID_CCU" not in function or "custom_resolve_depth_stencil" not in function:
        raise RuntimeError("tu_pass.cc does not match the reviewed pinned GMEM-layout implementation")
    # First accept the exact reviewed source block. If whitespace-only changes
    # ever occur, fail closed rather than replacing a guessed C++ region.
    if source.count(ORIGINAL_REGION) != 1 or ORIGINAL_REGION not in function:
        raise RuntimeError(
            "expected exactly one pinned Mesa GMEM allocation block; "
            "source differs from reviewed commit 6bdce2d3e53f35b3bed209688bffe83c0757b272"
        )

    updated = source.replace(ORIGINAL_REGION, _build_replacement(), 1)
    if updated.count(MARKER) != 1:
        raise RuntimeError("post-patch marker is not unique")
    if ORIGINAL_REGION in updated:
        raise RuntimeError("post-patch validation found the original allocator block")
    for token in (
        f"phys_dev->dev_id.chip_id == {A840_CHIP_ID}",
        "auto required_blocks =",
        "auto fits =",
        "pass->gmem_pixels[layout] = (uint32_t) low;",
        "bool layout_impossible = false;",
        "phys_dev->config_gmem.color_ccu_offset",
        "phys_dev->config_gmem.depth_ccu_offset",
    ):
        if token not in updated:
            raise RuntimeError(f"post-patch validation failed: missing {token}")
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
    print("[A840-FORGE] pinned-source A840 max-min GMEM allocator " + ("installed" if changed else "already installed"))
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
