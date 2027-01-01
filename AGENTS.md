# RIFT / A840 FORGE — Agent Instructions

## Mission

The long-term target is a substantial, repeatable improvement in graphics performance and stability on Qualcomm Adreno 840 while preserving rendering correctness. Do not reduce the project to diagnostics, logging, or toy compute demonstrations. Use probes to build the compiler and measurement foundations for real optimization work.

A successful build, valid SPIR-V module, or correct output from a small compute shader is not itself a performance achievement. A performance claim requires repeatable on-device A/B evidence, a controlled workload, correctness checks, and an exact explanation of the measured interval.

## Architecture truth

The currently demonstrated execution path is:

`RIFT IR / GraphFunction → SPIR-V → Android Vulkan system driver → Adreno 840`

This is not yet a Turnip replacement, Vulkan ICD, native Adreno machine-code backend, proof that a game loads RIFT shaders, or proof of higher in-game FPS. Do not claim any of those capabilities without implementation and device evidence.

The KGSL probe still performs the property, allocation, mapping, cache and context lifecycle checks, and its v11 path now attempts a chip-gated CP_NOP + CP_MEM_WRITE submission to a RIFT-owned buffer followed by timestamp wait and readback. This is a minimal command-processor memory-write smoke test, not shader/draw/compute execution; the current v11 path is not yet verified on-device. On the OnePlus kernel, EPROTO is an accepted-but-context-faulted return after timestamp assignment and queue insertion; RIFT retains the allocations, waits on that timestamp, and reports the context fault separately.

The direct KGSL runtime now provides:
- owned GPU allocations, optional CPU mappings, and explicit CPU/GPU cache synchronization using the KGSL UAPI;
- a move-only Vulkan-typed context lifecycle using DRAWCTXT_CREATE/DESTROY;
- bounded context/timestamp waits using DEVICE_WAITTIMESTAMP_CTXTID;
- a typed KGSL_SUBMIT_COMMANDS adapter (preferred) with a KGSL_GPU_COMMAND legacy fallback; both validate context/buffer ownership and indirect-buffer ranges and return the submitted timestamp. Submission descriptor counts are bounded by the OnePlus kernel's KGSL_MAX_NUMIBS=2000, counting executable IBs and memory-list descriptors together for the modern ioctl;
- read-only KGSL properties for PFP/PM4 firmware revisions, optional GPMU revision/features, UCHE GMEM virtual address, highest bank bit and GPU address bitness;
- optional offline shader-compiler reference capture using Vulkan KHR pipeline executable properties; internal representations are exported as base64 in the probe JSON within a 256 KiB per-report budget. This is never an RIFT runtime dependency and does not make the Qualcomm compiler part of the target backend.
- an independent Type-7 encoder for CP_NOP, CP_MEM_WRITE and CP_WAIT_MEM_WRITES, plus structural validation; the Android probe submits that exact three-packet sequence to a RIFT-owned output buffer only when KGSL reports Adreno 840 chip ID 0x44050A31, waits for memory writes and the KGSL timestamp, then invalidates and verifies CPU readback. This is a command-processor memory-write smoke test, not a shader/draw/compute workload.
- optional GPUMEM_GET_INFO verification after CPU mapping, with a compatibility fallback for kernels that lack that query.

