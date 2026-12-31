# RIFT KGSL Feasibility Probe

The Android probe is a diagnostic app for the RIFT A840 development project.
It is not a Vulkan driver, Vulkan ICD, renderer, or performance benchmark.

## Version 0.2.0

On arm64-v8a Android, the native probe:

1. Opens `/dev/kgsl-3d0` with `O_RDWR | O_CLOEXEC`.
2. Issues the read-only `IOCTL_KGSL_DEVICE_GETPROPERTY` request for
   `KGSL_PROP_DEVICE_INFO`.
3. Closes the file descriptor and returns a small JSON report.

The report includes device ID, chip ID, GPU ID, MMU state, and GMEM metadata
when the kernel driver allows the query. It distinguishes node-open failures
from unsupported ioctls and other query errors.

## Safety and scope

The probe does not create a KGSL GPU context, allocate GPU memory, submit
command buffers, create a Vulkan instance/device, or load a graphics driver.
A successful device-info query establishes only that this diagnostic ioctl
is available to the app process. It does not establish that RIFT can execute
GPU work or that a custom driver can be loaded by a target game host.

The APK is arm64-v8a only. Its device-side result must be collected from the
target phone; a successful CI build is not hardware validation.

## Report schema

The JSON schema is `rift-kgsl-feasibility-v2`.

- `node_opened`: whether the KGSL device node was opened.
- `device_info_available`: whether the device-info ioctl succeeded.
- `device_id`, `chip_id`, `gpu_id`: fields returned by the kernel UAPI.
- `mmu_enabled`: the kernel-reported MMU flag.
- `gmem_gpu_baseaddr`, `gmem_size_bytes`: kernel-reported GMEM metadata.
- `status`, `errno`: outcome and OS error information.

No FPS, rendering correctness, GPU command execution, or Vulkan support is
measured by this probe.
