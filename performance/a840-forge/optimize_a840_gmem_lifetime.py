#!/usr/bin/env python3
"""Install the opt-in A840 GMEM lifetime-slot capacity promotion candidate.

When attachment lifetimes do not overlap, the pinned allocator can sometimes
reuse a free smaller slot by promoting its cpp capacity. A840-only, opt-in.
"""
from __future__ import annotations

import argparse
from pathlib import Path
import sys

RELATIVE_PATH = Path("src/freedreno/vulkan/tu_pass.cc")
A840_CHIP_ID = "0xffff44050A31"
MARKER = "A840 FORGE: A840 GMEM lifetime-slot capacity promotion v1"

OLD_ALLOCATOR = """static struct tu_gmem_alloc *
tu_gmem_alloc(struct tu_gmem_alloc *allocs,
              uint32_t *num_allocs,
              uint32_t cpp,
              uint32_t first_subpass,
              uint32_t last_subpass)
{
   struct tu_gmem_alloc *alloc = NULL;

   /* Find an allocation that is free during our subpass range, with the
    * closet usable cpp.
    */
   for (int i = 0; i < *num_allocs; i++) {
      if (!(allocs[i].first_subpass > last_subpass ||
            allocs[i].last_subpass < first_subpass)) {
         continue;
      }

      if (allocs[i].cpp == cpp) {
         alloc = &allocs[i];
         break;
      }
      if (allocs[i].cpp > cpp && (!alloc || alloc->cpp > allocs[i].cpp))
         alloc = &allocs[i];
   }
   if (alloc) {
      /* Expand the range of the existing allocation */
      alloc->first_subpass = MIN2(alloc->first_subpass, first_subpass);
      alloc->last_subpass = MAX2(alloc->last_subpass, last_subpass);
   } else {
      /* Make a new gmem allocation for this cpp. */
      alloc = &allocs[(*num_allocs)++];
      alloc->cpp = cpp;
      alloc->first_subpass = first_subpass;
      alloc->last_subpass = last_subpass;
   }

   return alloc;
}"""

NEW_ALLOCATOR = """static struct tu_gmem_alloc *
tu_gmem_alloc(struct tu_gmem_alloc *allocs,
              uint32_t *num_allocs,
              uint32_t cpp,
              uint32_t first_subpass,
              uint32_t last_subpass,
              bool allow_capacity_promotion,
              uint32_t *promotion_count)
{
   struct tu_gmem_alloc *alloc = NULL;
   struct tu_gmem_alloc *promotion_candidate = NULL;

   /* Preserve exact/larger best-fit slots. Only if none exists, consider the
    * largest smaller free slot and promote its reserved cpp capacity.
    */
   for (int i = 0; i < *num_allocs; i++) {
      if (!(allocs[i].first_subpass > last_subpass ||
            allocs[i].last_subpass < first_subpass)) {
         continue;
      }

      if (allocs[i].cpp == cpp) {
         alloc = &allocs[i];
         break;
      }
      if (allocs[i].cpp > cpp) {
         if (!alloc || alloc->cpp > allocs[i].cpp)
            alloc = &allocs[i];
      } else if (allow_capacity_promotion &&
                 (!promotion_candidate || promotion_candidate->cpp < allocs[i].cpp)) {
         promotion_candidate = &allocs[i];
      }
   }

   if (!alloc && allow_capacity_promotion && promotion_candidate) {
      alloc = promotion_candidate;
      alloc->cpp = cpp;
      if (promotion_count)
         (*promotion_count)++;
   }

   if (alloc) {
      alloc->first_subpass = MIN2(alloc->first_subpass, first_subpass);
      alloc->last_subpass = MAX2(alloc->last_subpass, last_subpass);
   } else {
      alloc = &allocs[(*num_allocs)++];
      alloc->cpp = cpp;
      alloc->first_subpass = first_subpass;
      alloc->last_subpass = last_subpass;
   }

   return alloc;
}"""

def _replace_once(source: str, old: str, new: str, label: str) -> str:
    count = source.count(old)
    if count != 1:
        raise RuntimeError(f"expected exactly one {label} anchor; found {count}")
    return source.replace(old, new, 1)


