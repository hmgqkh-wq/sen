# RIFT KGSL Feasibility Probe

This arm64-v8a Android app performs a bounded KGSL resource-lifecycle check.
It is a diagnostic only, not a Vulkan ICD, renderer, or performance benchmark.

## Probe v3 operations

1. Open /dev/kgsl-3d0 with O_RDWR | O_CLOEXEC.
2. Read KGSL_PROP_DEVICE_INFO and optionally query the KGSL version.
3. Create one empty context tagged as Vulkan, with KGSL_CONTEXT_PREAMBLE
   and KGSL_CONTEXT_NO_GMEM_ALLOC, then destroy it immediately.
4. Allocate one 4 KiB GPU-memory object using the allocation-ID UAPI, capture
   the returned metadata, and free it by allocation ID.
5. Close the device descriptor.

The report separates context creation/destruction from memory allocation/free.
The context flags reflect the KGSL UAPI contract used by current Adreno kernels;
they do not request GPU command execution. Kernel implementations and firmware
branches can differ, so actual operation success must be measured on-device.

## Strict limits

The probe does not mmap or write the allocation, submit command buffers, create
a Vulkan instance/device, or load a graphics driver. A successful context and
memory lifecycle proves only that these bounded KGSL operations are allowed to
this app process. It does not prove command submission, synchronization,
Vulkan ICD loading, or in-game performance.

CI success means only that the APK compiled. The phone must run the probe to
provide hardware evidence.

## JSON schema

rift-kgsl-feasibility-v3 includes node/device info, an optional driver version,
context flags and context lifecycle status, and the 4 KiB allocation lifecycle.
GPU command submission, memory mapping/writes, Vulkan instance creation, and
Vulkan device creation are explicitly reported as false.


## Vulkan Compute + GPU Timing Probe v0.5.0

The probe performs one unmeasured warm-up dispatch followed by a bounded batch of 64 fixed dispatches writing only to its own 4-byte buffer. When the selected queue exposes timestamp support, a Vulkan timestamp query reports GPU elapsed ticks and nanoseconds around the batch. This validates dispatch timing instrumentation and dispatch-batch overhead only; it is not an ALU-throughput, memory-bandwidth, game-FPS, or Turnip-specific benchmark.


## RIFT-generated serial integer-chain benchmark v0.8.0

The compiler probe now generates a 192-operation dependent u32 chain in RIFT IR
(64 groups of multiply, add, xor), optimizes it, and emits a Vulkan 1.1 compute
shader. The shader reads its initial value (17) from the app-owned 4-byte
StorageBuffer, evaluates the chain, and writes the result back to that buffer.
This dynamic input prevents the driver from reducing the entire chain to a
compile-time constant.

One warm-up dispatch is followed by 64 timestamped dispatches. A dependency
barrier between dispatches makes each invocation consume the preceding output.
The CPU oracle independently calculates the final value across all 65
dispatches; readback must match before the report is marked verified.

The benchmark reports source-IR integer operation counts, timestamp duration,
shader-input upload/flush status, and dispatch count. Its timestamp scope includes
the 64 dispatches, storage-buffer read/write operations, inter-dispatch barriers,
and the final shader-to-host visibility dependency. It is a single-invocation
serial dependency-chain latency microbenchmark,
not parallel ALU throughput, memory bandwidth, game FPS, or a claim of Adreno
native-code generation. Vulkan still executes SPIR-V through the system driver.


## RIFT-generated parallel ALU invocation benchmark v0.9.0

The Android app adds a fourth action for a parallel RIFT-generated workload.
RIFT builds a scalar 192-operation u32 dependency chain in IR, optimizes it,
and emits a Vulkan 1.1 compute module with a runtime StorageBuffer array.
The wrapper uses GlobalInvocationId.x so every invocation reads and writes
exactly one distinct u32 array element.

The current bounded configuration runs 4096 independent invocations in
64 workgroups of 64 lanes, with one warm-up dispatch and eight timed dispatches.
Input elements use a deterministic index-derived u32 pattern. A CPU oracle
applies the same 192-operation chain across all nine dispatches and verifies
every output element, not just the first one.

