# RIFT / A840 FORGE — Agent Instructions

## Mission

The long-term target is a substantial, repeatable improvement in graphics performance and stability on Qualcomm Adreno 840 while preserving rendering correctness. Do not reduce the project to diagnostics, logging, or toy compute demonstrations. Use probes to build the compiler and measurement foundations for real optimization work.

A successful build, valid SPIR-V module, or correct output from a small compute shader is not itself a performance achievement. A performance claim requires repeatable on-device A/B evidence, a controlled workload, correctness checks, and an exact explanation of the measured interval.

## Architecture truth

The currently demonstrated execution path is:

`Peanuts Native → RIFT Android Vulkan HAL → RIFT SPIR-V module pass at vkCreateShaderModule → Qualcomm vendor Vulkan HAL → Adreno 840`

The HAL proxy currently intercepts vkGetInstanceProcAddr / vkGetDeviceProcAddr routing for vkCreateShaderModule. It applies a validated scalar 32-bit integer constant-folding pass and forwards the resulting SPIR-V to Qualcomm; unsupported or rejected modules fall back to the original bytes. This is not yet a Turnip replacement, independent native Adreno machine-code backend, proof of higher in-game FPS, or evidence that the pass improves runtime performance. Do not claim any of those capabilities without implementation and device evidence.

The KGSL probe checks limited device properties and resource lifecycles; it does not submit GPU commands through KGSL. Vulkan probes must use buffers and shaders owned by the RIFT app, not game-owned data.

## Engineering workflow

1. Inspect the active branch, recent commits, related code, tests, and workflows before editing.
2. Preserve the active branch `RIFT-A840` unless a migration is explicitly requested.
3. Use isolated branches/worktrees for parallel investigations. Never have agents concurrently edit or push overlapping changes to the same working tree.
4. Add regression tests with semantic compiler changes. Invalid IR or unsupported SPIR-V must fail closed without partially emitted modules.
5. Preserve C++20 and strict compiler warnings. Never weaken warnings, sanitizers, validators, or fuzzing just to obtain a green build.
6. Run focused tests first, then full host tests/CTest/fuzzing, then Android ARM64 builds and APK assembly.
7. Fix failures before delivery. Verify the final CI run, inspect artifact metadata, download the artifact, check archive integrity, inspect APK contents, and record SHA-256.
8. Keep app versionCode/versionName and CI artifact labels synchronized. Never call an APK from an earlier commit the latest build.
9. Prefer small reviewable commits; avoid no-op commits and unnecessary CI runs.

## Measurement requirements

### Correctness first
- Validate every emitted shader for its declared SPIR-V/Vulkan target.
- Prefer runtime-varying inputs in app-owned buffers so the driver cannot fold the entire benchmark into constants.
- Compare device readback with an independent CPU oracle, including unsigned wraparound and all warm-up/timed iterations.
- Never read or modify game/application data.

### Keep benchmark classes separate
Build distinct tests for:
- serial dependency-chain latency;
- parallel integer ALU throughput;
- floating-point throughput and precision behavior;
- storage-buffer/cache/memory-access patterns and bandwidth;
- workgroup sizing, occupancy proxies, and dispatch scaling;
- command recording/submission and synchronization overhead.

Do not label serial dependency-chain latency as parallel ALU throughput. Do not infer bandwidth from a tiny single-word buffer. Do not call CPU submit-to-fence wall time GPU time.

For every GPU timestamp interval, specify exactly which dispatches, buffer accesses, memory dependencies, barriers, and query operations it includes. Keep warm-up outside timed intervals. Record timestamp period/valid bits and handle timestamp wraparound.

### Performance evidence
- Warm up and repeat timed runs; report median and spread, and p95 only with sufficient samples.
- Record device/build/driver identity and all workload parameters.
- Treat thermals, clocks/power state, display refresh, game build/scene/path, and background activity as confounders.
- Compare identical workloads on the same device and driver configuration.
- Claim a gain only when it survives repeatable controlled A/B runs and correctness validation. If noisy, report inconclusive.

## Compiler and optimization principles

- Preserve integer semantics, floating-point constraints, control-flow correctness, and memory ordering.
- Model effects and dependencies before reordering, removing, or combining memory operations.
- Prefer verifiable IR transforms and property/differential tests before architecture-specific lowering.
- Make optimization decisions inspectable when useful, but do not ship logging-only work as a performance feature.
- Explore autotuning only with correctness gates, bounded runtime, reproducibility, and rollback of invalid candidates.
- Treat native Adreno code generation as a separate milestone requiring ISA/disassembly evidence and hardware validation. SPIR-V is not native A840 code.

## Android/device constraints

- Target: OnePlus 15 / Adreno 840, chip ID `0x44050a31`.
- Assume no root and no Shizuku. Experiments must work as an ordinary app using bounded, app-owned allocations and supported Vulkan interfaces.
- Do not require privileged driver replacement or hidden system permissions.
- CI success proves compilation only. Device execution must be confirmed by an on-device report.

## Validation entry points

- Host sanitizer tests, CTest, and SPIR-V fuzzing: `.github/workflows/rift-ci.yml`.
- Android ARM64 libraries and probe APK: `.github/workflows/rift-ci.yml`.
- Dedicated probe APK build: `.github/workflows/rift-a840-android-probe.yml`.
- Android native probe: `app/kgsl-probe/`.
- Android library export: `scripts/build-android.sh`.
- Pinned SPIRV-Tools/SPIR-V-Headers and target definitions: root `CMakeLists.txt`.

