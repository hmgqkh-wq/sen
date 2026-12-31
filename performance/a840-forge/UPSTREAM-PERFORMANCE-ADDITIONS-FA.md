## A840 FORGE functional compiler and graphics changes

- Adds NIR branch-store forwarding for matching full-width SSBO/global stores at
  the ends of both arms of an if, when a matching load is reached before any
  intervening memory write. Volatile/coherent and partial stores are excluded;
  unknown memory effects act as barriers. The IR3 hook is in compute/kernel
  lowering after runtime loop unroll. Based on Joonhoe Kim's MIT-licensed
  Adreno 8xx patches 0026/0027 (6 October 2026).
- Adds the A8XX per-MRT LRZ color component mask and A8XX resolve control
  preamble bit, following the tested A8XX adaptations in Banners-Turnip /
  Droid-Deck. The SP hysteresis experiment is intentionally excluded because
  its own source notes a measured regression in one scene.
- The gen8-universal-plus patch already has the mixed 32-bit subgroup-shuffle
  lowering; it is not duplicated.
- Build/cache identity now hashes the complete A840 source-transform bundle,
  not just the base variant patch. This avoids stale shader-cache fingerprints
  when any of these add-ons change.

These are functional source changes, not claims of a universal frame-rate gain.
Device-level A/B is still required for game-specific performance conclusions.

- Adds an A840-only IR3 register-allocation pressure target for compute shaders.
  When the independent occupancy limit equals hardware max_waves, the allocator
  may target twice that wave count, encouraging lower register pressure while
  leaving the real work-group limit and kernel shaders intact. The source idea
  comes from Joonhoe Kim's A8xx patch 0024. Its reported depthwise-convolution
  and N-body timings are external research results, not measurements of this
  branch or the OnePlus 15.

- Disables the scalar ALU only in the exact three-slice A840 device profile,
  following Joonhoe Kim's A840 microbenchmarks. The two-slice A840 profile and
  all other GPUs keep their original capability setting.
- Makes Turnip's compute workgroup rasterization linear only for chip ID
  0xffff44050A31 by setting WGE tile dimensions to zero. Other A8xx devices
  preserve the original 4-wide/tile-height launch order.
- The upstream register-allocation wave-target experiment was evaluated
  but is not enabled in the active build. Its reference rationale assumes a
  16-wave independent limit, while this pinned A840 profile already reports
  max_waves=32; blindly doubling it to 64 would not reproduce the reference
  change and could over-constrain register allocation. The local script and
  tests remain research-only pending occupancy/spill measurements.

- Integrates affine integer-multiply loop strength reduction in NIR, restricted
  to the exact A840 Vulkan compute stage and run before loop unrolling. It
  converts supported loop-invariant multiply patterns into loop-carried
  additions. The upstream A840 convolution timing is a research result, not a
  measurement of this Turnip build or the OnePlus 15.

- Sets NIR's aggressive loop-unroll budget to 128 only for chip ID
  0xffff44050A31. The upstream A840 tiled-GEMM result (101 to 285 GFLOPS) is
  not a measurement of this driver; shader size, register pressure and compile
  latency must be checked on actual games.

- Enables linear work-item dispatch only for exact A840 compute shaders that
  use shared memory and do not require quad derivative groups. This is distinct
  from linearizing workgroup raster order. The upstream A840 GEMM timing is
  external research, not a measurement of this Turnip build or the phone.