The report includes elapsed GPU timestamp time and the derived source-IR
integer-operation rate. This rate is a source-level workload metric, not a
count or throughput claim for native GPU machine instructions. The timed scope
includes per-invocation StorageBuffer reads and writes, inter-dispatch
dependencies, and final shader-to-host visibility. It is a useful parallel
compute-throughput proxy, but not a pure ALU-only result, memory-bandwidth
benchmark, game-FPS result, or proof of native Adreno code generation.
Vulkan still executes SPIR-V through the Android system driver.


## RIFT v0.10.0 — repeated parallel ALU measurement

The parallel benchmark now records five independent timestamp samples. Each
sample contains eight dependent dispatches over the 4096-element app-owned
StorageBuffer. Seven compute-to-compute barriers remain inside each sample so
each dispatch consumes the previous dispatch's output. A compute dependency
between samples preserves correctness but is intentionally outside both
neighboring timestamp intervals. The final shader-to-host visibility barrier
is also outside the parallel sample intervals.

The JSON report provides all five GPU durations, their minimum, median and
maximum, their sum, and two explicitly labelled source-IR throughput rates:
the median-sample rate and the aggregate rate across all five samples. The
sample median is the primary comparison metric. The aggregate rate helps
expose dispersion and is not a native instruction throughput figure.

A run executes one warm-up plus 40 timed dispatches. The CPU oracle verifies
all 4096 output elements after all 41 dispatches. The reported rate remains a
source-IR workload metric: it is not native GPU instruction throughput, a
pure ALU-only result, memory bandwidth, or game FPS. StorageBuffer traffic and
the seven within-sample barriers remain in each measured interval.


## RIFT v0.11.0 — optional Vulkan pipeline executable introspection

For RIFT-generated compute workloads, the probe now checks whether the selected
physical device advertises `VK_KHR_pipeline_executable_properties` and whether
the `pipelineExecutableInfo` feature is supported. The extension and feature
are enabled only when both checks pass.

When available, the app builds a separate capture-only duplicate of the
benchmark compute pipeline with executable-statistics and internal-
representations capture flags. It queries executable names, descriptions,
shader-stage masks, subgroup sizes, supported statistics, and internal
representation metadata. Text representations are returned as bounded previews (up to 8 KiB). Total
capture is capped at 512 KiB and Base64 export at 256 KiB; retrieved text and
binary payloads are included in the JSON report with explicit exported-byte
and truncation fields. The offline tool
`tools/extract_pipeline_representations.py` can write these opaque payloads to
files and produce a provenance manifest. It does not identify a payload as
native Adreno ISA and its outputs are not runtime inputs.

The diagnostic pipeline is never submitted and never used for GPU timing. The
original pipeline remains the only pipeline in the benchmark command buffer.
Unsupported extensions, missing function pointers, or diagnostic-pipeline
creation/query failures are reported independently and do not abort the
ordinary compute benchmark.

Vulkan permits implementations to expose compiler statistics and internal
representations such as intermediate compiler IR, final shader assembly, or
opaque binary data, but the names, content, and availability are implementation-
dependent. A reported representation is not assumed to be native Adreno
machine code unless its contents and semantics establish that. A device that
does not support this extension remains fully usable with the existing
correctness and timing probes.


## Driver capability discovery and AMD shader-info probe v0.12.0

The parallel RIFT probe now records the complete device-extension inventory
(name and specification version), core compute limits, and Vulkan subgroup
properties (size, supported shader stages, and supported operation classes).
This makes vendor and optional extension exposure measurable on the actual
Android driver instead of inferring it from the advertised Vulkan API version.

If the device advertises `VK_AMD_shader_info`, the probe enables that extension
and independently requests compute-shader resource statistics, opaque binary
information, and human-readable disassembly for the original benchmark
pipeline. Each information type is optional and is reported independently:
unsupported query types do not abort benchmark execution. Captured payloads
are bounded to 512 KiB; the JSON includes at most 128 bytes of binary hex and
an 8 KiB disassembly preview. The extension's binary format and disassembly
syntax are implementation-defined, so neither is automatically labelled
native Adreno machine code.

