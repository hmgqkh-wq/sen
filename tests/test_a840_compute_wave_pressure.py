from __future__ import annotations

import importlib.util
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "performance/a840-forge/apply_a840_compute_wave_pressure.py"
SPEC = importlib.util.spec_from_file_location("a840_compute_wave_pressure", SCRIPT)
MODULE = importlib.util.module_from_spec(SPEC)
assert SPEC and SPEC.loader
SPEC.loader.exec_module(MODULE)

SAMPLE = """\
static unsigned
calc_target_full_pressure(struct ir3_shader_variant *v, unsigned pressure,
                          unsigned limit)
{
   unsigned reg_independent_max_waves =
      ir3_get_reg_independent_max_waves(v, double_threadsize);
   unsigned reg_dependent_max_waves = ir3_get_reg_dependent_max_waves(
      v->compiler, v->type, reg_count, double_threadsize);
   unsigned target_waves =
      MIN2(reg_independent_max_waves, reg_dependent_max_waves);
   return target_waves;
}
"""


class A840ComputeWavePressureTests(unittest.TestCase):
    def test_installs_exact_a840_compute_guard(self):
        result = MODULE.transform_source(SAMPLE)
        self.assertIn("v->type == MESA_SHADER_COMPUTE", result)
        self.assertIn("v->compiler->dev_id->chip_id == 0xffff44050A31", result)
        self.assertIn("reg_independent_max_waves == v->compiler->info->max_waves", result)

    def test_doubles_only_the_register_allocation_target(self):
        result = MODULE.transform_source(SAMPLE)
        self.assertEqual(result.count("reg_independent_max_waves *= 2;"), 1)
        self.assertIn("v->compiler->info->max_waves", result)
        self.assertIn("unsigned reg_dependent_max_waves = ir3_get_reg_dependent_max_waves(", result)
        self.assertIn("MIN2(reg_independent_max_waves, reg_dependent_max_waves)", result)

    def test_does_not_change_workgroup_limit_or_kernel_shader_type(self):
        result = MODULE.transform_source(SAMPLE)
        self.assertFalse(any(line.lstrip().startswith("unsigned max_waves =") for line in result.splitlines()))
        self.assertNotIn("MESA_SHADER_KERNEL", result)
        self.assertEqual(result.count("v->type == MESA_SHADER_COMPUTE"), 1)

    def test_is_idempotent(self):
        once = MODULE.transform_source(SAMPLE)
        self.assertEqual(MODULE.transform_source(once), once)

    def test_rejects_missing_or_ambiguous_anchor(self):
        with self.assertRaises(MODULE.ApplyError):
            MODULE.transform_source(SAMPLE.replace(MODULE.ANCHOR, "/* changed */", 1))
        with self.assertRaises(MODULE.ApplyError):
            MODULE.transform_source(SAMPLE + SAMPLE)

    def test_rejects_partial_existing_patch(self):
        partial = SAMPLE.replace(MODULE.ANCHOR, MODULE.REPLACEMENT, 1)
        partial = partial.replace("v->compiler->dev_id->chip_id == 0xffff44050A31", "v->compiler->gen >= 8")
        with self.assertRaises(MODULE.ApplyError):
            MODULE.transform_source(partial)


if __name__ == "__main__":
    unittest.main()
