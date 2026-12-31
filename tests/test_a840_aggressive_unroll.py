from __future__ import annotations
import importlib.util
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "performance/a840-forge/apply_a840_aggressive_unroll.py"
SPEC = importlib.util.spec_from_file_location("a840_aggressive_unroll", SCRIPT)
MODULE = importlib.util.module_from_spec(SPEC)
assert SPEC and SPEC.loader
SPEC.loader.exec_module(MODULE)

SAMPLE = """\
struct ir3_compiler *ir3_compiler_create(struct fd_device *dev, const struct fd_dev_id *dev_id)
{
   compiler->dev_id = dev_id;
   compiler->nir_options = ir3_base_options;
   compiler->nir_options.lower_fquantize2f16 = compiler->gen >= 8;
   return compiler;
}
"""

class A840AggressiveUnrollTests(unittest.TestCase):
    def test_sets_128_only_for_exact_a840(self):
        result = MODULE.transform_source(SAMPLE)
        self.assertIn("if (dev_id->chip_id == 0xffff44050A31)", result)
        self.assertIn("compiler->nir_options.max_unroll_iterations_aggressive = 128;", result)

    def test_does_not_change_normal_unroll_budget(self):
        result = MODULE.transform_source(SAMPLE)
        self.assertNotIn("compiler->nir_options.max_unroll_iterations = 128;", result)
        self.assertNotIn("\\n   .max_unroll_iterations_aggressive = 128,", result)

    def test_idempotent(self):
        once = MODULE.transform_source(SAMPLE)
        self.assertEqual(MODULE.transform_source(once), once)

    def test_fails_closed_on_missing_or_ambiguous_anchor(self):
        with self.assertRaises(MODULE.ApplyError):
            MODULE.transform_source(SAMPLE.replace(MODULE.ANCHOR, "/* moved */", 1))
        with self.assertRaises(MODULE.ApplyError):
            MODULE.transform_source(SAMPLE + SAMPLE)

    def test_rejects_partial_or_wrong_device_override(self):
        broken = SAMPLE.replace(MODULE.ANCHOR, MODULE.REPLACEMENT, 1).replace(
            "dev_id->chip_id == 0xffff44050A31", "compiler->gen >= 8")
        with self.assertRaises(MODULE.ApplyError):
            MODULE.transform_source(broken)

if __name__ == "__main__":
    unittest.main()
