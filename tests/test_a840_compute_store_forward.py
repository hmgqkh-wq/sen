from __future__ import annotations

import importlib.util
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "performance/a840-forge/apply_a840_compute_store_forward.py"
spec = importlib.util.spec_from_file_location("a840_compute_store_forward", SCRIPT)
module = importlib.util.module_from_spec(spec)
assert spec and spec.loader
spec.loader.exec_module(module)

class ComputeStoreForwardTests(unittest.TestCase):
    def _mesa(self, root: Path) -> Path:
        (root / "src/compiler/nir").mkdir(parents=True)
        (root / "src/freedreno/ir3").mkdir(parents=True)
        (root / "src/compiler/nir/tests").mkdir(parents=True)
        meson_lines = [
            "  'nir_opt_gcm.c',",
            "  'nir_opt_idiv_const.c',",
            "  'nir_opt_if.c',",
            "  'nir_opt_intrinsics.c',",
            "  'nir_opt_large_constants.c',",
            "  'nir_opt_licm.c',",
            "          'tests/opt_if_tests.cpp',",
        ]
        (root / "src/compiler/nir/meson.build").write_text(
            "\n".join(meson_lines) + "\n", encoding="utf-8")
        (root / "src/compiler/nir/nir.h").write_text(
            "} nir_opt_if_options;\n\n"
            "bool nir_opt_if(nir_shader *shader, nir_opt_if_options options);\n\n"
            "bool nir_opt_intrinsics(nir_shader *shader);\n\n",
            encoding="utf-8")
        (root / "src/freedreno/ir3/ir3_nir.c").write_text(
            "void ir3_finalize_nir() {\n"
            "   struct ir3_optimize_options optimize_options = {};\n"
            "   ir3_optimize_loop(compiler, &optimize_options, s);\n"
            "}\n"
            "void ir3_other() {\n"
            "   struct ir3_optimize_options optimize_options = {};\n"
            "   ir3_optimize_loop(compiler, &optimize_options, s);\n"
            "}\n",
            encoding="utf-8")
        return root

    def test_strict_nir_installation_and_structural_ir3_hook(self):
        with tempfile.TemporaryDirectory() as temp:
            mesa = self._mesa(Path(temp))
            module.apply(mesa)
            module.apply(mesa)
            module.validate(mesa)
            self.assertIn("bool nir_opt_if_store_forward(nir_shader *shader);",
                          (mesa / "src/compiler/nir/nir.h").read_text())
            self.assertEqual((mesa / "src/compiler/nir/meson.build").read_text().count(
                "  'nir_opt_if_store_forward.c',"), 1)
            self.assertTrue((mesa / "src/compiler/nir/nir_opt_if_store_forward.c").is_file())
            self.assertTrue((mesa / "src/compiler/nir/tests/nir_opt_if_store_forward_tests.cpp").is_file())
            self.assertEqual((mesa / "src/compiler/nir/meson.build").read_text().count(
                "          'tests/nir_opt_if_store_forward_tests.cpp',"), 1)
            ir3 = (mesa / "src/freedreno/ir3/ir3_nir.c").read_text()
            self.assertEqual(ir3.count("OPT(s, nir_opt_if_store_forward)"), 1)
            self.assertLess(ir3.index("MESA_SHADER_COMPUTE"), ir3.index("OPT(s, nir_opt_if_store_forward)"))
            self.assertLess(ir3.index("ir3_optimize_loop(compiler, &optimize_options, s);"),
                            ir3.index("OPT(s, nir_opt_if_store_forward)"))


    def test_refuses_ambiguous_nir_header_anchor(self):
        with tempfile.TemporaryDirectory() as temp:
            mesa = self._mesa(Path(temp))
            header = mesa / "src/compiler/nir/nir.h"
            header.write_text(header.read_text() +
                "bool nir_opt_if(nir_shader *shader, nir_opt_if_options options);\n")
            with self.assertRaises(module.ApplyError):
                module._install_nir_pass(mesa)

    def test_refuses_missing_initial_optimizer_anchor(self):
        source = "void ir3_finalize_nir() {\n}\n"
        with self.assertRaises(module.ApplyError):
            module._patch_ir3_source(source)

    def test_native_nir_cpp_uses_cxx_compatible_intrinsic_metadata(self):
        source = (ROOT / "performance/a840-forge/nir_opt_if_store_forward_tests.cpp").read_text()
        self.assertNotIn(".align_mul =", source)
        self.assertNotIn(".access =", source)
        self.assertIn("nir_intrinsic_set_access(load, ACCESS_VOLATILE);", source)


    def test_refuses_ambiguous_native_nir_test_anchor(self):
        with tempfile.TemporaryDirectory() as temp:
            mesa = self._mesa(Path(temp))
            meson = mesa / "src/compiler/nir/meson.build"
            meson.write_text(meson.read_text() + "\n          'tests/opt_if_tests.cpp',")
            with self.assertRaises(module.ApplyError):
                module._install_nir_tests(mesa)


if __name__ == "__main__":
    unittest.main(verbosity=2)
