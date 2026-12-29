from __future__ import annotations

import importlib.util
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
AUDIT_PATH = ROOT / "performance/a840-forge/audit_a840.py"
FIXER_PATH = ROOT / "performance/a840-forge/fix_concurrent_binning.py"


def _load(path: Path, name: str):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    assert spec and spec.loader
    spec.loader.exec_module(module)
    return module


audit = _load(AUDIT_PATH, "a840_audit")
fixer = _load(FIXER_PATH, "a840_fixer")


DEVICES = '''a8xx_base = GPUProps(
    supports_double_threadsize = False,
)
a8xx_base_raw_magic_regs = None
add_gpus([
    GPUId(chip_id=0xffff44050A31, name="Adreno (TM) 840"),
    gmem_size = 18 * 1024 * 1024,
    num_ccu = 6,
    num_slices = 3,
    cs_shared_mem_size = 32 * 1024,
    max_waves = 32,
    max_wg_waves = 16,
\n    ))
'''


PHYSICAL_INIT_OPTIN = '''
   {
      const char *a840_concurrent_binning = os_get_option("TU_A840_CONCURRENT_BINNING");
      if (device->dev_id.chip_id == 0xffff44050A31 && is_kgsl(instance) &&
          a840_concurrent_binning && strcmp(a840_concurrent_binning, "1") == 0)
         instance->drirc.perf.allow_concurrent_binning = true;
   }
'''


class A840ForgeAuditTests(unittest.TestCase):
    def _tree(self, create_device_block: str, physical_init_block: str = "") -> tuple[tempfile.TemporaryDirectory, Path]:
        temp = tempfile.TemporaryDirectory()
        mesa = Path(temp.name)
        devices = mesa / "src/freedreno/common/freedreno_devices.py"
        tu_device = mesa / "src/freedreno/vulkan/tu_device.cc"
        devices.parent.mkdir(parents=True)
        tu_device.parent.mkdir(parents=True)
        devices.write_text(DEVICES)
        tu_device.write_text(
            "VkResult tu_CreateDevice(VkPhysicalDevice physicalDevice) {\n"
            "   TU_FROM_HANDLE(tu_physical_device, physical_device, physicalDevice);\n"
            + create_device_block + "\n}\n"
            "VkResult tu_physical_device_init(struct tu_physical_device *device, struct tu_instance *instance) {\n"
            + physical_init_block + "\n   return VK_SUCCESS;\n}\n"
        )
        return temp, mesa

    def test_universal_plus_accepts_both_exact_scoped_guards(self):
        temp, mesa = self._tree(fixer.CORRECT_GUARD, PHYSICAL_INIT_OPTIN)
        with temp:
            result = audit.audit_mesa_tree(mesa, require_a840_optin=True)
            self.assertEqual(result["status"], "pass")
            self.assertTrue(result["concurrent_binning"]["tu_create_device_guard_valid"])
            self.assertTrue(result["concurrent_binning"]["physical_device_init_optin_valid"])

    def test_non_optin_variant_may_keep_upstream_conservative_disable(self):
        upstream_hack = (
            "   /* HACK: disable concurrent binning for now */\n"
            "   tu_env.debug |= TU_DEBUG_NO_CONCURRENT_BINNING;\n"
        )
        temp, mesa = self._tree(upstream_hack)
        with temp:
            result = audit.audit_mesa_tree(mesa, require_a840_optin=False)
            self.assertEqual(result["status"], "pass")
            self.assertTrue(result["concurrent_binning"]["upstream_unconditional_hack_found"])

    def test_wrong_device_local_names_fail_closed(self):
        bad_guard = fixer.OLD_BAD_GUARD
        temp, mesa = self._tree(bad_guard, PHYSICAL_INIT_OPTIN)
        with temp:
            result = audit.audit_mesa_tree(mesa, require_a840_optin=True)
            self.assertEqual(result["status"], "blocked")
            codes = {item["code"] for item in result["findings"]}
            self.assertIn("A840_CONCURRENT_BINNING_BAD_COMPILE_CONTEXT", codes)

    def test_universal_plus_requires_physical_init_drirc_optin(self):
        temp, mesa = self._tree(fixer.CORRECT_GUARD)
        with temp:
            result = audit.audit_mesa_tree(mesa, require_a840_optin=True)
            self.assertEqual(result["status"], "blocked")
            codes = {item["code"] for item in result["findings"]}
            self.assertIn("A840_CONCURRENT_BINNING_PHYSICAL_INIT_OPTIN_MISSING", codes)

    def test_build_hook_calls_context_fixer_and_audit(self):
        hook = (ROOT / "patches/common/apply_common.sh").read_text()
        self.assertIn('fix_concurrent_binning.py', hook)
        self.assertIn('audit_a840.py', hook)
        self.assertIn('--require-a840-optin', hook)
        self.assertIn('apply_common_legacy.sh', hook)
        self.assertNotIn('forge.py" audit', hook)


if __name__ == "__main__":
    unittest.main()