The existing `VK_KHR_pipeline_executable_properties` capture pipeline remains
separate and is never submitted or timed. AMD shader-info queries inspect the
already-created benchmark pipeline but do not modify its flags or command
stream. The timing pipeline and the correctness oracle are unchanged.

A reported zero in a driver-specific instruction statistic is not interpreted
as proof that a corresponding SPIR-V memory operation disappeared. Compare
driver statistics with the emitted SPIR-V and independently validated
readback; investigate inconsistencies with purpose-built control shaders.


## RIFT v0.13.0 — subgroup-size and integer dot-product capability discovery

The runtime capability report now includes Vulkan 1.3 subgroup-size-control
properties and feature flags when available through core Vulkan 1.3 or
`VK_EXT_subgroup_size_control`: minimum and maximum subgroup size,
maximum compute workgroup subgroups, required-size shader stages,
`subgroupSizeControl`, and `computeFullSubgroups`.

It also queries shader integer dot-product support when available through
core Vulkan 1.3 or `VK_KHR_shader_integer_dot_product`. The report distinguishes
the general `shaderIntegerDotProduct` feature from per-format accelerated
capabilities, including signed, unsigned and mixed 8-bit, packed 4x8-bit and
16-bit operations. Discovery does not enable these features or modify the
benchmark shader. Enabling a discovered feature for an actual shader pipeline
will be a separate opt-in experiment with correctness validation.

The AMD shader-info compile-time member name was aligned with the Vulkan NDK
header: `scratchMemUsageInBytes`. AMD binary, disassembly and statistics query
types remain optional and driver-defined; lack of support does not invalidate
the existing compute correctness benchmark.


## RIFT v0.14.0 — required subgroup-size control sweep

The probe now requests the loader's highest supported Vulkan instance API
version up to 1.3, rather than advertising Vulkan 1.1 while querying Vulkan
1.3 core properties. Core-version functionality is used only when both the
loader/instance and selected physical device support that version.

When `subgroupSizeControl` is supported and compute appears in
`requiredSubgroupSizeStages`, RIFT creates separate compute pipelines with
required subgroup sizes from the device's reported power-of-two range.
Candidates must divide the 64-invocation workgroup and satisfy
`maxComputeWorkgroupSubgroups`. The `computeFullSubgroups` feature and
pipeline-stage flag are enabled only when supported.

The original default-size pipeline and its five baseline timestamp samples
remain unchanged. Each successfully-created required-size variant then gets
one warm-up dispatch and five separate eight-dispatch samples with independent
query pairs. The final readback is checked against the CPU oracle after the
baseline and all variants. The integer-chain transform is bijective over u32
(odd multiply, addition, xor), so an incorrect intermediate result cannot be
repaired by a later variant's same transform.

The report keeps baseline timings separate from per-size timings and includes
the pipeline creation status for every requested size. Unsupported devices
skip this sweep without aborting the baseline benchmark. Host fence-wait time
includes all sweep work; baseline GPU timestamp intervals remain isolated.


## RIFT v0.15.0 — independent StorageBuffer read/write control

The parallel ALU diagnostic now emits two distinct StorageBuffer variables:
set 0/binding 0 is read-only and set 0/binding 1 is write-only. The Android
probe backs those descriptors with separate VkBuffer objects and separate
VkDeviceMemory allocations. Two descriptor sets reverse the bindings so
successive dispatches ping-pong between the allocations; the original
41-dispatch dependency chain is preserved, including across subgroup-size
variants. Every final output word is checked against the CPU oracle.

This control investigates the Adreno executable statistic that reported zero
memory-read instructions for a shader consuming dynamic StorageBuffer input.
The benchmark keeps the arithmetic chain, 4096 independent invocations,
64-lane workgroups, dispatch schedule, barriers and timestamp sample windows.
The report includes the final output allocation and host-visibility results.

The split-buffer mode is specific to the parallel diagnostic; the original
single-buffer emitter behavior remains the default API behavior for other
callers.


## RIFT v0.16.0 — avoid redundant default subgroup pipelines

