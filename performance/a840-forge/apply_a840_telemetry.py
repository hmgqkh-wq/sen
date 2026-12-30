#!/usr/bin/env python3
"""Install opt-in, per-render-pass GPU telemetry for the exact Adreno 840.

Telemetry reuses Turnip's existing always-on GPU timestamp instrumentation
inside autotune. It emits one workload descriptor per render-pass fingerprint,
then one compact sample on first observation and every 32 completed samples.
It does not add GPU commands, waits, queries, or per-frame CPU polling.
"""
from __future__ import annotations

import argparse
from pathlib import Path
import sys

RELATIVE_PATH = Path("src/freedreno/vulkan/tu_autotune.cc")
MARKER = "A840 FORGE: low-overhead render-pass telemetry v2 (dual sink)"

HELPER_ANCHOR = "/** Configuration **/"
INCLUDE_ANCHOR = "#include <atomic>\n"
INCLUDE_REPLACEMENT = "#include <atomic>\n#include <cstdarg>\n#include <cstdio>\n"
HELPER = '''/* A840 FORGE: low-overhead render-pass telemetry v2 (dual sink)
 * Opt-in only. Reuses existing Turnip GPU timestamps and mirrors records to stderr.
 */
static void
a840_telemetry_log(const char *format, ...)
{
   char message[768];
   va_list args;
   va_start(args, format);
   const int result = vsnprintf(message, sizeof(message), format, args);
   va_end(args);
   if (result < 0)
      return;

   message[sizeof(message) - 1] = 0;
   mesa_logi("%s", message);
   fprintf(stderr, "%s\\n", message);
   fflush(stderr);
}

static bool
a840_telemetry_is_enabled(const struct tu_device *device)
{
   static const bool requested = []() {
      const char *value = os_get_option("TU_A840_TELEMETRY");
      return value && std::string_view(value) == "1";
   }();

   const bool enabled = requested && device && device->physical_device &&
                        device->physical_device->dev_id.chip_id == 0xffff44050A31;
   if (enabled) {
      static std::atomic<bool> active_logged { false };
      bool expected = false;
      if (active_logged.compare_exchange_strong(expected, true, std::memory_order_relaxed)) {
         const char *genome = os_get_option("TU_A840_WORKLOAD_GENOME");
         const char *algo = os_get_option("TU_AUTOTUNE_ALGO");
         const char *flags = os_get_option("TU_AUTOTUNE_FLAGS");
         a840_telemetry_log("[A840-FORGE][ACTIVE] chip_id=0xffff44050A31 telemetry=1 workload_genome=%s autotune_algo=%s autotune_flags=%s sink=mesa+stderr",
                            genome ? genome : "unset", algo ? algo : "unset", flags ? flags : "unset");
      }
   }
   return enabled;
}

'''

FIELD_ANCHOR = '   uint64_t hash; /* The hash of the renderpass, just for debug output. */\n'
FIELD_REPLACEMENT = FIELD_ANCHOR + '''   std::atomic<bool> a840_telemetry_header_emitted { false };
   std::atomic<uint32_t> a840_telemetry_sample_count { 0 };
'''

HEADER_ANCHOR = '   rp_history &history = *history_handle;\n'
HEADER_REPLACEMENT = HEADER_ANCHOR + '''   if (a840_telemetry_is_enabled(cmd_buffer->device)) {
      bool expected = false;
      if (history.a840_telemetry_header_emitted.compare_exchange_strong(
             expected, true, std::memory_order_relaxed)) {
         const VkExtent2D &extent = cmd_state->render_areas[0].extent;
         a840_telemetry_log("[A840-FORGE][RP] hash=%016" PRIx64
                   " area=%ux%u fb=%ux%u attachments=%u subpasses=%u views=%u draws=%u"
                   " gmem_pixels=%u/%u gmem_bpp=%u sysmem_bpp=%u",
                   history.hash, extent.width, extent.height, framebuffer->width, framebuffer->height,
                   pass->attachment_count, pass->subpass_count, pass->num_views, rp_state->drawcall_count,
                   pass->gmem_pixels[0], pass->gmem_pixels[1], pass->gmem_bandwidth_per_pixel,
                   pass->sysmem_bandwidth_per_pixel);
      }
   }
'''

PROCESS_OLD = '''      if (entry_config.test(metric_flag::TS)) {
         if (entry.sysmem) {
            uint64_t rp_duration = entry.get_rp_duration();

            sysmem_rp_average.add(rp_duration);
         } else {
            gmem_rp_average.add(entry.get_rp_duration());

            if (entry_config.test(metric_flag::TS_TILE) && at_config.test(mod_flag::PREEMPT_OPTIMIZE))
               preempt_optimize.update_gmem(*this, entry.get_max_tile_duration());
         }

         if (at_config.is_enabled(algorithm::PROFILED) || at_config.is_enabled(algorithm::PROFILED_IMM)) {
            profiled.update(*this, at_config.is_enabled(algorithm::PROFILED_IMM));
         }
      }
'''

