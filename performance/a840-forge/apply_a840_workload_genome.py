#!/usr/bin/env python3
"""Install the opt-in A840 contextual render-pass workload key.

The feature refines Turnip's existing per-render-pass autotune history key.
It is active only on the 3-slice Adreno 840 and only when
TU_A840_WORKLOAD_GENOME=1 is present at runtime. Other GPUs and the default
A840 runtime path retain the exact upstream key layout.
"""
from __future__ import annotations

import argparse
from pathlib import Path
import sys

MARKER = "A840 FORGE: contextual render-pass workload genome v1"
RELATIVE_PATH = Path("src/freedreno/vulkan/tu_autotune.cc")

ANCHOR_CONFIG = """   auto get_hash = [&](uint32_t *data, size_t size) {
      uint32_t *ptr = data;
"""

REPLACEMENT_CONFIG = f"""   /* {MARKER}
    * Separate autotune histories for materially different render workloads
    * which reuse the same attachments. Coarse buckets avoid over-fragmenting
    * history for small render-area or bandwidth-estimate changes.
    */
   static const bool a840_workload_genome_requested = []() {{
      const char *option = os_get_option("TU_A840_WORKLOAD_GENOME");
      return option && std::string_view(option) == "1";
   }}();
   const bool use_a840_workload_genome =
      a840_workload_genome_requested &&
      cmd->device->physical_device->dev_id.chip_id == 0xffff44050A31;
   static std::atomic<bool> a840_workload_genome_log_emitted = false;
   if (use_a840_workload_genome &&
       !a840_workload_genome_log_emitted.exchange(true, std::memory_order_relaxed))
      mesa_logi("[A840-FORGE] contextual RP workload genome v1 active");

   uint32_t a840_genome[9] = {{}};
   if (use_a840_workload_genome) {{
      auto log2_bucket = [](uint64_t value) -> uint32_t {{
         uint32_t bucket = 0;
         while (value) {{
            bucket++;
            value >>= 1;
         }}
         return bucket;
      }};
      const VkExtent2D &render_extent = cmd->state.render_areas[0].extent;
      /* Inputs are known before the first draw: no draw-count-dependent data. */
      a840_genome[0] = pass->subpass_count;
      a840_genome[1] = pass->num_views;
      a840_genome[2] = log2_bucket(pass->sysmem_bandwidth_per_pixel);
      a840_genome[3] = log2_bucket(pass->gmem_bandwidth_per_pixel);
      a840_genome[4] = (render_extent.width + 127) / 128;
      a840_genome[5] = (render_extent.height + 127) / 128;
      a840_genome[6] = log2_bucket(pass->gmem_pixels[0]);
      a840_genome[7] = log2_bucket(pass->gmem_pixels[1]);
      a840_genome[8] = cmd->state.per_layer_render_area ? 1 : 0;
   }}

   auto get_hash = [&](uint32_t *data, size_t size) {{
      uint32_t *ptr = data;
"""

ANCHOR_HASH = """      *ptr++ = framebuffer->layers;

      for (unsigned i = 0; i < pass->attachment_count; i++) {
"""

REPLACEMENT_HASH = """      *ptr++ = framebuffer->layers;

      if (use_a840_workload_genome) {
         for (uint32_t value : a840_genome)
            *ptr++ = value;
      }

      for (unsigned i = 0; i < pass->attachment_count; i++) {
"""

ANCHOR_COUNT = """   size_t data_count = 3 + (pass->attachment_count * sizeof(packed_att_properties) / sizeof(uint32_t));
   constexpr size_t STACK_MAX_DATA_COUNT =
      3 + (5 * (sizeof(packed_att_properties) / sizeof(uint32_t))); /* in u32 units, up to 5 attachments. */
"""

REPLACEMENT_COUNT = """   constexpr size_t A840_GENOME_WORDS = 9;
   size_t data_count = 3 + (use_a840_workload_genome ? A840_GENOME_WORDS : 0) +
                       (pass->attachment_count * sizeof(packed_att_properties) / sizeof(uint32_t));
   constexpr size_t STACK_MAX_DATA_COUNT =
      3 + A840_GENOME_WORDS +
      (5 * (sizeof(packed_att_properties) / sizeof(uint32_t))); /* up to 5 attachments plus A840 genome. */
"""


def patch_source(source: str) -> str:
    count = source.count(MARKER)
    if count:
        if count != 1:
            raise RuntimeError(f"marker occurs {count} times")
        required = (
            'os_get_option("TU_A840_WORKLOAD_GENOME")',
            "cmd->device->physical_device->dev_id.chip_id == 0xffff44050A31",
            "pass->sysmem_bandwidth_per_pixel",
            "pass->gmem_bandwidth_per_pixel",
            "pass->gmem_pixels[0]",
            "pass->gmem_pixels[1]",
            "a840_genome[8] = cmd->state.per_layer_render_area ? 1 : 0;",
            "A840_GENOME_WORDS = 9",
        )
        missing = [token for token in required if token not in source]
        if missing:
            raise RuntimeError("existing workload-genome patch is incomplete: " + ", ".join(missing))
        return source

    for anchor, replacement, label in (
        (ANCHOR_CONFIG, REPLACEMENT_CONFIG, "autotune hash prelude"),
        (ANCHOR_HASH, REPLACEMENT_HASH, "autotune hash payload"),
        (ANCHOR_COUNT, REPLACEMENT_COUNT, "autotune hash sizing"),
    ):
        if source.count(anchor) != 1:
            raise RuntimeError(f"expected exactly one pinned {label} anchor; found {source.count(anchor)}")
        source = source.replace(anchor, replacement, 1)

    if source.count(MARKER) != 1:
        raise RuntimeError("post-patch marker is not unique")
    # The genome payload and allocation must stay in lock-step.
    if source.count("A840_GENOME_WORDS = 9") != 1 or source.count("for (uint32_t value : a840_genome)") != 1:
        raise RuntimeError("post-patch workload genome payload is missing or has mismatched size")
    return source


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Install A840 contextual RP workload genome")
    parser.add_argument("--mesa-dir", required=True, type=Path)
    args = parser.parse_args(argv)
    path = args.mesa_dir / RELATIVE_PATH
    try:
        original = path.read_text(encoding="utf-8")
        updated = patch_source(original)
        if updated != original:
            path.write_text(updated, encoding="utf-8")
            print(f"[A840-FORGE] installed {MARKER}")
        else:
            print(f"[A840-FORGE] verified {MARKER}")
    except (OSError, RuntimeError) as exc:
        print(f"[A840-FORGE][ERROR] {exc}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
