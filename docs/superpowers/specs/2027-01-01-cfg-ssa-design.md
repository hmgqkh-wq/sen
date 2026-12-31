# RIFT control-flow graph and SSA dominance design

## Intent
Move RIFT beyond the current single-basic-block shader importer. Real shader functions need conditional branches, loop backedges and OpPhi values. The first step is a separate graph-form IR with a verifier that proves these control-flow and SSA relationships.

## Goals
- Represent basic blocks, branch/conditional-branch/return/unreachable terminators.
- Represent typed phi nodes with explicit predecessor/value pairs.
- Verify unique block and value IDs, valid branch targets, reachability, predecessor/phi completeness, operand types, and SSA dominance.
- Handle loop-carried phi values.
- Preserve the current linear Function and optimizer unchanged.

## Approaches considered
1. Add a separate GraphFunction alongside the proven linear Function (chosen). This avoids destabilizing the scalar optimizer and allows a dominance-aware verifier to mature before graph transformations.
2. Flatten CFG into the current linear instruction vector with ad-hoc block markers. Rejected because phi-edge uses and dominance would be implicit and error-prone.
3. Refactor all current functions into CFG form immediately. Rejected because it expands the blast radius before graph verification and lowering are independently tested.

## Contract
- The first block is the entry block.
- Every block in this initial stage must be reachable from entry.
- Each phi node has exactly one incoming value per predecessor and no extra predecessor inputs.
- Phi input values must be available on their predecessor edge.
- A normal instruction operand must be defined earlier in its block or in a block that dominates its use block.
- Branch conditions must be bool.
- Return terminators must match the function signature.
- Merge and continue targets, when present, must name existing blocks.
- The linear optimizer must not be used on GraphFunction. No graph optimizer is provided yet.

## Non-goals
- No OpSwitch, exception control flow, memory/pointer instructions, barriers, atomics or vector lowering in this stage.
- No graph optimization or machine code generation.
- No Vulkan ICD or GPU command submission.