def patch_source(source: str) -> str:
    if MARKER in source:
        required = (
            "bool allow_capacity_promotion",
            "promotion_candidate",
            "a840_lifetime_promotion",
            f"phys_dev->dev_id.chip_id == {A840_CHIP_ID}",
            "[A840-FORGE][GMEM-LIFETIME]",
        )
        missing = [item for item in required if item not in source]
        if source.count(MARKER) != 1 or missing:
            raise RuntimeError("existing GMEM lifetime patch is incomplete: " + ", ".join(missing))
        return source

    updated = _replace_once(
        source, '#include "tu_image.h"\n',
        '#include "tu_image.h"\n#include "util/log.h"\n',
        "Mesa logging include"
    )
    updated = _replace_once(updated, OLD_ALLOCATOR, NEW_ALLOCATOR, "pinned tu_gmem_alloc")
    updated = _replace_once(
        updated,
        "   STACK_ARRAY(struct tu_gmem_alloc, gmem_alloc, 2 * pass->attachment_count);\n"
        "   STACK_ARRAY(struct tu_gmem_alloc *, att_gmem_alloc, 2 * pass->attachment_count);\n\n",
        "   STACK_ARRAY(struct tu_gmem_alloc, gmem_alloc, 2 * pass->attachment_count);\n"
        "   STACK_ARRAY(struct tu_gmem_alloc *, att_gmem_alloc, 2 * pass->attachment_count);\n\n"
        "   const bool a840_lifetime_promotion =\n"
        f"      phys_dev->dev_id.chip_id == {A840_CHIP_ID};\n"
        "   uint32_t a840_lifetime_promotion_count = 0;\n\n",
        "GMEM allocation table setup"
    )
    updated = _replace_once(
        updated,
        "            att_gmem_alloc[i * 2] =\n"
        "               tu_gmem_alloc(gmem_alloc, &num_gmem_alloc, att->cpp,\n"
        "                           att->first_subpass_idx, att->last_subpass_idx);",
        "            att_gmem_alloc[i * 2] =\n"
        "               tu_gmem_alloc(gmem_alloc, &num_gmem_alloc, att->cpp,\n"
        "                           att->first_subpass_idx, att->last_subpass_idx,\n"
        "                           a840_lifetime_promotion, &a840_lifetime_promotion_count);",
        "color attachment allocator call"
    )
    updated = _replace_once(
        updated,
        "               att_gmem_alloc[i * 2 + 1] =\n"
        "                  tu_gmem_alloc(gmem_alloc, &num_gmem_alloc, att->samples,\n"
        "                              att->first_subpass_idx, att->last_subpass_idx);",
        "               att_gmem_alloc[i * 2 + 1] =\n"
        "                  tu_gmem_alloc(gmem_alloc, &num_gmem_alloc, att->samples,\n"
        "                              att->first_subpass_idx, att->last_subpass_idx,\n"
        "                              a840_lifetime_promotion, &a840_lifetime_promotion_count);",
        "stencil attachment allocator call"
    )
    updated = _replace_once(
        updated,
        "   }\nout:\n   STACK_ARRAY_FINISH(gmem_alloc);",
        "   }\n\n"
        "   if (a840_lifetime_promotion_count)\n"
        "      mesa_logi(\"[A840-FORGE][GMEM-LIFETIME] promoted_slots=%u attachments=%u\",\n"
        "                a840_lifetime_promotion_count, pass->attachment_count);\n"
        "out:\n   STACK_ARRAY_FINISH(gmem_alloc);",
        "GMEM layout completion"
    )
    function_anchor = "static void\ntu_render_pass_gmem_config(struct tu_render_pass *pass,"
    updated = _replace_once(
        updated, function_anchor,
        "/* " + MARKER + " */\n" + function_anchor,
        "GMEM config function"
    )

    required = (
        MARKER,
        "bool allow_capacity_promotion",
        "promotion_candidate",
        "a840_lifetime_promotion",
        f"phys_dev->dev_id.chip_id == {A840_CHIP_ID}",
        "[A840-FORGE][GMEM-LIFETIME]",
    )
    missing = [item for item in required if item not in updated]
    if missing:
        raise RuntimeError("post-patch validation failed: " + ", ".join(missing))
    return updated


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Install A840 GMEM lifetime-slot promotion")
    parser.add_argument("--mesa-dir", required=True, type=Path)
    args = parser.parse_args(argv)
    path = args.mesa_dir / RELATIVE_PATH
    try:
        original = path.read_text(encoding="utf-8")
        updated = patch_source(original)
        if updated != original:
            path.write_text(updated, encoding="utf-8")
            print("[A840-FORGE] installed " + MARKER)
        else:
            print("[A840-FORGE] verified " + MARKER)
    except (OSError, RuntimeError) as exc:
        print(f"[A840-FORGE][ERROR] {exc}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
