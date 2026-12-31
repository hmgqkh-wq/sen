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
