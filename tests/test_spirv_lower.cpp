#include "rift/platform/paired_benchmark.hpp"
#include "test_support.hpp"

#include "rift/ir/passes.hpp"
#include "rift/spirv/lower.hpp"

#include <bit>
#include <cstdint>
#include <random>
#include <random>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <spirv-tools/libspirv.hpp>

namespace {

constexpr std::string_view kScalarHelperModule = R"(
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
%one = OpConstant %u32 1
%main = OpFunction %void None %void_fn
%main_label = OpLabel
OpReturn
OpFunctionEnd
%calc = OpFunction %u32 None %calc_fn
%a = OpFunctionParameter %u32
%b = OpFunctionParameter %u32
%calc_label = OpLabel
%sum = OpIAdd %u32 %a %b
%scaled = OpIMul %u32 %sum %one
OpReturnValue %scaled
OpFunctionEnd
)";


constexpr std::string_view kAllScalarOpsModule = R"(
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main"
OpExecutionMode %main LocalSize 1 1 1
OpName %main "main"
OpName %calc "all_scalar_ops"
%void = OpTypeVoid
%u32 = OpTypeInt 32 0
%bool = OpTypeBool
%void_fn = OpTypeFunction %void
%calc_fn = OpTypeFunction %u32 %u32 %u32 %bool
%main = OpFunction %void None %void_fn
%main_label = OpLabel
OpReturn
OpFunctionEnd
%calc = OpFunction %u32 None %calc_fn
%a = OpFunctionParameter %u32
%b = OpFunctionParameter %u32
%flag = OpFunctionParameter %bool
%calc_label = OpLabel
%sum = OpIAdd %u32 %a %b
%xor = OpBitwiseXor %u32 %a %b
%and = OpBitwiseAnd %u32 %a %b
%or = OpBitwiseOr %u32 %a %b
%mix0 = OpBitwiseXor %u32 %and %or
%mix = OpBitwiseOr %u32 %mix0 %xor
%eq = OpIEqual %bool %a %b
%lt = OpULessThan %bool %a %b
%both = OpLogicalAnd %bool %flag %eq
%either = OpLogicalOr %bool %flag %lt
%not_flag = OpLogicalNot %bool %flag
%cond0 = OpLogicalOr %bool %both %either
%cond = OpLogicalAnd %bool %cond0 %not_flag
%chosen = OpSelect %u32 %cond %sum %mix
OpReturnValue %chosen
OpFunctionEnd
)";

constexpr std::string_view kFloatHelperModule = R"(
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main"
OpExecutionMode %main LocalSize 1 1 1
OpName %main "main"
OpName %float_calc "float_calc"
%void = OpTypeVoid
%float = OpTypeFloat 32
%void_fn = OpTypeFunction %void
%float_fn = OpTypeFunction %float %float %float
%one = OpConstant %float 1.0
%main = OpFunction %void None %void_fn
%main_label = OpLabel
OpReturn
OpFunctionEnd
%float_calc = OpFunction %float None %float_fn
%a = OpFunctionParameter %float
%b = OpFunctionParameter %float
%float_label = OpLabel
%sum = OpFAdd %float %a %one
%difference = OpFSub %float %sum %b
%product = OpFMul %float %difference %b
%negated = OpFNegate %float %product
%result = OpFAdd %float %negated %a
OpReturnValue %result
OpFunctionEnd
)";

constexpr std::string_view kFloat64HelperModule = R"(
OpCapability Shader
OpCapability Float64
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main"
OpExecutionMode %main LocalSize 1 1 1
OpName %main "main"
OpName %float64_calc "float64_calc"
%void = OpTypeVoid
%double = OpTypeFloat 64
%void_fn = OpTypeFunction %void
%double_fn = OpTypeFunction %double %double %double
%main = OpFunction %void None %void_fn
%main_label = OpLabel
OpReturn
OpFunctionEnd
%float64_calc = OpFunction %double None %double_fn
%a = OpFunctionParameter %double
%b = OpFunctionParameter %double
%float64_label = OpLabel
%sum = OpFAdd %double %a %b
OpReturnValue %sum
OpFunctionEnd
)";