The submission adapter forwards RIFT-owned command buffers to the KGSL kernel. It treats OnePlus KGSL EPROTO as an accepted-but-context-faulted submission, retains all referenced allocations, and waits for the returned timestamp rather than incorrectly releasing resources or retrying through the legacy ioctl. The PM4 generator is currently limited to Type-7 CP_NOP, CP_MEM_WRITE and CP_WAIT_MEM_WRITES packets. The probe's strict smoke-stream validator accepts only this exact three-packet sequence in that order, rejects other packet opcodes and verifies that the CP_MEM_WRITE 32-bit target is fully inside the RIFT-owned output allocation; this is not a general graphics/compute packet generator or Adreno shader-ISA compiler. The submission adapter performs no implicit cache clean. Callers must invoke sync_to_gpu() for every CPU-written command/resource range before submission, and sync_from_gpu() for GPU-written ranges only after the relevant timestamp retires. This avoids cleaning stale CPU cache lines over newer GPU output. The Android probe explicitly syncs its output buffer and command buffer before submission, then invalidates the output range after the CP_WAIT_MEM_WRITES packet and KGSL timestamp complete. The Android probe now builds a seven-dword stream containing CP_NOP, CP_MEM_WRITE and CP_WAIT_MEM_WRITES to a dedicated RIFT-owned output buffer, supplies that output buffer in the KGSL memory list, and records packet construction, submission, timestamp retirement and readback separately. The CPU-written command buffer is explicitly cache-cleaned before KGSL submission; the report records whether that sync succeeded. This establishes only a minimal command-processor write/readback path if the device report passes; it does not prove shader execution, draw/compute support, or native ISA codegen. Successful submissions retain shared buffer-allocation lifetimes inside the KGSL context until a wait for the corresponding or later timestamp completes. The in-flight queue is bounded at 128 submissions and applies backpressure by retiring the oldest timestamp before accepting more work. If the context destructor cannot confirm retirement, it transfers the KGSL context ID, file descriptor and allocation leases into a quarantine node preallocated before context creation, then keeps it alive until process exit; it does not issue DRAWCTXT_DESTROY or close the descriptor while GPU retirement is unknown. Explicit context destruction drains the latest pending timestamp first. CPU reads still require a completed timestamp followed by cache invalidation. Vulkan probes must use buffers and shaders owned by the RIFT app, not game-owned data.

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

The product target is a complete Vulkan ICD, not merely a Vulkan layer. A layer is not an acceptable substitute for the full-driver package contracts used by the selected driver managers.

- Peanuts Native requires an Android ARM64/Bionic custom-driver ZIP with root-level AdrenoTools-style meta.json and its libraryName ELF.
- DroidDeck requires separate Android Bionic and Linux ARM64/glibc builds, platform-specific metadata/WSI and the bundle manifest.json. Do not claim DroidDeck support from the Android library alone.
- GameHub has no verified public arbitrary ZIP-import contract. Do not claim compatibility until the exact GameHub version loads the RIFT shared library in its real driver path and reports the custom ICD active.
- Probe APKs are internal QA only, never release products or driver packages.
- Do not implement NPU/QNN/HTP support until one of the named hosts exposes a verified invocation/import path. No speculative accelerator framework.
- CPU guest translation is explicitly out of scope; leave FEX/Box64/Cross86 and host-native paths untouched.

Every release gate must test package structure, ARM64 ELF type, correct Android Bionic versus Linux glibc dependencies, loader negotiation, vkCreateInstance, physical-device enumeration, required host extensions, and the target host graphics self-test before the artifact is called usable.

 
## Android ICD proxy product gate

The first host-consumable artifact is an Android ARM64 Vulkan ICD proxy for Peanuts Native's AdrenoTools ZIP contract, including the exact NDK libc++_shared.so dependency. It is not a standalone native Adreno machine-code driver: it loads the Qualcomm vendor ICD in the host's linker namespace and forwards Vulkan operations. The initial optimization may elide only consecutive identical vkCmdBindPipeline calls within the same tracked command buffer. State is reset on begin/reset/free/pool reset/pool destroy, invalidated after secondary-command execution, and invalidated when a referenced pipeline is destroyed. Unknown command buffers must always fall back to the original downstream function or fail ICD initialization; never silently drop a command.

Do not call this proxy a fully independent hardware backend. Package it only as a clearly described RIFT proxy ICD. Peanuts acceptance requires a successful driver load, Vulkan 1.3 readiness and Graphics self-test on-device. DroidDeck requires an Android Bionic part and a separate Linux glibc ICD before a combined manifest bundle is delivered. GameHub compatibility remains unverified until the exact host loads the library. Never claim host compatibility from an ELF build alone.
