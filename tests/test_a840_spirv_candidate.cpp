#include "test_support.hpp"

#include "rift/spirv/a840_candidate.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

#include <spirv-tools/libspirv.hpp>

namespace {

constexpr std::string_view kCat2CandidateModule = R"(
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main"
OpExecutionMode %main LocalSize 1 1 1
OpName %main "main"
OpName %calc "calc"
%void = OpTypeVoid
%u32 = OpTypeInt 32 0
%void_fn = OpTypeFunction %void
%calc_fn = OpTypeFunction %u32 %u32 %u32
%main = OpFunction %void None %void_fn
%main_label = OpLabel
OpReturn
OpFunctionEnd
%calc = OpFunction %u32 None %calc_fn
%a = OpFunctionParameter %u32
%b = OpFunctionParameter %u32
%calc_label = OpLabel
%sum = OpIAdd %u32 %a %b
%xor = OpBitwiseXor %u32 %sum %b
OpReturnValue %xor
OpFunctionEnd
)";

constexpr std::string_view kUnsupportedMultiplyModule = R"(
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main"
OpExecutionMode %main LocalSize 1 1 1
OpName %main "main"
OpName %calc "calc"
%void = OpTypeVoid
%u32 = OpTypeInt 32 0
%void_fn = OpTypeFunction %void
%calc_fn = OpTypeFunction %u32 %u32 %u32
%main = OpFunction %void None %void_fn
%main_label = OpLabel
OpReturn
OpFunctionEnd
%calc = OpFunction %u32 None %calc_fn
%a = OpFunctionParameter %u32
%b = OpFunctionParameter %u32
%calc_label = OpLabel
%product = OpIMul %u32 %a %b
OpReturnValue %product
OpFunctionEnd
)";

std::vector<std::uint32_t> assemble(const std::string_view source) {
    spvtools::SpirvTools tools(SPV_ENV_VULKAN_1_4);
    std::vector<std::uint32_t> words;
    if (!tools.Assemble(source.data(), source.size(), &words)) return {};
    return words;
}

} // namespace

RIFT_TEST(test_a840_spirv_frontend_emits_strict_cat2_candidate) {
    const auto words = assemble(kCat2CandidateModule);
    RIFT_CHECK(!words.empty());

    const rift::backend::A840ScalarCompileOptions options{
        rift::platform::kAdreno840ChipId, 8U};
    const auto result =
        rift::spirv::compile_a840_scalar_alu_candidate_from_spirv(
            words, "calc", options);

    RIFT_CHECK(result.success);
    RIFT_CHECK(result.lowering_succeeded);
    RIFT_CHECK(result.lowering_diagnostics.empty());
    RIFT_CHECK(result.candidate.success);
    RIFT_CHECK(result.candidate.candidate_only);
    RIFT_CHECK(!result.candidate.complete_shader);
    RIFT_CHECK(!result.candidate.device_executable);
    RIFT_CHECK(result.candidate.instruction_words.size() == 2U);

    const auto add =
        rift::backend::decode_a840_cat2(result.candidate.instruction_words[0U]);
    const auto bit_xor =
        rift::backend::decode_a840_cat2(result.candidate.instruction_words[1U]);
    RIFT_CHECK(add.has_value());
    RIFT_CHECK(bit_xor.has_value());
    RIFT_CHECK(add->opcode == rift::backend::A840Cat2Opcode::add_u);
    RIFT_CHECK(bit_xor->opcode == rift::backend::A840Cat2Opcode::xor_b);
}

RIFT_TEST(test_a840_spirv_frontend_fails_closed_for_unsupported_backend_op) {
    const auto words = assemble(kUnsupportedMultiplyModule);
    RIFT_CHECK(!words.empty());

    const rift::backend::A840ScalarCompileOptions options{
        rift::platform::kAdreno840ChipId, 8U};
    const auto result =
        rift::spirv::compile_a840_scalar_alu_candidate_from_spirv(
            words, "calc", options);

    RIFT_CHECK(!result.success);
    RIFT_CHECK(result.lowering_succeeded);
    RIFT_CHECK(result.lowering_diagnostics.empty());
    RIFT_CHECK(!result.candidate.success);
    RIFT_CHECK(result.candidate.instruction_words.empty());
    RIFT_CHECK(result.candidate.assignments.empty());
    RIFT_CHECK(!result.candidate.diagnostics.empty());
}

RIFT_TEST(test_a840_spirv_frontend_preserves_lowering_failure_diagnostics) {
    const auto words = assemble(kCat2CandidateModule);
    RIFT_CHECK(!words.empty());

    const rift::backend::A840ScalarCompileOptions options{
        rift::platform::kAdreno840ChipId, 8U};
    const auto result =
        rift::spirv::compile_a840_scalar_alu_candidate_from_spirv(
            words, "missing_function", options);

    RIFT_CHECK(!result.success);
    RIFT_CHECK(!result.lowering_succeeded);
    RIFT_CHECK(!result.lowering_diagnostics.empty());
    RIFT_CHECK(result.candidate.instruction_words.empty());
}

RIFT_TEST(test_a840_spirv_frontend_keeps_chip_gate_after_lowering) {
    const auto words = assemble(kCat2CandidateModule);
    RIFT_CHECK(!words.empty());

    const rift::backend::A840ScalarCompileOptions options{
        0x43050A31U, 8U};
    const auto result =
        rift::spirv::compile_a840_scalar_alu_candidate_from_spirv(
            words, "calc", options);

    RIFT_CHECK(!result.success);
    RIFT_CHECK(result.lowering_succeeded);
    RIFT_CHECK(!result.candidate.success);
    RIFT_CHECK(result.candidate.instruction_words.empty());
    RIFT_CHECK(!result.candidate.diagnostics.empty());
}
