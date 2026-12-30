from __future__ import annotations

import importlib.util
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
INSTALL_PATH = ROOT / "performance/a840-forge/apply_a840_telemetry.py"
ANALYZE_PATH = ROOT / "performance/a840-forge/analyze_a840_telemetry.py"


def load_module(name: str, path: Path):
    spec = importlib.util.spec_from_file_location(name, path)
    assert spec and spec.loader
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


INSTALL = load_module("apply_a840_telemetry", INSTALL_PATH)
ANALYZE = load_module("analyze_a840_telemetry", ANALYZE_PATH)

SOURCE_FIXTURE = '''
#include <atomic>
#include <string_view>
#include <cstdint>
/** Configuration **/
   uint64_t hash; /* The hash of the renderpass, just for debug output. */
   rp_history &history = *history_handle;
      if (entry_config.test(metric_flag::TS)) {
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


class A840TelemetryInstallTests(unittest.TestCase):
    def test_patch_installs_exact_device_guard_and_is_idempotent(self):
        patched = INSTALL.patch_source(SOURCE_FIXTURE)
        self.assertIn('os_get_option("TU_A840_TELEMETRY")', patched)
        self.assertIn("device->physical_device->dev_id.chip_id == 0xffff44050A31", patched)
        self.assertIn("[A840-FORGE][RP]", patched)
        self.assertIn("[A840-FORGE][RPSTAT]", patched)
        self.assertIn("[A840-FORGE][ACTIVE]", patched)
        self.assertIn("a840_telemetry_log", patched)
        self.assertIn('fprintf(stderr, "%s\\n", message)', patched)
        self.assertIn("#include <cstdarg>", patched)
        self.assertIn("#include <cstdio>", patched)
        self.assertIn("sample % 32", patched)
        self.assertEqual(INSTALL.patch_source(patched), patched)

    def test_patch_rejects_missing_or_ambiguous_upstream_anchors(self):
        with self.assertRaises(RuntimeError):
            INSTALL.patch_source("void unrelated() {}")
        with self.assertRaises(RuntimeError):
            INSTALL.patch_source(SOURCE_FIXTURE + SOURCE_FIXTURE)

    def test_patch_rejects_partial_installation(self):
        partial = SOURCE_FIXTURE + '\n// a840_telemetry_sample_count\n'
        with self.assertRaises(RuntimeError):
            INSTALL.patch_source(partial)

    def test_common_pipeline_calls_telemetry_installer(self):
        common = (ROOT / "patches/common/apply_common.sh").read_text(encoding="utf-8")
        self.assertIn("apply_a840_telemetry.py", common)


class A840TelemetryAnalyzerTests(unittest.TestCase):
    def test_parses_and_aggregates_renderpass_records(self):
        log = '''
I/Mesa: [A840-FORGE][RP] hash=00000000000000ab area=1920x1080 fb=1920x1080 attachments=3 subpasses=1 views=1 draws=42 gmem_pixels=200000/180000 gmem_bpp=16 sysmem_bpp=8
I/Mesa: [A840-FORGE][RPSTAT] hash=00000000000000ab sample=1 mode=GMEM gpu_rp_us=100 draws=42 tiles=12 gmem_avg_us=100 gmem_samples=1 sysmem_avg_us=0 sysmem_samples=0
I/Mesa: [A840-FORGE][RPSTAT] hash=00000000000000ab sample=32 mode=SYSMEM gpu_rp_us=120 draws=44 tiles=0 gmem_avg_us=100 gmem_samples=17 sysmem_avg_us=120 sysmem_samples=15
'''
        report = ANALYZE.parse_log(log)
        self.assertEqual(report["render_pass_fingerprints"], 1)
        self.assertEqual(report["gpu_timestamp_records"], 2)
        item = report["passes"][0]
        self.assertEqual(item["descriptor"]["render_area"], [1920, 1080])
        self.assertEqual(item["mode_summary"]["GMEM"]["gpu_rp_us"]["median"], 100)
        self.assertEqual(item["mode_summary"]["SYSMEM"]["gpu_rp_us"]["median"], 120)

    def test_duplicate_dual_sink_records_are_counted_once(self):
        line = "I/Mesa: [A840-FORGE][RPSTAT] hash=00000000000000ab sample=1 mode=GMEM gpu_rp_us=100 draws=42 tiles=12 gmem_avg_us=100 gmem_samples=1 sysmem_avg_us=0 sysmem_samples=0"
        report = ANALYZE.parse_log(line + "\n" + line + "\n")
        self.assertEqual(report["gpu_timestamp_records"], 1)
        self.assertEqual(report["passes"][0]["mode_summary"]["GMEM"]["records"], 1)

    def test_empty_log_is_valid(self):
        report = ANALYZE.parse_log("ordinary log without telemetry\n")
        self.assertEqual(report["render_pass_fingerprints"], 0)
        self.assertEqual(report["gpu_timestamp_records"], 0)


if __name__ == "__main__":
    unittest.main(verbosity=2)
