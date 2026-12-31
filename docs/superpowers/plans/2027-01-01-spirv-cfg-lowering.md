# SPIR-V CFG Lowering Implementation Plan

**Goal:** Lower pure scalar SPIR-V functions with branches, loops, switch dispatch and phi nodes into the verified GraphFunction IR.

**Architecture:** Add a separate SPIR-V API and parser adapter. Collect types/names/constants, build explicit basic blocks and terminators, materialize constants in the entry block, then call verify_cfg. Keep the existing single-block importer unchanged.

**Tech Stack:** C++20, SPIRV-Tools, SPIR-V-Headers, Android NDK, CTest, ASan/UBSan, libFuzzer.

**Spec:** docs/superpowers/specs/2027-01-01-spirv-cfg-lowering-design.md

## Constraints
- Only pure scalar u32/bool/f32 operations already represented in RIFT IR.
- Branches, conditional branches, u32 OpSwitch, selections, loops, phi nodes and simple returns only.
- Preserve original SSA and block IDs.
- Any unsupported instruction fails closed; no partial GraphFunction is returned.
- GraphFunction is not passed through the legacy linear optimizer.
- Host and Android ARM64 builds must pass before the stage is considered complete.

## Tasks
1. Add contract tests for a diamond with OpPhi, a loop-carried OpPhi, void/return/unreachable terminators, and unsupported switch/memory instructions.
2. Add lower_scalar_cfg_function API and build target wiring.
3. Implement function selection, scalar types/constants, block collection, and parameter placement.
4. Implement OpPhi parsing, edge terminators and merge metadata.
5. Implement unsigned-32 OpSwitch with duplicate-target edge deduplication and phi predecessor consistency.
6. Call verify_cfg and clear the graph on any diagnostic.
7. Extend the fuzzer harness and corpus with valid branch/phi, loop and switch modules.
8. Run Host ASan/UBSan, CTest, seeded fuzzing and Android ARM64 build; fix all failures before marking the stage complete.