The required-size sweep now excludes the subgroup size already used by the
baseline pipeline. This avoids compiling and running a duplicate pipeline
when the device exposes no alternative subgroup size. The JSON reports the
baseline subgroup size, the supported minimum and maximum, the number of
distinct alternate candidates, and whether no alternate size is available.
A device reporting min=max=default (as this Adreno 840 does) will correctly
report zero sweep variants; the baseline benchmark and correctness checks
continue normally.


## RIFT v0.17.0 — packed unsigned 4x8 integer dot-product probe

A separate Android action builds a RIFT GraphFunction with 64 independent
`dot_u8x4_unsigned` operations and a balanced reduction and emits SPIR-V `OpUDotKHR` using the packed
4x8-bit format. The feature is enabled only through the reported
`shaderIntegerDotProduct` support, and the benchmark is skipped with an
explicit status when packed unsigned acceleration is not advertised.

The workload processes 4096 independent input words in 64-lane workgroups,
with one warm-up dispatch and five samples of eight timed dispatches. Input
and output use separate StorageBuffers with ping-pong descriptor sets. The
CPU oracle independently evaluates every packed byte-lane multiply and sum
for every dispatch, then verifies every final output word. The report
separately labels dot-product count and derives a packed-operation rate from
GPU timestamps; this is not a native machine-instruction rate or game FPS.

Subgroup-size variants are intentionally not run for this dot-product chain:
packed dot product is not bijective, so a final-only oracle would not prove
that each intermediate subgroup variant preserved the exact output.


### Benchmark shape refinement

The packed-dot workload evaluates 64 independent `OpUDotKHR` operations per
invocation using deterministic, distinct packed weights. A balanced reduction
tree combines their results, exposing instruction-level parallelism instead
of serializing every dot operation into one dependency chain. Its report
counts UDOT operations separately from reduction adds and derives UDOT/s from
the timestamp sample; it does not call that rate native instruction throughput.


## RIFT v0.18.0 — correct the packed-dot CPU verification oracle

The v0.17 packed-dot shader performs one parallel fan-out of 64 independent
`OpUDotKHR` operations per invocation and combines them with 63 reduction
adds. The previous CPU oracle accidentally repeated this entire fan-out 64
times per dispatch, modeling a serial chain that the shader did not execute.
The oracle now evaluates exactly one fan-out/reduction per dispatch, matching
the emitted GraphFunction. The JSON report labels this verification model
explicitly. Shader generation, buffers, dispatch count, barriers, and timestamp
windows are unchanged. This correction fixes validation semantics; it is not
a GPU performance optimization.


## RIFT v0.19.0 — scalar reference for packed UDOT comparison

A second 4096-invocation benchmark computes the same 64 unsigned packed-u8x4
dot products and balanced 63-add reduction as the UDOT test, using a scalar
reference lowering. Each scalar dot expands to six logical right shifts,
eight byte masks, four ordinary 32-bit multiplies and three additions. The
64-dot workload therefore emits 1407 scalar integer SPIR-V operations per
invocation including the reduction tree, compared with 127 packed UDOT plus
reduction operations.

The scalar reference uses the same deterministic input words, 64 packed
weights, workgroup size, separate input/output StorageBuffers, ping-pong
descriptor sets, 41-dispatch schedule, barriers, timestamp windows and CPU
oracle as the UDOT path. It does not enable VK_KHR_shader_integer_dot_product.
Compare GPU timestamp medians, not host fence-wait time or source-IR operation-rate
estimates. No game preconditioning is required; ordinary phone use, GPU clocks,
power state and background activity may vary and should be treated as recorded
context rather than forced into one prescribed starting condition.


## RIFT v0.20.0 — paired packed-UDOT versus scalar comparison

The Android app adds one combined comparison action. It executes four bounded
benchmark runs in balanced ABBA order: packed UDOT, scalar reference, scalar
reference, packed UDOT. Each run uses the same deterministic 4096-word input,
64-dot fan-out/reduction, 64-lane workgroups, separate app-owned input/output
StorageBuffers, one warm-up dispatch, and five timestamp samples of eight timed
dispatches. Each algorithm therefore contributes ten raw GPU timestamp samples.

