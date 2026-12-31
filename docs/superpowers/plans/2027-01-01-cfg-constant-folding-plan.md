# CFG constant-folding implementation plan

1. Add the public `optimize_cfg` API and tests first; prove red behavior for block-layout-independent chains, boolean conditions, phi preservation, f32 preservation and invalid-graph rollback.
2. Implement the exact u32/bool worklist fold; do not rewrite control flow or phi nodes.
3. Run edge-aware DCE after folding and report per-call folded/removed counts.
4. Extend the instrumented SPIR-V fuzzer to execute `optimize_cfg` on each valid lowered CFG and trap on contract failure.
5. Run Host ASan/UBSan, CTest, seeded libFuzzer and Android ARM64 CI; inspect every failure before marking the pass complete.
