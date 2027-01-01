#pragma once

#include "rift/backend/a840_scalar_backend.hpp"
#include "rift/spirv/lower.hpp"

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace rift::spirv {

struct A840SpirvScalarCandidateResult final {
    bool success{false};
    bool lowering_succeeded{false};
    backend::A840ScalarCompileResult candidate;
    std::vector<LoweringDiagnostic> lowering_diagnostics;
};

// Connects the strict single-block scalar SPIR-V importer to the offline A840
// Cat2 candidate compiler. This never produces a complete shader, Vulkan
// pipeline, or device-executable binary.
[[nodiscard]] A840SpirvScalarCandidateResult
compile_a840_scalar_alu_candidate_from_spirv(
    std::span<const std::uint32_t> words,
    std::string_view function_name,
    const backend::A840ScalarCompileOptions& options);

} // namespace rift::spirv
