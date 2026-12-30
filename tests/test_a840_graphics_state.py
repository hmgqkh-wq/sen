from __future__ import annotations

import importlib.util
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "performance/a840-forge/apply_a840_graphics_state.py"
spec = importlib.util.spec_from_file_location("a840_graphics_state", SCRIPT)
module = importlib.util.module_from_spec(spec)
assert spec and spec.loader
spec.loader.exec_module(module)

PIPELINE = (
    "unsigned blend_state_size(const tu_color_blend_attachment_state *cb) {\n"
    "   unsigned num_rts = cb->attachment_count ?\n"
    "      MAX2(cb->attachment_count, 1) : cb->attachment_count;\n"
    "   return 8 + 5 * num_rts;\n"
    "}\n"
    "void blend() {\n"
    "   unsigned num_remapped_rts = 0;\n"
    "   for (unsigned i = 0; i < num_rts; i++) {\n"
    "      if ((cb->color_write_enables & (1u << i)) && i < cb->attachment_count) {\n"
    "         const enum a3xx_rb_blend_opcode color_op = A3XX_RB_BLEND_OPCODE_DISABLED;\n"
    "      }\n"
    "   }\n"
    "   tu_cs_emit_regs(cs, A6XX_RB_PS_MRT_CNTL(.mrt = num_remapped_rts));\n"
    "}\n"
)
DEVICES = "        [A6XXRegs.REG_A8XX_RB_RESOLVE_CNTL_5, 0x00000001],\n"

class GraphicsStateTests(unittest.TestCase):
    def test_lrz_and_resolve_register_programming(self):
        pipeline = module.patch_pipeline(PIPELINE)
        devices = module.patch_devices(DEVICES)
        self.assertIn("CHIP >= A8XX ? 2 : 0", pipeline)
        self.assertIn("lrz_color_comp_mask |= (att->write_mask", pipeline)
        self.assertIn("GRAS_LRZ_COLOR_COMP_MASK(CHIP", pipeline)
        self.assertIn("A6XXRegs.REG_A8XX_RB_RESOLVE_CR_CNTL", devices)

    def test_patch_application_is_idempotent(self):
        pipeline = module.patch_pipeline(PIPELINE)
        self.assertEqual(module.patch_pipeline(pipeline), pipeline)
        devices = module.patch_devices(DEVICES)
        self.assertEqual(module.patch_devices(devices), devices)

    def test_partial_or_ambiguous_source_fails_closed(self):
        with self.assertRaises(RuntimeError):
            module.patch_pipeline(PIPELINE.replace("return 8 + 5 * num_rts;", "return 8 + 4 * num_rts;"))
        with self.assertRaises(RuntimeError):
            module.patch_devices(DEVICES + DEVICES)

if __name__ == "__main__":
    unittest.main(verbosity=2)
