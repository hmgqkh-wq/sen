from __future__ import annotations

import importlib.util
import re
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXER_PATH = ROOT / "performance/a840-forge/fix_concurrent_binning.py"
spec = importlib.util.spec_from_file_location("a840_forge_context_fixer", FIXER_PATH)
fixer = importlib.util.module_from_spec(spec)
assert spec and spec.loader
spec.loader.exec_module(fixer)


class A840ForgeCompileContextTests(unittest.TestCase):
    def _mesa_fixture(self, block: str) -> tuple[tempfile.TemporaryDirectory, Path]:
        temp = tempfile.TemporaryDirectory()
        mesa = Path(temp.name)
        path = mesa / "src/freedreno/vulkan/tu_device.cc"
        path.parent.mkdir(parents=True)
        path.write_text(
            "VkResult tu_CreateDevice(VkPhysicalDevice physicalDevice) {\n"
            "   TU_FROM_HANDLE(tu_physical_device, physical_device, physicalDevice);\n"
            "   struct tu_device *device;\n"
            + block + "\n"
            "   return VK_SUCCESS;\n"
            "}\n"
        )
        return temp, mesa

    def test_upstream_hack_is_rewritten_with_physical_device_context(self):
        temp, mesa = self._mesa_fixture(fixer.OLD_HACK)
        with temp:
            self.assertTrue(fixer.apply_concurrent_binning_guard(mesa))
            source = (mesa / "src/freedreno/vulkan/tu_device.cc").read_text()
            self.assertIn("physical_device->dev_id.chip_id == 0xffff44050A31", source)
            self.assertIn("is_kgsl(physical_device->instance)", source)
            self.assertIsNone(re.search(r"(?<!physical_)device->dev_id\.chip_id == 0xffff44050A31", source))
            self.assertNotIn("is_kgsl(instance)", source)
            self.assertFalse(fixer.apply_concurrent_binning_guard(mesa))

    def test_previous_broken_guard_is_repaired(self):
        temp, mesa = self._mesa_fixture(fixer.OLD_BAD_GUARD)
        with temp:
            self.assertTrue(fixer.apply_concurrent_binning_guard(mesa))
            source = (mesa / "src/freedreno/vulkan/tu_device.cc").read_text()
            self.assertIn("physical_device->dev_id.chip_id == 0xffff44050A31", source)
            self.assertIsNone(re.search(r"(?<!physical_)device->dev_id\.chip_id == 0xffff44050A31", source))

    def test_rewrite_refuses_ambiguous_source(self):
        temp, mesa = self._mesa_fixture("tu_env.debug |= TU_DEBUG_NO_CONCURRENT_BINNING;\n")
        with temp:
            with self.assertRaises(fixer.FixError):
                fixer.apply_concurrent_binning_guard(mesa)


if __name__ == "__main__":
    unittest.main()
