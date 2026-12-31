# Scalar SPIR-V to RIFT SSA Implementation Plan

> For agentic workers: implement test-first. Each task is tracked with checkboxes.

**Goal:** Lower a validated, named SPIR-V function with a narrow pure scalar subset into verified RIFT SSA.

**Architecture:** A dedicated src/spirv/lower.cpp parser adapter validates with SPIRV-Tools, maps one function into the existing typed IR, and rejects unsupported instructions. RIFT remains responsible for its own IR and optimization semantics.

**Tech Stack:** C++20, SPIRV-Tools, SPIRV-Headers, CMake, Clang, CTest, ASan/UBSan, libFuzzer.

**Spec:** docs/superpowers/specs/2026-12-31-scalar-spirv-lowering-design.md

## Global Constraints
- Target: OnePlus 15 / Adreno 840 / Android ARM64.
- No Mesa/Turnip source or patches in the RIFT execution path.
- Vulkan 1.4 validation precedes lowering.
- Unsupported SPIR-V is rejected; no instruction is silently dropped.
- Generated IR must pass rift::ir::verify.
- Failure returns an empty IR function plus diagnostics.
- No performance claim until same-device A/B evidence exists.

## Review Focus
- Function selected by OpName versus OpEntryPoint: covered by named helper and void entry-point tests.
- Constants declared outside functions: covered by lazy materialization and literal arithmetic expectation.
- Float or unsupported types: covered by float helper rejection with no partial IR.
- Multi-block or memory/control-flow instructions: must be rejected; add a regression test before enabling any such instruction.
- Return signature/type mismatch: generated IR verifier and explicit return-type checks must reject it.

---

### Task 1: Validated scalar function lowering

**Files:**
- Create: src/spirv/lower.cpp
- Modify: CMakeLists.txt
- Existing tests: tests/test_spirv_lower.cpp

**Interface:**
- Consumes: rift::spirv::LoweringResult lower_scalar_function(std::span<const uint32_t>, std::string_view).
- Produces: a named rift::ir::Function with preserved SPIR-V IDs, parameters, constants, supported scalar instructions, and return values; or diagnostics plus an empty function.

- [x] Step 1: Write tests first. The contract tests are in tests/test_spirv_lower.cpp.
- [x] Step 2: Verify RED. CI run 53031476227 failed at link with four unresolved references to lower_scalar_function, proving the tests reach the missing API.
- [ ] Step 3: Implement the parser adapter with module validation, named-function selection, lazy constants, scalar instruction mapping, explicit rejection, and no partial result.
- [ ] Step 4: Add src/spirv/lower.cpp to RIFT::Spirv.
- [ ] Step 5: Run host tests and fuzzing under ASan/UBSan; confirm Android ARM64 static-library build.
- [ ] Step 6: Commit only after the full CI run is successful.
