from __future__ import annotations

import importlib.util
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "performance/a840-forge/apply_a840_sfu_branch.py"
SPEC = importlib.util.spec_from_file_location("a840_sfu_branch", SCRIPT)
MODULE = importlib.util.module_from_spec(SPEC)
assert SPEC and SPEC.loader
SPEC.loader.exec_module(MODULE)

SAMPLE = """\
static bool
nif_can_be_predicated(nir_if *nif)
{
   return true;
}

static struct ir3_instruction *
emit_predicated_branch(struct ir3_context *ctx, nir_if *nif)
{
   if (!ctx->compiler->has_predication)
      return NULL;
   if (!nif_can_be_predicated(nif))
      return NULL;
   return NULL;
}

static struct ir3_instruction *
emit_conditional_branch(struct ir3_context *ctx, nir_if *nif)
{
   return NULL;
}
"""


class A840SFUBranchTests(unittest.TestCase):
    def test_adds_all_seven_sfu_ops(self):
        result = MODULE.transform_source(SAMPLE)
        for op in ("frsq", "fsqrt", "frcp", "fexp2", "flog2", "fsin", "fcos"):
            self.assertIn(f"nir_op_{op}", result)

    def test_exact_a840_guard_precedes_normal_predication_check(self):
        result = MODULE.transform_source(SAMPLE)
        begin, end = MODULE._predicated_function_span(result)
        body = result[begin:end]
        self.assertIn("ctx->compiler->dev_id->chip_id == 0xffff44050A31", body)
        self.assertLess(body.index("a840_if_has_sfu_alu(nif)"), body.index(MODULE.PREDICATE_ANCHOR))

    def test_only_single_block_leaf_if_is_scanned(self):
        result = MODULE.transform_source(SAMPLE)
        self.assertIn("exec_list_is_singular(&nif->then_list)", result)
        self.assertIn("exec_list_is_singular(&nif->else_list)", result)
        self.assertIn("nir_if_first_then_block(nif)", result)
        self.assertIn("nir_if_first_else_block(nif)", result)

    def test_does_not_change_predication_decision_for_other_devices(self):
        result = MODULE.transform_source(SAMPLE)
        begin, end = MODULE._predicated_function_span(result)
        body = result[begin:end]
        self.assertIn("if (ctx->compiler->dev_id->chip_id == 0xffff44050A31 &&", body)
        self.assertIn("if (!nif_can_be_predicated(nif))", body)

    def test_transform_is_idempotent(self):
        once = MODULE.transform_source(SAMPLE)
        self.assertEqual(MODULE.transform_source(once), once)

    def test_rejects_missing_decision_anchor(self):
        broken = SAMPLE.replace(MODULE.PREDICATE_ANCHOR, "   /* no decision */", 1)
        with self.assertRaises(MODULE.ApplyError):
            MODULE.transform_source(broken)

    def test_rejects_ambiguous_function_boundary(self):
        with self.assertRaises(MODULE.ApplyError):
            MODULE.transform_source(SAMPLE + SAMPLE)


if __name__ == "__main__":
    unittest.main()
