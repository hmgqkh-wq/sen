from __future__ import annotations

import importlib.util
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "performance/a840-forge/prepare_a840_shader_assets.py"
SPEC = importlib.util.spec_from_file_location("prepare_a840_shader_assets", SCRIPT)
MODULE = importlib.util.module_from_spec(SPEC)
assert SPEC and SPEC.loader
SPEC.loader.exec_module(MODULE)


class A840ShaderAssetTests(unittest.TestCase):
    def test_entry_point_parser_accepts_compute_entry(self):
        text = 'OpEntryPoint GLCompute %main "affine_lsr_probe" %id\n'
        self.assertEqual(MODULE.ENTRY.findall(text), ["affine_lsr_probe"])

    def test_requires_exact_shader_entrypoint_set(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            for name in MODULE.REQUIRED_ENTRY_POINTS[:-1]:
                (root / f"{name}.spv").write_bytes(b"\x03\x02\x23\x07" + b"\0" * 16)

            fake_dis = root / "spirv-dis"
            fake_dis.write_text(
                "#!/usr/bin/env python3\n"
                "import pathlib,sys\n"
                "p=pathlib.Path(sys.argv[-1]).stem\n"
                "print('OpEntryPoint GLCompute %main \"{}\" %id'.format(p))\n",
                encoding="utf-8",
            )
            fake_dis.chmod(0o755)
            with self.assertRaisesRegex(MODULE.AssetError, "missing required entry points"):
                MODULE.prepare(root, root / "out", str(fake_dis))

    def test_rejects_modules_with_invalid_length(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            for name in MODULE.REQUIRED_ENTRY_POINTS:
                (root / f"{name}.spv").write_bytes(b"bad")
            fake_dis = root / "spirv-dis"
            fake_dis.write_text(
                "#!/usr/bin/env python3\n"
                "import pathlib,sys\n"
                "p=pathlib.Path(sys.argv[-1]).stem\n"
                "print('OpEntryPoint GLCompute %main \"{}\" %id'.format(p))\n",
                encoding="utf-8",
            )
            fake_dis.chmod(0o755)
            with self.assertRaisesRegex(MODULE.AssetError, "invalid SPIR-V byte length"):
                MODULE.prepare(root, root / "out", str(fake_dis))


if __name__ == "__main__":
    unittest.main()
