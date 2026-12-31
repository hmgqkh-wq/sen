from __future__ import annotations

import importlib.util
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "performance/a840-forge/spirv_profile.py"
SPEC = importlib.util.spec_from_file_location("a840_spirv_profile", SCRIPT)
MODULE = importlib.util.module_from_spec(SPEC)
assert SPEC and SPEC.loader
SPEC.loader.exec_module(MODULE)


DISASSEMBLY = r"""
               OpCapability Shader
               OpMemoryModel Logical GLSL450
               OpEntryPoint GLCompute %main "affine_lsr_probe" %gid
               OpExecutionMode %main LocalSize 64 1 1
               OpDecorate %output DescriptorSet 0
               OpDecorate %output Binding 0
               OpDecorate %params DescriptorSet 0
               OpDecorate %params Binding 1
%main = OpFunction %void None %fn
%entry = OpLabel
%value = OpLoad %uint %gid
%mul = OpIMul %uint %value %value
%add = OpIAdd %uint %mul %value
               OpLoopMerge %merge %continue None
               OpBranchConditional %cond %body %merge
%body = OpLabel
               OpControlBarrier %scope %semantics %semantics
               OpBranch %continue
%continue = OpLabel
               OpBranch %merge
%merge = OpLabel
               OpStore %output %add
               OpReturn
               OpFunctionEnd
"""


class A840SpirvProfileTests(unittest.TestCase):
    def test_extracts_entrypoint_workgroup_and_static_cost_features(self):
        report = MODULE.parse_disassembly(DISASSEMBLY, "affine.spv")
        self.assertEqual(report["instruction_count"], 24)
        self.assertEqual(report["entry_points"][0]["name"], "affine_lsr_probe")
        self.assertEqual(report["workgroup_invocations"], [64])
        self.assertEqual(report["loop_merge_count"], 1)
        self.assertEqual(report["descriptor_binding_indices"], [0, 1])
        self.assertIn("workgroup_synchronization_candidate", report["investigation_flags"])
        self.assertIn("loop_transform_candidate", report["investigation_flags"])
        self.assertIn("Static SPIR-V structure only", report["interpretation"])

    def test_rejects_empty_or_unrecognized_input(self):
        with self.assertRaises(MODULE.ProfileError):
            MODULE.parse_disassembly("", "empty.spv")
        with self.assertRaises(MODULE.ProfileError):
            MODULE.parse_disassembly("some arbitrary text", "bad.spv")

    def test_category_classifier_keeps_declarations_out_of_alu_counts(self):
        report = MODULE.parse_disassembly(DISASSEMBLY, "affine.spv")
        self.assertEqual(report["categories"]["declaration"], 14)
        self.assertEqual(report["categories"]["integer_alu"], 2)
        self.assertEqual(report["categories"]["barrier"], 1)


if __name__ == "__main__":
    unittest.main()
