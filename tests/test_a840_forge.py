from __future__ import annotations

import importlib.util
import json
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FORGE_PATH = ROOT / "performance/a840-forge/forge.py"
spec = importlib.util.spec_from_file_location("a840_forge", FORGE_PATH)
forge = importlib.util.module_from_spec(spec)
assert spec and spec.loader
spec.loader.exec_module(forge)


class A840ForgeTests(unittest.TestCase):
    def test_trace_is_a840_only(self):
        trace = json.loads((ROOT / "examples/a840-forge-trace.sample.json").read_text())
        trace["gpu"]["chip_id"] = "0xffff44050a30"
        with self.assertRaises(forge.ForgeError):
            forge.build_workload_genome(trace)

    def test_genome_summarizes_measured_pass_timings_and_flags_candidates(self):
        trace = json.loads((ROOT / "examples/a840-forge-trace.sample.json").read_text())
        result = forge.build_workload_genome(trace)
        self.assertEqual(result["target"]["chip_id"], forge.A840_CHIP_ID_TEXT)
        self.assertEqual(result["capture_summary"]["frame_count"], 2)
        self.assertEqual(result["capture_summary"]["render_pass_observations"], 4)
        self.assertEqual(result["render_passes_by_total_time"][0]["id"], "main-scene")
        self.assertIn(
            "register_pressure_investigation",
            result["shader_genome"]["a8400002"]["investigation_flags"],
        )
        self.assertIn("heuristic_candidate_not_a_measured_bottleneck", result["shader_genome"]["a8400001"]["interpretation"])

    def test_genome_rejects_bad_divergence_counts(self):
        trace = json.loads((ROOT / "examples/a840-forge-trace.sample.json").read_text())
        trace["shaders"][0]["metrics"]["divergent_branches"] = 9
        with self.assertRaises(forge.ForgeError):
            forge.build_workload_genome(trace)

    def test_concurrent_binning_rewrite_is_exact_and_idempotent(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            source_dir = root / "src/freedreno/vulkan"
            source_dir.mkdir(parents=True)
            source = source_dir / "tu_device.cc"
            source.write_text(
                "void tu_CreateDevice() {\n"
                "   /* HACK: disable concurrent binning for now */\n"
                "   tu_env.debug |= TU_DEBUG_NO_CONCURRENT_BINNING;\n"
                "}\n"
            )
            self.assertTrue(forge.apply_concurrent_binning_guard(root))
            updated = source.read_text()
            self.assertIn("const bool a840_concurrent_binning_allowed", updated)
            self.assertIn("if (!a840_concurrent_binning_allowed)", updated)
            self.assertIn("   {\n      const char *a840_concurrent_binning_override", updated)
            self.assertFalse(forge.apply_concurrent_binning_guard(root))

    def test_concurrent_binning_rewrite_refuses_ambiguous_source(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            source_dir = root / "src/freedreno/vulkan"
            source_dir.mkdir(parents=True)
            (source_dir / "tu_device.cc").write_text(
                "tu_env.debug |= TU_DEBUG_NO_CONCURRENT_BINNING;\n"
                "tu_env.debug |= TU_DEBUG_NO_CONCURRENT_BINNING;\n"
            )
            with self.assertRaises(forge.ForgeError):
                forge.apply_concurrent_binning_guard(root)

    def test_device_block_extractor_requires_exactly_one_a840_id(self):
        with self.assertRaises(forge.ForgeError):
            forge._extract_a840_device_block("add_gpus([GPUId(chip_id=0xffff44050A30)])\n    ))")

    def test_build_hook_runs_forge_only_inside_a840_safe_pipeline(self):
        hook = (ROOT / "patches/common/apply_common.sh").read_text()
        self.assertIn('if [[ "${A840V2_SAFE_PIPELINE:-0}" == "1" ]]; then', hook)
        self.assertIn('if [[ "$A840_VARIANT" == "gen8-universal-plus" ]]; then', hook)
        self.assertIn('fix-concurrent-binning --mesa-dir', hook)
        self.assertIn('--output \"$AUDIT_DIR/a840-forge-audit.json\"', hook)
        self.assertIn('apply_common_legacy.sh', hook)

    def test_audit_blocks_unconditional_override_then_passes_after_exact_fix(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            devices_path = root / "src/freedreno/common/freedreno_devices.py"
            tu_device_path = root / "src/freedreno/vulkan/tu_device.cc"
            devices_path.parent.mkdir(parents=True)
            tu_device_path.parent.mkdir(parents=True)
            devices_path.write_text(
                "a8xx_base = GPUProps(\n"
                "    supports_double_threadsize = False,\n"
                ")\n"
                "a8xx_base_raw_magic_regs = None\n"
                "add_gpus([\n"
                '    GPUId(chip_id=0xffff44050A31, name="Adreno (TM) 840"),\n'
                "    gmem_size = 18 * 1024 * 1024,\n"
                "    num_ccu = 6,\n"
                "    num_slices = 3,\n"
                "    cs_shared_mem_size = 32 * 1024,\n"
                "    max_waves = 32,\n"
                "    max_wg_waves = 16,\n"
                "    supports_double_threadsize = False,\n"
                "\n    ))\n"
            )
            tu_device_path.write_text(
                'const char *a840_concurrent_binning = os_get_option("TU_A840_CONCURRENT_BINNING");\n'
                "if (device->dev_id.chip_id == 0xffff44050A31 && is_kgsl(instance) &&\n"
                '    a840_concurrent_binning && strcmp(a840_concurrent_binning, "1") == 0)\n'
                "   instance->drirc.perf.allow_concurrent_binning = true;\n"
                "   /* HACK: disable concurrent binning for now */\n"
                "   tu_env.debug |= TU_DEBUG_NO_CONCURRENT_BINNING;\n"
            )
            first = forge.audit_mesa_tree(root)
            self.assertEqual(first["status"], "blocked")
            self.assertTrue(any(f["code"] == "A840_CONCURRENT_BINNING_UNCONDITIONAL_OVERRIDE" for f in first["findings"]))
            self.assertTrue(forge.apply_concurrent_binning_guard(root))
            second = forge.audit_mesa_tree(root)
            self.assertEqual(second["status"], "pass")
            self.assertFalse(forge.apply_concurrent_binning_guard(root))


if __name__ == "__main__":
    unittest.main()