PROCESS_NEW = '''      if (entry_config.test(metric_flag::TS)) {
         const uint64_t rp_duration = entry.get_rp_duration();
         if (entry.sysmem) {
            sysmem_rp_average.add(rp_duration);
         } else {
            gmem_rp_average.add(rp_duration);

            if (entry_config.test(metric_flag::TS_TILE) && at_config.test(mod_flag::PREEMPT_OPTIMIZE))
               preempt_optimize.update_gmem(*this, entry.get_max_tile_duration());
         }

         if (at_config.is_enabled(algorithm::PROFILED) || at_config.is_enabled(algorithm::PROFILED_IMM)) {
            profiled.update(*this, at_config.is_enabled(algorithm::PROFILED_IMM));
         }

         if (a840_telemetry_is_enabled(at.device)) {
            const uint32_t sample = a840_telemetry_sample_count.fetch_add(1, std::memory_order_relaxed) + 1;
            if (sample == 1 || (sample % 32) == 0) {
               a840_telemetry_log("[A840-FORGE][RPSTAT] hash=%016" PRIx64
                         " sample=%u mode=%s gpu_rp_us=%" PRIu64
                         " draws=%u tiles=%u gmem_avg_us=%" PRIu64 " gmem_samples=%zu"
                         " sysmem_avg_us=%" PRIu64 " sysmem_samples=%zu",
                         hash, sample, render_mode_str(entry.sysmem ? tu_autotune::render_mode::SYSMEM
                                                                   : tu_autotune::render_mode::GMEM),
                         ticks_to_us(rp_duration), entry.draw_count, entry.tile_count,
                         ticks_to_us(gmem_rp_average.get()), gmem_rp_average.count,
                         ticks_to_us(sysmem_rp_average.get()), sysmem_rp_average.count);
            }
         }
      }
'''


def patch_source(source: str) -> str:
    """Install the telemetry patch exactly once; reject partial installations."""
    if MARKER in source:
        required = (
            'os_get_option("TU_A840_TELEMETRY")',
            "device->physical_device->dev_id.chip_id == 0xffff44050A31",
            "a840_telemetry_header_emitted",
            "a840_telemetry_sample_count",
            "[A840-FORGE][RP]",
            "[A840-FORGE][RPSTAT]",
            "[A840-FORGE][ACTIVE]",
            "a840_telemetry_log",
            'fprintf(stderr, "%s\\n", message)',
            "#include <cstdarg>",
            "#include <cstdio>",
            "sample % 32",
            "entry.get_rp_duration()",
        )
        missing = [item for item in required if item not in source]
        if source.count(MARKER) != 1 or missing:
            raise RuntimeError("existing A840 telemetry patch is incomplete: " + ", ".join(missing))
        return source

    # Do not silently layer over an incomplete or hand-edited version.
    partial_tokens = (
        "a840_telemetry_header_emitted",
        "a840_telemetry_sample_count",
        "[A840-FORGE][RPSTAT]",
        'os_get_option("TU_A840_TELEMETRY")',
        "a840_telemetry_log",
    )
    if any(token in source for token in partial_tokens):
        raise RuntimeError("partial A840 telemetry code exists without its unique marker")

    for anchor, replacement, label in (
        (INCLUDE_ANCHOR, INCLUDE_REPLACEMENT, "stderr telemetry headers"),
        (HELPER_ANCHOR, HELPER + HELPER_ANCHOR, "runtime A840 guard"),
        (FIELD_ANCHOR, FIELD_REPLACEMENT, "render-pass telemetry state"),
        (HEADER_ANCHOR, HEADER_REPLACEMENT, "render-pass descriptor log"),
        (PROCESS_OLD, PROCESS_NEW, "completed GPU timestamp log"),
    ):
        if source.count(anchor) != 1:
            raise RuntimeError(f"expected exactly one pinned {label} anchor; found {source.count(anchor)}")
        source = source.replace(anchor, replacement, 1)

    required = (
        MARKER,
        'os_get_option("TU_A840_TELEMETRY")',
        "device->physical_device->dev_id.chip_id == 0xffff44050A31",
        "a840_telemetry_header_emitted",
        "a840_telemetry_sample_count",
        "[A840-FORGE][RP]",
        "[A840-FORGE][RPSTAT]",
        "[A840-FORGE][ACTIVE]",
        "a840_telemetry_log",
        'fprintf(stderr, "%s\\n", message)',
        "#include <cstdarg>",
        "#include <cstdio>",
        "sample % 32",
        "entry.get_rp_duration()",
    )
    missing = [item for item in required if item not in source]
    if missing:
        raise RuntimeError("post-patch validation failed: " + ", ".join(missing))
    if source.count(MARKER) != 1:
        raise RuntimeError("telemetry marker is not unique")
    return source


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Install A840 low-overhead render-pass telemetry")
    parser.add_argument("--mesa-dir", required=True, type=Path)
    args = parser.parse_args(argv)
    path = args.mesa_dir / RELATIVE_PATH
    try:
        original = path.read_text(encoding="utf-8")
        updated = patch_source(original)
        changed = updated != original
        if changed:
            path.write_text(updated, encoding="utf-8")
        print("[A840-FORGE] A840 render-pass telemetry " + ("installed" if changed else "already installed"))
    except (OSError, RuntimeError) as exc:
        print(f"[A840-FORGE][ERROR] {exc}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
