# RIFT CFG / SSA verifier implementation plan

**Goal:** Add a typed, dominance-checked graph IR for branches, loops and phi nodes, a dedicated SPIR-V CFG lowering path, and a first edge-aware DCE pass without changing the existing linear scalar optimizer.

**Architecture:** Keep the existing linear Function unchanged. Add GraphFunction, BasicBlock, PhiNode and Terminator in a separate cfg.hpp; verify_cfg computes predecessors, reachability and dominator sets and validates each SSA use.

**Tech Stack:** C++20, CMake, Clang, CTest, ASan/UBSan.

**Spec:** docs/superpowers/specs/2027-01-01-cfg-ssa-design.md

## Constraints
- First block is entry.
- All blocks must be reachable.
- Phi inputs exactly match predecessor edges.
- Phi operands must be available on the corresponding edge.
- Non-phi operands require same-block ordering or block dominance.
- Existing optimize(Function&) is not valid for GraphFunction.
- No memory operations or graph optimization in this milestone.

## Tasks
1. Add graph IR declarations and tests for a diamond, loop-carried phi, bad phi edges, non-dominating values, wrong types, missing branches and unreachable blocks.
2. Implement CFG construction checks and reachability validation.
3. Implement iterative dominator computation.
4. Add SSA definition collection, type checks, phi-edge availability and terminator operand checks.
5. Run Host CI with ASan/UBSan and seeded SPIR-V fuzzing; fix all failures before marking the milestone complete.
6. Add SPIR-V branch/phi lowering in a separate API, preserving loop back-edge values by resolving phi operands after full parse.
7. Add edge-aware CFG DCE; keep function parameter nodes for ABI stability and trace phi operands only when the phi result is live.
8. Validate semantics with an independent test evaluator executing diamond and loop CFGs before/after DCE.