Each run creates a fresh Vulkan instance/device and pipeline on the same selected
physical GPU. The report checks that vendor, device, driver, API and timestamp
period remain consistent across all four runs; it also requires every run's
4096-element readback to match the CPU oracle and requires the two algorithms'
CPU oracle outputs to match. The aggregate comparison is marked valid only when
all four runs pass these checks and packed-dot acceleration is enabled only for
UDOT. Per-run results include bounded pipeline-executable statistics.

The ABBA order reduces simple first-versus-last ordering bias, but it does not
eliminate clock, power, foreground-activity, or driver-scheduling variation.
No forced game preconditioning is required. Timestamp windows include eight
dispatches and their seven internal compute dependencies; they exclude pipeline
creation, sample-boundary dependencies, host readback, and host fence-wait time.
This remains a compute microbenchmark, not game FPS or native instruction
throughput.


## RIFT v0.21.0 — direct KGSL command-processor smoke test

The KGSL action is gated to the exact Adreno 840 chip ID. It builds a
seven-dword Gen8 Type-7 stream containing exactly three packets in order:
`CP_NOP`, `CP_MEM_WRITE`, and `CP_WAIT_MEM_WRITES`. The output address is
taken from a RIFT-owned KGSL allocation; the strict validator rejects other
packet sequences and writes that fall outside that allocation.

The runtime submits the command buffer through `KGSL_SUBMIT_COMMANDS`, with
the output allocation declared in the KGSL memory list. It retains the command
and output allocations until the returned context timestamp retires, then
invalidates the output range and checks the value against the sentinel.
The JSON separates packet construction, validation, submission acceptance,
context-faulted acceptance, timestamp retirement, cache invalidation, and
readback match.

This is only a command-processor and GPU-memory write/readback smoke test. It
does not compile or execute a shader, create a Vulkan device, issue a draw or
dispatch, or measure game performance. CI success proves compilation and
host-side checks, not hardware execution on the phone.


### Explicit CPU/GPU cache ownership in v0.21.1

`KgslContext::submit` does not implicitly clean every allocation in its
memory list. Callers must invoke `sync_to_gpu` for the CPU-written ranges of
command and resource buffers before submission. After the completion timestamp
retires, callers must invoke `sync_from_gpu` on GPU-written ranges before
CPU readback. This avoids cleaning stale CPU cache lines over newer GPU output.


## Offline reference extraction

After exporting the probe JSON from the app, extract any returned KHR pipeline
executable payloads on a development machine from the repository root:

```sh
python3 tools/extract_pipeline_representations.py probe-report.json --out ./rift-reference
```

The output directory contains the exact RIFT-emitted `.spv` module paired
with the capture, numbered vendor `.bin`/`.txt` representations, and a
`manifest.json` with JSON pointers, byte counts, truncation flags and SHA-256
for every extracted file. The extractor intentionally labels every payload
as an opaque vendor internal representation; it does not claim that a binary
payload is native Adreno ISA. The extractor is an offline research utility,
not a library or tool required by the shipped RIFT runtime.


### EPROTO and device-kernel identity in v0.21.2

The report records the running kernel's `uname` identity (`sysname`,
`release`, `version`, `machine`) so KGSL behavior can be matched against
the exact vendor source branch instead of inferred from the phone model alone.

`kgsl_drawobj_accepted` means the KGSL ioctl transferred ownership of the
draw object to the driver's software dispatch/retirement path. A context-faulted
`EPROTO` can satisfy this condition while the hardware command processor skips
the workload. `kgsl_timestamp_wait_succeeded` records only that the KGSL
timestamp wait completed. The sentinel readback match is the evidence that the
CP memory-write packet actually executed.


## RIFT v0.21.6 — one-shot device characterization

The probe UI is consolidated into one action and one combined JSON report.
It gathers, in a fixed sequence:

1. Direct KGSL device/kernel identity, firmware and memory/context/submission
   information, including the bounded command-processor readback smoke test.
2. A baseline Vulkan compute execution and its timestamp/readback results.
3. A RIFT-generated serial shader run with SPIR-V, device capabilities,
   pipeline statistics and any implementation-exposed internal representations.
