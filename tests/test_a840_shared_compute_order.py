from __future__ import annotations

import importlib.util
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "performance/a840-forge/apply_a840_shared_compute_order.py"
SPEC = importlib.util.spec_from_file_location("a840_shared_compute_order", SCRIPT)
MODULE = importlib.util.module_from_spec(SPEC)
assert SPEC and SPEC.loader
SPEC.loader.exec_module(MODULE)

SAMPLE = """\
void ir3_nir_post_finalize(struct ir3_shader *shader)
{
   struct nir_shader *s = shader->nir;
   if (mesa_shader_stage_is_compute(s->info.stage)) {
      bool progress = false;
      NIR_PASS(progress, s, ir3_nir_lower_subgroup_id_cs, shader);

      if (s->info.derivative_group == DERIVATIVE_GROUP_LINEAR)
         shader->cs.force_linear_dispatch = true;

      if (progress)
         NIR_PASS(_, s, nir_lower_compute_system_values, NULL);
   }
}
"""


class A840SharedComputeOrderTests(unittest.TestCase):
    def test_exact_a840_shared_memory_guard_is_installed(self):
        result = MODULE.transform_source(SAMPLE)
        self.assertIn("shader->compiler->dev_id->chip_id == 0xffff44050A31", result)
        self.assertIn("s->info.shared_size", result)
        self.assertIn("s->info.derivative_group != DERIVATIVE_GROUP_QUADS", result)

    def test_linear_derivative_group_path_is_preserved(self):
        result = MODULE.transform_source(SAMPLE)
        self.assertIn("s->info.derivative_group == DERIVATIVE_GROUP_LINEAR", result)
        self.assertEqual(result.count("shader->cs.force_linear_dispatch = true;"), 1)

    def test_only_shared_non_quad_compute_is_eligible(self):
        result = MODULE.transform_source(SAMPLE)
        self.assertIn("s->info.shared_size &&", result)
        self.assertIn("s->info.derivative_group != DERIVATIVE_GROUP_QUADS", result)
        self.assertEqual(result.count("0xffff44050A31"), 1)

    def test_idempotent(self):
        once = MODULE.transform_source(SAMPLE)
        self.assertEqual(MODULE.transform_source(once), once)

    def test_missing_or_ambiguous_anchor_fails_closed(self):
        with self.assertRaises(MODULE.ApplyError):
            MODULE.transform_source(SAMPLE.replace(MODULE.ANCHOR, "/* changed */", 1))
        with self.assertRaises(MODULE.ApplyError):
            MODULE.transform_source(SAMPLE + SAMPLE)


if __name__ == "__main__":
    unittest.main()
