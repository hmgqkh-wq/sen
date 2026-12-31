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

SAMPLE = """\\
bool
ir3_optimize_loop(struct ir3_compiler *compiler,
                  struct ir3_optimize_options *options, nir_shader *s)
{
   MESA_TRACE_FUNC();

   bool progress;
   bool did_progress = false;
   do {
      progress = false;
      progress |= OPT(s, nir_opt_loop_unroll);
      did_progress |= progress;
   } while (progress);

   OPT(s, nir_lower_var_copies);
   return did_progress;
}
"""


class A840AggressiveUnrollTests(unittest.TestCase):
    def test_budget_is_scoped_to_compute_stage_and_exact_a840(self):
        result = MODULE.transform_source(SAMPLE)
        self.assertIn("s->info.stage == MESA_SHADER_COMPUTE", result)
        self.assertIn("compiler->dev_id->chip_id == 0xffff44050A31", result)
        self.assertIn("a840_compute_options.max_unroll_iterations_aggressive = 128;", result)
        self.assertIn("s->options = &a840_compute_options;", result)
        self.assertIn("s->options = a840_original_options;", result)

    def test_does_not_mutate_shared_compiler_options(self):
        result = MODULE.transform_source(SAMPLE)
        self.assertNotIn("compiler->nir_options.max_unroll_iterations_aggressive = 128;", result)
        self.assertIn("const nir_shader_compiler_options *a840_original_options = s->options;", result)

    def test_restores_shader_options_before_return(self):
        result = MODULE.transform_source(SAMPLE)
        self.assertIn(
            "OPT(s, nir_lower_var_copies);\n   s->options = a840_original_options;\n   return did_progress;",
            result,
        )

    def test_idempotent(self):
        once = MODULE.transform_source(SAMPLE)
        self.assertEqual(MODULE.transform_source(once), once)

    def test_fails_closed_on_missing_or_ambiguous_anchors(self):
        with self.assertRaises(MODULE.ApplyError):
            MODULE.transform_source(SAMPLE.replace(MODULE.EXIT_ANCHOR, "/* moved */", 1))
        with self.assertRaises(MODULE.ApplyError):
            MODULE.transform_source(SAMPLE + SAMPLE)

    def test_rejects_old_unsafe_global_override(self):
        broken = SAMPLE.replace(
            "   OPT(s, nir_lower_var_copies);",
            "   compiler->nir_options.max_unroll_iterations_aggressive = 128;\n"
            "   OPT(s, nir_lower_var_copies);",
            1,
        )
        with self.assertRaises(MODULE.ApplyError):
            MODULE.transform_source(broken)


if __name__ == "__main__":
    unittest.main()
