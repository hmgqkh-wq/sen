# SPIR-V control-flow lowering design for RIFT

## Intent
Connect the verified GraphFunction representation to the SPIR-V frontend so scalar shader functions can contain real branches, merge points, loops and phi nodes. This is the next required layer beyond the existing single-basic-block importer.

## Goals
- Add a new API named lower_scalar_cfg_function; keep the existing single-block API unchanged.
- Lower one named function into GraphFunction.
- Support u32, bool and the existing conservative f32 scalar operations.
- Support OpLabel, OpBranch, OpBranchConditional, OpSwitch (u32 selector only), OpPhi, OpSelectionMerge, OpLoopMerge, OpReturn, OpReturnValue and OpUnreachable.
- Preserve SPIR-V block IDs as BlockId values and preserve all SSA result IDs.
- Materialize constants so their definitions dominate every use.
- Run verify_cfg before reporting success.
- Return diagnostics and an empty graph on every failure.

## Approaches considered
1. Add a dedicated CFG lowering path alongside the proven single-block function (chosen). This keeps the legacy importer stable and avoids making the linear optimizer accidentally process a graph.
2. Rewrite the current Function into a graph in one step. Rejected because it would expand the change surface across existing scalar passes and tests.
3. Linearize branches into selects. Rejected because it cannot preserve loops, phi-edge semantics or arbitrary control flow.

## Lowering contract
- The target is selected by OpName or OpEntryPoint.
- The first OpLabel becomes GraphFunction.blocks[0] and is the entry block.
- OpFunctionParameter values are emitted at the beginning of that entry block.
- Scalar constants referenced from any block are materialized in the entry block after parameters so they dominate all uses.
- OpPhi incoming operands are paired with predecessor block IDs exactly as SPIR-V encodes them. For OpSwitch, distinct literals that target the same label create one CFG predecessor edge; the successor phi has exactly one input for that label.
- OpSelectionMerge and OpLoopMerge targets are retained as BasicBlock metadata.
- Branch/conditional branch, return, return-value and unreachable become explicit terminators.
- The entire module is validated against Vulkan 1.4 before lowering.
- The completed graph must pass verify_cfg.
- Unsupported opcodes, duplicate/missing terminators, malformed phi pairs, unsupported types, calls, memory and vectors cause all-or-nothing failure. OpSwitch is supported only with an unsigned 32-bit scalar selector and 32-bit case literals.

## Optimizer safety
The existing optimize(Function&) operates on a linear pure instruction stream and MUST NOT be applied to GraphFunction. No graph optimizer is added here. Future graph passes must use dominance, phi semantics and edge-aware liveness.

## Non-goals
This phase does not lower pointers, variables, loads/stores, descriptors, images, samplers, atomics, barriers, subgroup operations, OpSwitch, function calls or vectors. It does not generate GPU machine code, submit KGSL commands, implement a Vulkan ICD or claim FPS improvement.
