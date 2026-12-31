#include "test_support.hpp"

#include "rift/ir/passes.hpp"
#include "rift/spirv/lower.hpp"

#include <cstdint>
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
%main = OpFunction %void None %void_fn
%main_label = OpLabel
OpReturn
OpFunctionEnd
%float_calc = OpFunction %float None %float_fn
%a = OpFunctionParameter %float
%b = OpFunctionParameter %float
%float_label = OpLabel
%sum = OpFAdd %float %a %b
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
    RIFT_CHECK(lowered.function.instructions.size() == 15U);
    RIFT_CHECK(rift::ir::verify(lowered.function).empty());

    const auto less_than = evaluate(lowered.function, {6U, 7U, 0U});
    RIFT_CHECK(less_than.size() == 1U);
    RIFT_CHECK(less_than.front() == 13U);
    const auto greater_than = evaluate(lowered.function, {9U, 3U, 0U});
    RIFT_CHECK(greater_than.front() == ((9U & 3U) ^ (9U | 3U)) |
                                       (9U ^ 3U));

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

RIFT_TEST(test_spirv_lowering_rejects_float_functions_without_partial_ir) {
    const std::vector<std::uint32_t> words = assemble(kFloatHelperModule);
    RIFT_CHECK(!words.empty());

    const auto lowered = rift::spirv::lower_scalar_function(words, "float_calc");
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