std::vector<std::uint32_t> assemble(std::string_view source) {
    spvtools::SpirvTools tools(SPV_ENV_VULKAN_1_4);
    std::vector<std::uint32_t> words;
    if (!tools.Assemble(source.data(), source.size(), &words)) {
        return {};
    }
    return words;
}

std::vector<std::uint32_t> evaluate(
    const rift::ir::Function& function,
    const std::vector<std::uint32_t>& arguments) {
    using namespace rift::ir;
    std::unordered_map<ValueId, std::uint32_t> values;
    for (const Instruction& instruction : function.instructions) {
        const auto get = [&values](ValueId id) { return values.at(id); };
        std::uint32_t value = 0U;
        switch (instruction.opcode) {
        case Opcode::parameter_u32:
        case Opcode::parameter_bool:
            value = arguments.at(instruction.immediate);
            break;
        case Opcode::constant_u32:
        case Opcode::constant_bool:
            value = instruction.immediate;
            break;
        case Opcode::add_u32:
            value = get(instruction.src0) + get(instruction.src1);
            break;
        case Opcode::subtract_u32:
            value = get(instruction.src0) - get(instruction.src1);
            break;
        case Opcode::multiply_u32:
            value = get(instruction.src0) * get(instruction.src1);
            break;
        case Opcode::xor_u32:
            value = get(instruction.src0) ^ get(instruction.src1);
            break;
        case Opcode::and_u32:
            value = get(instruction.src0) & get(instruction.src1);
            break;
        case Opcode::or_u32:
            value = get(instruction.src0) | get(instruction.src1);
            break;
        case Opcode::dot_u8x4_unsigned:
        case Opcode::dot_u8x4_unsigned_scalar: {
            const std::uint32_t lhs = get(instruction.src0);
            const std::uint32_t rhs = get(instruction.src1);
            value = (lhs & 0xffU) * (rhs & 0xffU) +
                    ((lhs >> 8U) & 0xffU) * ((rhs >> 8U) & 0xffU) +
                    ((lhs >> 16U) & 0xffU) * ((rhs >> 16U) & 0xffU) +
                    ((lhs >> 24U) & 0xffU) * ((rhs >> 24U) & 0xffU);
            break;
        }
        case Opcode::equal_u32:
            value = get(instruction.src0) == get(instruction.src1) ? 1U : 0U;
            break;
        case Opcode::unsigned_less_than_u32:
            value = get(instruction.src0) < get(instruction.src1) ? 1U : 0U;
            break;
        case Opcode::logical_not:
            value = get(instruction.src0) == 0U ? 1U : 0U;
            break;
        case Opcode::logical_and:
            value = (get(instruction.src0) != 0U &&
                     get(instruction.src1) != 0U) ? 1U : 0U;
            break;
        case Opcode::logical_or:
            value = (get(instruction.src0) != 0U ||
                     get(instruction.src1) != 0U) ? 1U : 0U;
            break;
        case Opcode::parameter_f32:
            value = arguments.at(instruction.immediate);
            break;
        case Opcode::constant_f32:
            value = instruction.immediate;
            break;
        case Opcode::add_f32:
            value = std::bit_cast<std::uint32_t>(
                std::bit_cast<float>(get(instruction.src0)) +
                std::bit_cast<float>(get(instruction.src1)));
            break;
        case Opcode::subtract_f32:
            value = std::bit_cast<std::uint32_t>(
                std::bit_cast<float>(get(instruction.src0)) -
                std::bit_cast<float>(get(instruction.src1)));
            break;
        case Opcode::multiply_f32:
            value = std::bit_cast<std::uint32_t>(
                std::bit_cast<float>(get(instruction.src0)) *
                std::bit_cast<float>(get(instruction.src1)));
            break;
        case Opcode::negate_f32:
            value = std::bit_cast<std::uint32_t>(
                -std::bit_cast<float>(get(instruction.src0)));
            break;
        case Opcode::select_u32:
            value = get(instruction.src0) != 0U
                ? get(instruction.src1) : get(instruction.src2);
            break;
        }
        values.emplace(instruction.result, value);
    }

    std::vector<std::uint32_t> result;
    for (const ValueId id : function.return_values) {
        result.push_back(values.at(id));
    }
    return result;
}

} // namespace

