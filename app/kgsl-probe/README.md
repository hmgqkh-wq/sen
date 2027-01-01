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
