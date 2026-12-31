# Scalar binary32 semantics design for RIFT

## Intent
Expose a small, well-defined binary32 subset through RIFT's own typed SSA and SPIR-V frontend without making optimizer assumptions that could alter rendered results.

## Scope
- Add f32 as a raw 32-bit IR type.
- Support f32 parameters and constants.
- Lower OpFAdd, OpFSub, OpFMul and OpFNegate from SPIR-V.
- Reject other float widths, vectors, memory operations and multi-block functions.
- Preserve operation order and IEEE-754 binary32 bit patterns at the IR boundary.

## Approaches considered
1. Add scalar f32 with no arithmetic rewrites (chosen): expands the importable subset while avoiding unsafe transformations.
2. Reuse host floating-point folding and algebraic simplification: rejected until NaN, signed-zero, denormal, rounding and contraction rules are represented.
3. Defer all floating point until vector and CFG IR exist: rejected because scalar f32 is independently testable and establishes semantics needed by later stages.

## Optimizer contract
- No f32 constant folding.
- No f32 algebraic simplification or reassociation.
- No f32 contraction/FMA formation.
- No f32 arithmetic CSE.
- DCE may remove an unused f32 instruction because these opcodes are pure.
- F32 constants remain exact raw IEEE-754 binary32 bits.

## Constraints and non-goals
This is frontend/IR work only. It does not generate A840 machine code, submit GPU commands, implement a Vulkan ICD, or claim any FPS improvement. A hardware backend must later honor Vulkan float-control properties and SPIR-V precision decorations.