When reporting completion, include the commit, CI run, artifact identity, validation performed, and remaining device-only checks. Be direct about blockers. Never promise background work.

## Explicit non-goal: guest CPU translation

Do not implement, prototype, or propose an RIFT x86/x86-64/ARM guest CPU translator or a parallel replacement for FEX, Box64, Cross86, or a host's native CPU translation. The RIFT CPU backend is only for RIFT-owned compiler/runtime/scheduler/cache/validation work. Existing host CPU execution remains untouched. Keep engineering effort on the independent graphics compiler, Vulkan ICD, Adreno backend, host-consumable resource graph and platform-specific packaging.


## Host-consumable output is a hard acceptance gate

Do not create a user-facing artifact, API, backend, layer, benchmark app, or package unless a named target host can actually consume it and there is a concrete integration/test path. Internal tests are allowed only when they validate a component on the direct path to a shipping host-consumable driver.

The product target is a complete host-consumable Vulkan driver, not merely a Vulkan layer. Android uses the Vulkan HAL module ABI (`HMI`, `hwvulkan_module_t`, `hwvulkan_device_t`); generic `vk_icd*` exports alone are not an Android driver. A Linux/desktop ICD is a separate platform target.

- Peanuts Native requires an Android ARM64/Bionic custom-driver ZIP with root-level AdrenoTools-style meta.json and its libraryName ELF.
- DroidDeck requires separate Android Bionic and Linux ARM64/glibc builds, platform-specific metadata/WSI and the bundle manifest.json. Do not claim DroidDeck support from the Android library alone.
- GameHub has no verified public arbitrary ZIP-import contract. Do not claim compatibility until the exact GameHub version loads the RIFT shared library in its real driver path and reports the custom ICD active.
- Probe APKs are internal QA only, never release products or driver packages.
- Do not implement NPU/QNN/HTP support until one of the named hosts exposes a verified invocation/import path. No speculative accelerator framework.
- CPU guest translation is explicitly out of scope; leave FEX/Box64/Cross86 and host-native paths untouched.

Every release gate must test package structure, ARM64 ELF type, correct Android Bionic versus Linux glibc dependencies, loader negotiation, vkCreateInstance, physical-device enumeration, required host extensions, and the target host graphics self-test before the artifact is called usable.

 
## Android Vulkan HAL proxy product gate

The first host-consumable artifact is an Android ARM64 Vulkan HAL proxy for Peanuts Native's AdrenoTools ZIP contract, including the exact NDK libc++_shared.so dependency. It is not a standalone native Adreno machine-code driver: it implements Android's `HMI` / `hwvulkan_device_t` ABI and directly opens the Qualcomm vendor Vulkan HAL from the private AdrenoTools driver namespace using property-derived vendor paths. It deliberately does not call `hw_get_module("vulkan")` from inside the custom-driver hook, which could resolve back to RIFT and recurse. It rejects an `HMI` pointer that resolves to itself. The HAL still delegates device creation and extension enumeration to Qualcomm. Vulkan commands pass through except for a narrow vkCreateShaderModule interception that applies the validated RIFT integer-folding, logical-shift and bitwise-NOT pass. Any optimizer failure or vendor rejection falls back to the original SPIR-V. No command-buffer rewriting or command elision is active. Do not add broader interception until it has correct dispatch semantics and differential/device tests.

## RIFT SPIR-V shader interception stage (v0.4.0)

- The HAL intercepts vkCreateShaderModule whether the command pointer is queried through vkGetInstanceProcAddr or vkGetDeviceProcAddr.
- The first runtime pass folds only constant scalar 32-bit OpIAdd, OpISub, OpIMul, OpBitwiseOr, OpBitwiseXor, OpBitwiseAnd, OpShiftRightLogical, OpShiftLeftLogical, and OpNot operations. Shift amounts outside the 32-bit lane are never folded. It preserves original result IDs, unsupported instructions, specialization constants, floating-point operations, vectors, memory operations, and control flow.
- The pass validates both input and output as Vulkan 1.4 SPIR-V. Shader modules larger than the configured interception cap or malformed/unsupported input are passed through unchanged.
- If the vendor driver rejects transformed SPIR-V, RIFT retries the original module. The original Vulkan create-info and its pNext chain are preserved.
- This is a compiler integration milestone, not a performance claim. Qualcomm still performs final driver compilation and GPU execution. Benchmark shader-creation CPU cost, pipeline-creation latency, runtime GPU time, cache behavior, and visual equivalence independently before claiming any gain.
- Peanuts Native must run Readiness and Graphics self-test again on the v0.4.0 package. The v0.2.0 PASS proves the proxy loader path only, not this new interception path.

Do not call this proxy a fully independent hardware backend. Package it only as a clearly described RIFT proxy ICD. Peanuts acceptance requires a successful driver load, Vulkan 1.3 readiness and Graphics self-test on-device. DroidDeck requires an Android Bionic part and a separate Linux glibc ICD before a combined manifest bundle is delivered. GameHub compatibility remains unverified until the exact host loads the library. Never claim host compatibility from an ELF build alone.