4. A RIFT-generated parallel ALU/StorageBuffer run with full output verification,
   subgroup information and the same compiler-introspection path.

The report also records Android build/ABI identity, processor count, available
thermal status and battery temperature, plus best-effort reads of known KGSL
sysfs clock nodes. Permission-denied or missing sysfs values are explicitly
reported as unavailable; the app does not request root or special permissions.

Run the single characterization button once, then use **Copy full report**.
The UDOT paired-comparison action is intentionally not repeated in this
characterization because previous verified paired reports already establish
that microbenchmark path. This consolidated report is intended to provide the
device/kernel/runtime/compiler evidence needed for the next implementation
stage without asking the user to run individual probe buttons again.

The report is not a claim that RIFT already has a standalone native Adreno
shader backend. New backend code still needs one targeted device execution
check when that feature is first delivered.


## RIFT v0.21.7 — optional KHR pipeline-binary capture

When the device advertises `VK_KHR_pipeline_binary`, the one-shot probe
queries the extension feature and cache properties, enables it only when the
feature and required dependency are available, and dynamically loads its
device functions. For each RIFT-generated compute pipeline, it requests a
pipeline key, creates an offline `VkPipelineBinaryKHR` object through the
generic pipeline-create-info path, and queries the associated binary data.

Capture is bounded to 256 KiB per pipeline. The report includes extension
and feature status, dependency availability, result codes, key bytes,
reported payload size, truncation status and Base64 payload when available.
The captured handle is destroyed during normal cleanup. The benchmark pipeline
and command stream are unchanged; captured data is never submitted or timed.

`VK_KHR_pipeline_binary` is a pipeline-cache interface. Returned bytes are
implementation- and driver-specific opaque pipeline data, not a standardized
shader ISA or disassembly. The probe therefore labels the payload as opaque,
does not feed it into the KGSL runtime, and does not infer that it contains
native Adreno instructions. Unsupported or incomplete capture is non-fatal
to the existing correctness and timing probes.


## RIFT v0.21.8 — capture binaries from the executed pipeline

The pipeline-binary path now follows the Vulkan capture-data contract instead
of probing the driver's optional internal cache. When supported, the actual
benchmark compute pipeline is created with
`VK_PIPELINE_CREATE_2_CAPTURE_DATA_BIT_KHR`. After creation,
`vkCreatePipelineBinariesKHR` receives that pipeline handle, and the probe
enumerates all returned binary handles before querying each binary's key and
data. It no longer treats a cache miss as a failure to capture the compiled
pipeline.

The capture is bounded to 16 handles and 256 KiB of exported data in total.
Each binary has independent size/data result codes and truncation metadata.
Captured handles are destroyed before the parent pipeline. The binary-capture
pipeline is still the exact pipeline used by the benchmark; extraction is
post-creation and no capture pipeline is submitted or timed.

This provides a reliable driver-export path for further investigation, but
the returned binary bytes remain implementation-specific. They are not assumed
to be disassembled native Adreno ISA and are not passed to KGSL.


## RIFT v0.21.9 — enforce pipeline-binary extension dependencies

The Vulkan instance now requests API 1.4 when the loader supports it; otherwise
the ordinary probes continue at the highest supported level up to 1.3. The
optional pipeline-binary capture is enabled only when the physical device also
supports Vulkan 1.4, advertises `VK_KHR_extended_flags` and
`VK_KHR_pipeline_binary`, and reports the required extended-flags,
Maintenance5 and pipeline-binary features as supported. The extension and
feature chain is enabled together. When any dependency is absent, capture is
skipped without affecting the ordinary benchmark.

The benchmark pipeline remains unmodified and is the only pipeline submitted
or timed. A separate duplicate with the same shader, stage and layout is
created with `VK_PIPELINE_CREATE_2_CAPTURE_DATA_BIT_KHR`; only this duplicate
is passed to the pipeline-binary extraction path and it is never submitted.
The captured objects are driver-specific opaque pipeline data, not assumed
native Adreno ISA or runtime inputs.
