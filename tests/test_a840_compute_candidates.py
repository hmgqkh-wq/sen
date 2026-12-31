from __future__ import annotations

import importlib.util
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "performance/a840-forge/apply_a840_compute_candidates.py"
SPEC = importlib.util.spec_from_file_location("a840_compute_candidates", SCRIPT)
MODULE = importlib.util.module_from_spec(SPEC)
assert SPEC and SPEC.loader
SPEC.loader.exec_module(MODULE)

DEVICE_SAMPLE = """\
add_gpus([
        GPUId(chip_id=0xffff44050A31, name="Adreno (TM) 840"),
    ], A6xxGPUInfo(
        CHIP.A8XX,
        [a7xx_base, a7xx_gen3, a8xx_base, a8xx_gen2, a8xx_vpc_cache_lg,
         GPUProps(shading_rate_matches_vk = True)],
        gmem_size = 18 * 1024 * 1024,
        num_ccu = 6,
        num_slices = 3,
    ))

# 2 slice configuration of a840
add_gpus([
        GPUId(chip_id=0xffff44050A21, name="Adreno (TM) 840"),
    ], A6xxGPUInfo(
        CHIP.A8XX,
        [a7xx_base, a7xx_gen3, a8xx_base, a8xx_gen2, a8xx_vpc_cache_lg,
         GPUProps(shading_rate_matches_vk = True)],
        gmem_size = 12 * 1024 * 1024,
        num_ccu = 4,
        num_slices = 2,
    ))
"""

WGE_SAMPLE = """\
template <chip CHIP>
static struct tu_reg_value
tu_cs_wge_cntl(const struct tu_device *dev, const struct ir3_shader_variant *v, const uint32_t *num_groups)
{
   bool z_column_order = ir3_cs_z_column_order(v, v->local_size, num_groups);
   unsigned tile_height = ir3_cs_wg_tile_height(v->local_size[1], z_column_order);
   return SP_CS_WGE_CNTL(CHIP, .linearlocalidregid = regid(63, 0), .threadsize = thrsz_cs,
                         .workgrouprastorderzfirsten = z_column_order, .wgtilewidth = 4, .wgtileheight = tile_height);
}
"""


class A840ComputeCandidatesTests(unittest.TestCase):
    def test_scalar_alu_is_disabled_only_for_three_slice_a840(self):
        result = MODULE.transform_scalar_alu(DEVICE_SAMPLE)
        self.assertEqual(result.count("has_scalar_alu = False"), 1)
        first, end = MODULE._a840_profile_span(result)
        self.assertIn("has_scalar_alu = False", result[first:end])
        second = result.index("GPUId(chip_id=0xffff44050A21")
        second_block = result[second:result.find("\nadd_gpus([", second + 1)]
        self.assertNotIn("has_scalar_alu = False", second_block)

    def test_scalar_alu_transform_is_idempotent(self):
        once = MODULE.transform_scalar_alu(DEVICE_SAMPLE)
        self.assertEqual(MODULE.transform_scalar_alu(once), once)

    def test_scalar_alu_transform_fails_closed(self):
        with self.assertRaises(MODULE.ApplyError):
            MODULE.transform_scalar_alu(DEVICE_SAMPLE.replace(MODULE.DEVICE_LINE, "GPUId(chip_id=0x1234),", 1))
        with self.assertRaises(MODULE.ApplyError):
            MODULE.transform_scalar_alu(DEVICE_SAMPLE + DEVICE_SAMPLE)

    def test_linear_workgroup_guard_is_exact_a840_only(self):
        result = MODULE.transform_linear_workgroup(WGE_SAMPLE)
        self.assertIn("dev->physical_device->dev_id.chip_id != 0xffff44050A31", result)
        self.assertIn(".wgtilewidth = tile_wgs ? 4 : 0", result)
        self.assertIn(".wgtileheight = tile_wgs ? tile_height : 0", result)

    def test_linear_workgroup_transform_is_idempotent(self):
        once = MODULE.transform_linear_workgroup(WGE_SAMPLE)
        self.assertEqual(MODULE.transform_linear_workgroup(once), once)

    def test_linear_workgroup_transform_fails_closed(self):
        with self.assertRaises(MODULE.ApplyError):
            MODULE.transform_linear_workgroup(WGE_SAMPLE.replace(MODULE.WGE_ANCHOR, "/* changed */", 1))
        with self.assertRaises(MODULE.ApplyError):
            MODULE.transform_linear_workgroup(WGE_SAMPLE + WGE_SAMPLE)


if __name__ == "__main__":
    unittest.main()