RIFT_TEST(test_spirv_lowers_unsigned_scalar_function_into_rift_ssa) {
    const std::vector<std::uint32_t> words = assemble(kScalarHelperModule);
    RIFT_CHECK(!words.empty());

    const auto lowered = rift::spirv::lower_scalar_function(words, "calc");
    if (!lowered.success) {
        for (const auto& diagnostic : lowered.diagnostics) {
            std::cerr << "scalar lowering diagnostic: "
                      << diagnostic.message << '\n';
        }
    }
    RIFT_CHECK(lowered.success);
    RIFT_CHECK(lowered.diagnostics.empty());
    RIFT_CHECK(lowered.function.name == "calc");
    RIFT_CHECK(lowered.function.parameters.size() == 2U);
    RIFT_CHECK(lowered.function.parameters[0] == rift::ir::ValueType::u32);
    RIFT_CHECK(lowered.function.parameters[1] == rift::ir::ValueType::u32);
    RIFT_CHECK(lowered.function.instructions.size() == 5U);
    RIFT_CHECK(lowered.function.return_values.size() == 1U);
    RIFT_CHECK(rift::ir::verify(lowered.function).empty());

    const auto output = evaluate(lowered.function, {6U, 7U});
    RIFT_CHECK(output.size() == 1U);
    RIFT_CHECK(output.front() == 13U);

    const auto wrapped = evaluate(lowered.function, {0xffffffffU, 2U});
    RIFT_CHECK(wrapped.front() == 1U);
}


RIFT_TEST(test_spirv_lowers_all_supported_scalar_ops_and_optimizer_is_equivalent) {
    const std::vector<std::uint32_t> words = assemble(kAllScalarOpsModule);
    RIFT_CHECK(!words.empty());

    const auto lowered =
        rift::spirv::lower_scalar_function(words, "all_scalar_ops");
    if (!lowered.success) {
        for (const auto& diagnostic : lowered.diagnostics) {
            std::cerr << "all-scalar lowering diagnostic: "
                      << diagnostic.message << '\n';
        }
    }
    RIFT_CHECK(lowered.success);
    RIFT_CHECK(lowered.diagnostics.empty());
    RIFT_CHECK(lowered.function.parameters.size() == 3U);
    RIFT_CHECK(lowered.function.parameters[0] == rift::ir::ValueType::u32);
    RIFT_CHECK(lowered.function.parameters[1] == rift::ir::ValueType::u32);
    RIFT_CHECK(lowered.function.parameters[2] == rift::ir::ValueType::boolean);
    RIFT_CHECK(lowered.function.instructions.size() == 17U);
    RIFT_CHECK(rift::ir::verify(lowered.function).empty());

    const auto less_than = evaluate(lowered.function, {6U, 7U, 0U});
    RIFT_CHECK(less_than.size() == 1U);
    RIFT_CHECK(less_than.front() == 13U);
    const auto greater_than = evaluate(lowered.function, {9U, 3U, 0U});
    RIFT_CHECK(greater_than.front() ==
               (((9U & 3U) ^ (9U | 3U)) | (9U ^ 3U)));

    rift::ir::Function optimized = lowered.function;
    rift::ir::OptimizationStats stats;
    std::vector<rift::ir::Diagnostic> diagnostics;
    RIFT_CHECK(rift::ir::optimize(optimized, stats, diagnostics));
    RIFT_CHECK(diagnostics.empty());
    RIFT_CHECK(rift::ir::verify(optimized).empty());

    std::mt19937_64 random(0xA8405CA1U);
    for (std::size_t iteration = 0U; iteration < 10'000U; ++iteration) {
        const std::vector<std::uint32_t> arguments{
            static_cast<std::uint32_t>(random()),
            static_cast<std::uint32_t>(random()),
            static_cast<std::uint32_t>(random() & 1U)};
        RIFT_CHECK(evaluate(lowered.function, arguments) ==
                   evaluate(optimized, arguments));
    }
}

