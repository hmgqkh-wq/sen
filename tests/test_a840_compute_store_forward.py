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
        (root / "src/compiler/nir/meson.build").write_text(
            "  'nir_opt_gcm.c',\n  'nir_opt_idiv_const.c',\n"
            "  'nir_opt_if.c',\n  'nir_opt_intrinsics.c',\n"
            "  'nir_opt_large_constants.c',\n  'nir_opt_licm.c',\n",
            encoding="utf-8")
        (root / "src/compiler/nir/nir.h").write_text(
            "} nir_opt_if_options;\n\n"
            "bool nir_opt_if(nir_shader *shader, nir_opt_if_options options);\n\n"
            "bool nir_opt_intrinsics(nir_shader *shader);\n\n",
            encoding="utf-8")
        (root / "src/freedreno/ir3/ir3_nir.c").write_text(
            "         ir3_optimize_loop(compiler, &loop_options, s);\n"
            "      if (OPT(s, nir_opt_loop_unroll_runtime, 4, 80))\n"
            "         ir3_optimize_loop(compiler, &loop_options, s);\n"
            "      }\n\n"
            "      if (compiler->gen >= 6)\n",
            encoding="utf-8")
        return root

    def test_strict_patch_installation_and_idempotence(self):
        with tempfile.TemporaryDirectory() as temp:
            mesa = self._mesa(Path(temp))
            module.apply(mesa)
            module.apply(mesa)
            module.validate(mesa)
            self.assertTrue((mesa / "src/compiler/nir/nir_opt_if_store_forward.c").is_file())
            ir3 = (mesa / "src/freedreno/ir3/ir3_nir.c").read_text()
            self.assertEqual(ir3.count("OPT(s, nir_opt_if_store_forward)"), 1)

if __name__ == "__main__":
    unittest.main(verbosity=2)
