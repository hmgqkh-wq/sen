# SPIR-V to RIFT SSA: scalar lowering design

## Intent
Introduce the first executable bridge between validated SPIR-V and RIFT's own typed SSA. This moves RIFT beyond reflection while preserving its independence from Mesa/Turnip and the rule that unsupported shader behavior is never silently discarded.

## Goals
- Lower one named SPIR-V function into an rift::ir::Function.
- Accept only unsigned 32-bit integer and Boolean values.
- Support one basic block, function parameters, scalar constants, one return, and the existing pure scalar operators.
- Validate the input module against Vulkan 1.4 before lowering.
- Verify the generated RIFT IR before reporting success.
- Return diagnostics and an empty IR function on every failure.

## Non-goals
- No Vulkan ICD, driver dispatch, KGSL submission, or installable driver package in this change.
- No memory, pointer, descriptor, image, sampler, atomic, barrier, subgroup, or function-call lowering.
- No signed or 64-bit integer, floating-point, vector, specialization-constant, or multi-block/control-flow lowering.
- No shader optimizer beyond the existing exact RIFT scalar passes.

## Approaches considered
1. Direct SPIRV-Tools parser callbacks into RIFT SSA (chosen): minimal dependency footprint, exact instruction boundaries and operand metadata, and full module validation before lowering. Unsupported operations are rejected at the boundary.
2. Build an intermediate SPIR-V AST first: easier to inspect and extend, but adds another representation and allocation layer before the IR has memory/control-flow semantics.
3. Translate using SPIRV-Tools optimizer passes: this would entangle RIFT semantics with a generic optimizer and risks obscuring which transformations are actually RIFT-owned; it is not the first bridge.

## Contract
lower_scalar_function(words, function_name) locates a function by OpName or OpEntryPoint name. It accepts OpTypeInt 32 0, OpTypeBool, OpConstant, OpConstantTrue, OpConstantFalse, OpFunction, OpFunctionParameter, one OpLabel, OpReturn, OpReturnValue, and the pure scalar instructions already represented in RIFT IR: OpIAdd, OpISub, OpIMul, OpBitwiseXor, OpBitwiseAnd, OpBitwiseOr, OpIEqual, OpULessThan, OpLogicalNot, OpLogicalAnd, OpLogicalOr, and OpSelect with a u32 result.

OpNop, OpLine, and OpNoLine are structural/debug no-ops. Any other instruction inside the selected function is a diagnostic and aborts lowering. Constants are materialized lazily at first use. SPIR-V result IDs are preserved as RIFT SSA IDs. The generated rift::ir::Function is accepted only if rift::ir::verify succeeds.

## Correctness rules
- The entire SPIR-V module must pass the Vulkan 1.4 validator first.
- Only a single basic block is accepted; no branches or hidden control-flow assumptions.
- No side-effecting or memory instruction may be ignored.
- Lowering must be all-or-nothing; failure returns no partial IR.
- Signed integer and float semantics are excluded until RIFT has explicit representations and independently tested rules.
