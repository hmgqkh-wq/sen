#include "rift/spirv/a840_candidate.hpp"

#include <utility>

namespace rift::spirv {

A840SpirvScalarCandidateResult
compile_a840_scalar_alu_candidate_from_spirv(
    const std::span<const std::uint32_t> words,
    const std::string_view function_name,
    const backend::A840ScalarCompileOptions& options) {
    A840SpirvScalarCandidateResult result;
    LoweringResult lowered = lower_scalar_function(words, function_name);
    result.lowering_diagnostics = std::move(lowered.diagnostics);
    if (!lowered.success) return result;

    result.lowering_succeeded = true;
    result.candidate =
        backend::compile_a840_scalar_alu_candidate(lowered.function, options);
    result.success = result.candidate.success;
    return result;
}

} // namespace rift::spirv
