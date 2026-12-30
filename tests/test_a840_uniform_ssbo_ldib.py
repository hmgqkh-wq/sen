from __future__ import annotations

import importlib.util
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "performance/a840-forge/apply_a840_uniform_ssbo_ldib.py"
SPEC = importlib.util.spec_from_file_location("a840_uniform_ssbo_ldib", SCRIPT)
MODULE = importlib.util.module_from_spec(SPEC)
assert SPEC and SPEC.loader
SPEC.loader.exec_module(MODULE)


SSBO_SAMPLE = """\
static void
emit_intrinsic_load_ssbo(struct ir3_context *ctx,
                         nir_intrinsic_instr *intr,
                         struct ir3_instruction **dst)
{
   if (!(nir_intrinsic_access(intr) & ACCESS_CAN_REORDER) ||
       (intr->def.num_components > 1 && !ctx->compiler->info->props.has_isam_v) ||
       (ctx->compiler->options.storage_8bit && intr->def.bit_size == 8) ||
       !ctx->compiler->has_isam_ssbo) {
      ctx->funcs->emit_intrinsic_load_ssbo(ctx, intr, dst);
      return;
   }
}

"""

UAV_SAMPLE = """\
static void
emit_intrinsic_load_uav(struct ir3_context *ctx,
                        nir_intrinsic_instr *intr,
                        struct ir3_instruction **dst)
{
   if (!(nir_intrinsic_access(intr) & ACCESS_CAN_REORDER) ||
       intr->def.num_components > 1 ||
       !ctx->compiler->has_isam_ssbo) {
      ctx->funcs->emit_intrinsic_load_uav(ctx, intr, dst);
      return;
   }
}
"""

SAMPLE = SSBO_SAMPLE + UAV_SAMPLE


class A840UniformSSBOLDIBTests(unittest.TestCase):
    def test_adds_exact_a840_uniform_32bit_immediate_guard(self):
        result = MODULE.transform_source(SAMPLE)
        ssbo = result[:result.index(MODULE.UAV_BEGIN)]
        self.assertIn("ctx->compiler->dev_id->chip_id == 0xffff44050A31", ssbo)
        self.assertIn("!intr->def.divergent", ssbo)
        self.assertIn("intr->def.bit_size == 32", ssbo)
        self.assertIn("nir_intrinsic_base(intr) < 128", ssbo)
        self.assertEqual(result.count(MODULE.MARKER), 1)

    def test_preserves_existing_isam_legality_checks_and_fallback(self):
        result = MODULE.transform_source(SAMPLE)
        for required in (
            "ACCESS_CAN_REORDER",
            "!ctx->compiler->info->props.has_isam_v",
            "ctx->compiler->options.storage_8bit",
            "!ctx->compiler->has_isam_ssbo",
            "ctx->funcs->emit_intrinsic_load_ssbo(ctx, intr, dst);",
        ):
            self.assertIn(required, result)

    def test_leaves_similarly_shaped_uav_path_untouched(self):
        result = MODULE.transform_source(SAMPLE)
        uav = result[result.index(MODULE.UAV_BEGIN):]
        self.assertEqual(uav.count(MODULE.ANCHOR), 1)
        self.assertNotIn(MODULE.MARKER, uav)

    def test_transform_is_idempotent(self):
        once = MODULE.transform_source(SAMPLE)
        twice = MODULE.transform_source(once)
        self.assertEqual(once, twice)

    def test_rejects_missing_ssbo_anchor(self):
        broken = SAMPLE.replace(MODULE.ANCHOR, "       /* no ISAM selection */", 1)
        with self.assertRaises(MODULE.ApplyError):
            MODULE.transform_source(broken)

    def test_rejects_ambiguous_ssbo_anchor(self):
        duplicated = SSBO_SAMPLE.replace(
            MODULE.ANCHOR,
            MODULE.ANCHOR + "\n       " + MODULE.ANCHOR,
            1,
        ) + UAV_SAMPLE
        with self.assertRaises(MODULE.ApplyError):
            MODULE.transform_source(duplicated)


if __name__ == "__main__":
    unittest.main()
