# Scalar f32 SPIR-V Lowering Implementation Plan

**Goal:** Add a minimal, semantics-preserving binary32 scalar path to RIFT's typed IR and SPIR-V importer.

**Architecture:** Store f32 as raw 32-bit bits, represent arithmetic as distinct IR opcodes, and prohibit float algebraic optimization until Vulkan float-control semantics are modeled.

**Tech Stack:** C++20, Android NDK, SPIRV-Tools, SPIR-V-Headers, CTest, ASan/UBSan, libFuzzer.

**Spec:** docs/superpowers/specs/2027-01-01-f32-scalar-semantics-design.md

## Constraints
- Support only scalar binary32; reject f16/f64 and vectors.
- Preserve FAdd, FSub, FMul and FNegate as distinct instructions.
- No f32 constant folding, reassociation, contraction, simplification or CSE.
- Only remove unused pure f32 instructions.
- No GPU performance claim; this is compiler-front-end coverage.

## Tasks
1. Add typed f32 values and raw-bit constants.
2. Add verifier rules for f32 parameters, constants, arithmetic and negation.
3. Teach DCE to see f32 operands; explicitly disable float folding/CSE.
4. Lower SPIR-V OpTypeFloat 32, OpConstant, OpFAdd, OpFSub, OpFMul and OpFNegate.
5. Add f32 and Float64 fixtures; verify signed zero and 10,000 random finite input pairs before/after optimization.
6. Build Host and Android ARM64, run CTest and seeded fuzzing with both integer and f32 corpora.
