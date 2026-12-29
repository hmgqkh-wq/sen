from __future__ import annotations

import importlib.util
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MALU_SCRIPT = ROOT / "patches/one/malu.py"
MALU_PATCH = ROOT / "patches/one/malu/0001-tu-ir3-a850-matrix-unit-cooperative-matrix.patch"

spec = importlib.util.spec_from_file_location("malu_apply", MALU_SCRIPT)
assert spec and spec.loader
malu_apply = importlib.util.module_from_spec(spec)
spec.loader.exec_module(malu_apply)


class MaluPatchRebaseTests(unittest.TestCase):
    def test_divergence_case_is_inserted_with_upstream_context_drift(self):
        # Mimic upstream adding/reordering another cooperative-matrix intrinsic after PAN.
        source = (
            "static void visit_intrinsic(nir_intrinsic_instr *instr)\n{\n"
            "   switch (instr->intrinsic) {\n"
            "   case nir_intrinsic_cmat_extract:\n"
            "   case nir_intrinsic_cmat_muladd_amd:\n"
            "   case nir_intrinsic_cmat_muladd_pan:\n"
            "   case nir_intrinsic_cmat_muladd_nv:\n"
            "   case nir_intrinsic_dpas_intel:\n"
            "      break;\n   }\n}\n"
        )
        with tempfile.TemporaryDirectory() as td:
            path = Path(td) / "nir_divergence_analysis.c"
            path.write_text(source)
            self.assertTrue(malu_apply.ensure_divergence_case(path))
            once = path.read_text()
            self.assertIn(
                "   case nir_intrinsic_cmat_extract:\n"
                "   case nir_intrinsic_cmat_muladd_ir3:\n"
                "   case nir_intrinsic_cmat_muladd_amd:\n",
                once,
            )
            self.assertEqual(once.count("case nir_intrinsic_cmat_muladd_ir3:"), 1)
            self.assertFalse(malu_apply.ensure_divergence_case(path))
            self.assertEqual(path.read_text().count("case nir_intrinsic_cmat_muladd_ir3:"), 1)

    def test_upstream_can_replace_the_original_cmat_anchor(self):
        source = (
            "static void visit_intrinsic(nir_intrinsic_instr *instr)\n{\n"
            "   switch (instr->intrinsic) {\n"
            "   case nir_intrinsic_cmat_muladd_nv:\n"
            "   case nir_intrinsic_dpas_intel:\n"
            "      break;\n   }\n}\n"
            "static void unrelated(void) {\n"
            "   case nir_intrinsic_cmat_unrelated:\n"
            "      break;\n}\n"
        )
        with tempfile.TemporaryDirectory() as td:
            path = Path(td) / "nir_divergence_analysis.c"
            path.write_text(source)
            self.assertTrue(malu_apply.ensure_divergence_case(path))
            once = path.read_text()
            self.assertIn(
                "   case nir_intrinsic_cmat_muladd_nv:\n"
                "   case nir_intrinsic_cmat_muladd_ir3:\n"
                "   case nir_intrinsic_dpas_intel:\n",
                once,
            )
            self.assertNotIn(
                "   case nir_intrinsic_cmat_unrelated:\n"
                "   case nir_intrinsic_cmat_muladd_ir3:",
                once,
            )

    def test_missing_cmat_case_group_fails_closed(self):
        with tempfile.TemporaryDirectory() as td:
            path = Path(td) / "nir_divergence_analysis.c"
            path.write_text(
                "static void visit_intrinsic(nir_intrinsic_instr *instr) {\n"
                "  switch (instr->intrinsic) {\n"
                "   case nir_intrinsic_dpas_intel:\n"
                "  }\n}\n"
            )
            with self.assertRaises(ValueError):
                malu_apply.ensure_divergence_case(path)

    def test_duplicate_malu_case_is_rejected(self):
        with tempfile.TemporaryDirectory() as td:
            path = Path(td) / "nir_divergence_analysis.c"
            path.write_text(
                "static void visit_intrinsic(nir_intrinsic_instr *instr) {\n"
                "  switch (instr->intrinsic) {\n"
                "   case nir_intrinsic_cmat_muladd_pan:\n"
                "   case nir_intrinsic_cmat_muladd_ir3:\n"
                "   case nir_intrinsic_cmat_muladd_ir3:\n"
                "      break;\n   }\n}\n"
            )
            with self.assertRaises(ValueError):
                malu_apply.ensure_divergence_case(path)

    def test_patch_no_longer_contains_fragile_divergence_hunk(self):
        patch = MALU_PATCH.read_text()
        self.assertNotIn("diff --git a/src/compiler/nir/nir_divergence_analysis.c", patch)
        self.assertIn('intrinsic("cmat_muladd_ir3",', patch)


if __name__ == "__main__":
    unittest.main()
