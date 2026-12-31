from __future__ import annotations
import importlib.util
import unittest
from pathlib import Path
ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "performance/a840-forge/apply_a840_loop_strength_reduce.py"
SPEC = importlib.util.spec_from_file_location("a840_loop_strength_reduce", SCRIPT)
MODULE = importlib.util.module_from_spec(SPEC)
assert SPEC and SPEC.loader
SPEC.loader.exec_module(MODULE)

MESON = "files_libnir = files(\n  'nir_opt_loop.c',\n  'nir_opt_loop_unroll.c',\n)"
HEADER = "bool nir_opt_loop(nir_shader *shader);\nbool nir_opt_loop_unroll(nir_shader *shader);\n"
TEST_MESON = """\\
          'tests/opt_loop_tests.cpp',
          'tests/opt_peephole_select.cpp',
"""
IR3 = """\
      if (OPT(s, nir_opt_loop)) {
         progress |= true;
         OPT(s, nir_opt_copy_prop);
         OPT(s, nir_opt_dce);
      }
      progress |= OPT(s, nir_opt_if, nir_opt_if_optimize_phi_true_false);
      progress |= OPT(s, nir_opt_loop_unroll);
"""

class A840LoopStrengthReduceTests(unittest.TestCase):
    def test_registers_nir_source_and_public_declaration(self):
        self.assertEqual(MODULE.transform_meson(MESON).count(MODULE.MESON_MARKER), 1)
        self.assertEqual(MODULE.transform_header(HEADER).count(MODULE.HEADER_MARKER), 1)

    def test_generated_mesa_files_are_not_required_before_install(self):
        self.assertNotIn("nir_pass", MODULE.REQUIRED_INPUT_KEYS)
        self.assertNotIn("nir_test_source", MODULE.REQUIRED_INPUT_KEYS)
        self.assertIn("forge", MODULE.REQUIRED_INPUT_KEYS)
        self.assertIn("forge_test", MODULE.REQUIRED_INPUT_KEYS)

    def test_registers_semantic_nir_test(self):
        result = MODULE.transform_test_meson(TEST_MESON)
        self.assertIn(MODULE.TEST_MESON_MARKER, result)
        self.assertEqual(result.count(MODULE.TEST_MESON_MARKER), 1)
        self.assertIn(MODULE.TEST_MESON_MARKER + "\n", result)
        self.assertEqual(MODULE.transform_test_meson(result), result)

    def test_hooks_before_runtime_loop_unroll_for_exact_a840_compute(self):
        result = MODULE.transform_ir3(IR3)
        self.assertIn("s->info.stage == MESA_SHADER_COMPUTE", result)
        self.assertIn("compiler->dev_id->chip_id == 0xffff44050A31", result)
        self.assertLess(result.index("nir_opt_loop_strength_reduce"), result.index("nir_opt_loop_unroll"))

    def test_other_gpus_and_graphics_stages_keep_upstream_path(self):
        result = MODULE.transform_ir3(IR3)
        self.assertEqual(result.count("compiler->dev_id->chip_id == 0xffff44050A31"), 1)
        self.assertEqual(result.count("s->info.stage == MESA_SHADER_COMPUTE"), 1)
        self.assertEqual(result.count("nir_opt_loop_unroll"), 1)

    def test_all_transforms_are_idempotent(self):
        self.assertEqual(MODULE.transform_meson(MODULE.transform_meson(MESON)), MODULE.transform_meson(MESON))
        self.assertEqual(MODULE.transform_header(MODULE.transform_header(HEADER)), MODULE.transform_header(HEADER))
        self.assertEqual(MODULE.transform_ir3(MODULE.transform_ir3(IR3)), MODULE.transform_ir3(IR3))

    def test_missing_or_ambiguous_anchors_fail_closed(self):
        with self.assertRaises(MODULE.ApplyError):
            MODULE.transform_meson(MESON.replace(MODULE.MESON_ANCHOR, "/* moved */", 1))
        with self.assertRaises(MODULE.ApplyError):
            MODULE.transform_header(HEADER.replace(MODULE.HEADER_ANCHOR, "/* moved */", 1))
        with self.assertRaises(MODULE.ApplyError):
            MODULE.transform_ir3(IR3 + IR3)

if __name__ == "__main__":
    unittest.main()