RIFT_TEST(test_spirv_lowers_void_entry_point_without_fabricating_work) {
    const std::vector<std::uint32_t> words = assemble(kScalarHelperModule);
    RIFT_CHECK(!words.empty());

    const auto lowered = rift::spirv::lower_scalar_function(words, "main");
    RIFT_CHECK(lowered.success);
    RIFT_CHECK(lowered.diagnostics.empty());
    RIFT_CHECK(lowered.function.name == "main");
    RIFT_CHECK(lowered.function.parameters.empty());
    RIFT_CHECK(lowered.function.instructions.empty());
    RIFT_CHECK(lowered.function.return_values.empty());
}

RIFT_TEST(test_spirv_lowers_f32_scalar_ops_without_unsafe_rewrites) {
    const std::vector<std::uint32_t> words = assemble(kFloatHelperModule);
    RIFT_CHECK(!words.empty());

    const auto lowered = rift::spirv::lower_scalar_function(words, "float_calc");
    if (!lowered.success) {
        for (const auto& diagnostic : lowered.diagnostics) {
            std::cerr << "f32 lowering diagnostic: "
                      << diagnostic.message << '\n';
        }
    }
    RIFT_CHECK(lowered.success);
    RIFT_CHECK(lowered.diagnostics.empty());
    RIFT_CHECK(lowered.function.parameters.size() == 2U);
    RIFT_CHECK(lowered.function.parameters[0] == rift::ir::ValueType::f32);
    RIFT_CHECK(lowered.function.parameters[1] == rift::ir::ValueType::f32);
    RIFT_CHECK(lowered.function.instructions.size() == 8U);
    RIFT_CHECK(rift::ir::verify(lowered.function).empty());

    const std::uint32_t a = std::bit_cast<std::uint32_t>(1.5F);
    const std::uint32_t b = std::bit_cast<std::uint32_t>(2.25F);
    const auto sample = evaluate(lowered.function, {a, b});
    RIFT_CHECK(sample.size() == 1U);
    RIFT_CHECK(sample.front() == std::bit_cast<std::uint32_t>(0.9375F));

    const auto signed_zero = evaluate(
        lowered.function,
        {std::bit_cast<std::uint32_t>(-0.0F),
         std::bit_cast<std::uint32_t>(0.0F)});
    RIFT_CHECK(signed_zero.front() == 0x80000000U);

    rift::ir::Function optimized = lowered.function;
    rift::ir::OptimizationStats stats;
    std::vector<rift::ir::Diagnostic> diagnostics;
    RIFT_CHECK(rift::ir::optimize(optimized, stats, diagnostics));
    RIFT_CHECK(diagnostics.empty());
    RIFT_CHECK(optimized.instructions.size() ==
               lowered.function.instructions.size());

    std::mt19937_64 random(0xF32A840U);
    for (std::size_t iteration = 0U; iteration < 10'000U; ++iteration) {
        const auto sample_a = static_cast<std::int32_t>(random() % 20'001U) -
                              10'000;
        const auto sample_b = static_cast<std::int32_t>(random() % 20'001U) -
                              10'000;
        const float float_a = static_cast<float>(sample_a) / 64.0F;
        const float float_b = static_cast<float>(sample_b) / 64.0F;
        const std::vector<std::uint32_t> arguments{
            std::bit_cast<std::uint32_t>(float_a),
            std::bit_cast<std::uint32_t>(float_b)};
        RIFT_CHECK(evaluate(lowered.function, arguments) ==
                   evaluate(optimized, arguments));
    }
}

RIFT_TEST(test_spirv_lowering_rejects_unsupported_float_width_without_partial_ir) {
    const std::vector<std::uint32_t> words = assemble(kFloat64HelperModule);
    RIFT_CHECK(!words.empty());

    const auto lowered =
        rift::spirv::lower_scalar_function(words, "float64_calc");
    RIFT_CHECK(!lowered.success);
    RIFT_CHECK(!lowered.diagnostics.empty());
    RIFT_CHECK(lowered.function.instructions.empty());
    RIFT_CHECK(lowered.function.return_values.empty());
}

RIFT_TEST(test_spirv_lowering_rejects_unknown_function_name) {
    const std::vector<std::uint32_t> words = assemble(kScalarHelperModule);
    RIFT_CHECK(!words.empty());

    const auto lowered = rift::spirv::lower_scalar_function(words, "missing");
    RIFT_CHECK(!lowered.success);
    RIFT_CHECK(!lowered.diagnostics.empty());
    RIFT_CHECK(lowered.function.instructions.empty());
}


RIFT_TEST(test_dot_product_comparison_uses_balanced_abba_order) {
    using rift::platform::DotProductVariant;
    using rift::platform::kDotProductPairedOrder;
    RIFT_CHECK(kDotProductPairedOrder.size() == 4U);
    RIFT_CHECK(kDotProductPairedOrder[0U] == DotProductVariant::packed_udot);
    RIFT_CHECK(kDotProductPairedOrder[1U] == DotProductVariant::scalar_reference);
    RIFT_CHECK(kDotProductPairedOrder[2U] == DotProductVariant::scalar_reference);
    RIFT_CHECK(kDotProductPairedOrder[3U] == DotProductVariant::packed_udot);
}

RIFT_TEST(test_gpu_timestamp_summary_handles_odd_and_even_sample_counts) {
    const auto odd = rift::platform::summarize_gpu_timestamps(
        std::vector<std::uint64_t>{28072U, 27135U, 27187U, 27708U, 27552U});
    RIFT_CHECK(odd.valid);
    RIFT_CHECK(odd.sample_count == 5U);
    RIFT_CHECK(odd.min_ns == 27135U);
    RIFT_CHECK(odd.median_ns == 27552U);
    RIFT_CHECK(odd.max_ns == 28072U);

    const auto even = rift::platform::summarize_gpu_timestamps(
        std::vector<std::uint64_t>{40U, 10U, 30U, 20U});
    RIFT_CHECK(even.valid);
    RIFT_CHECK(even.sample_count == 4U);
    RIFT_CHECK(even.min_ns == 10U);
    RIFT_CHECK(even.median_ns == 25U);
    RIFT_CHECK(even.max_ns == 40U);
}

RIFT_TEST(test_gpu_timestamp_summary_rejects_empty_samples) {
    const auto empty =
        rift::platform::summarize_gpu_timestamps(std::vector<std::uint64_t>{});
    RIFT_CHECK(!empty.valid);
    RIFT_CHECK(empty.sample_count == 0U);
    RIFT_CHECK(empty.min_ns == 0U);
    RIFT_CHECK(empty.median_ns == 0U);
    RIFT_CHECK(empty.max_ns == 0U);
}

RIFT_TEST(test_gpu_timestamp_summary_flags_isolated_latency_spike) {
    const auto summary = rift::platform::summarize_gpu_timestamps(
        std::vector<std::uint64_t>{
            14427U, 14427U, 14479U, 14531U, 14583U,
            14635U, 14635U, 14687U, 14739U, 26249U});
    RIFT_CHECK(summary.valid);
    RIFT_CHECK(summary.sample_count == 10U);
    RIFT_CHECK(summary.median_ns == 14609U);
    RIFT_CHECK(summary.median_absolute_deviation_ns == 104U);
    RIFT_CHECK(summary.suspicious_outlier_count == 1U);
    RIFT_CHECK(summary.robust_outlier_threshold_ns > 900U);
    RIFT_CHECK(rift::platform::is_suspicious_timestamp_outlier(
        26249U, summary));
    RIFT_CHECK(!rift::platform::is_suspicious_timestamp_outlier(
        14739U, summary));
}

RIFT_TEST(test_gpu_timestamp_summary_does_not_flag_stable_scalar_samples) {
    const auto summary = rift::platform::summarize_gpu_timestamps(
        std::vector<std::uint64_t>{
            18124U, 18020U, 18124U, 18124U, 18124U,
            18177U, 18124U, 18124U, 18281U, 18385U});
    RIFT_CHECK(summary.valid);
    RIFT_CHECK(summary.median_ns == 18124U);
    RIFT_CHECK(summary.suspicious_outlier_count == 0U);
    RIFT_CHECK(summary.coefficient_of_variation_basis_points < 100U);
}
