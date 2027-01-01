#include "test_support.hpp"

#include "rift/spirv/module.hpp"
#include "rift/spirv/optimizer.hpp"

#include <spirv-tools/libspirv.hpp>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace {

constexpr std::string_view kFoldableIntegerModule = R"(
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main"
OpExecutionMode %main LocalSize 1 1 1
%void = OpTypeVoid
%function = OpTypeFunction %void
%int = OpTypeInt 32 1
%zero = OpConstant %int 0
%seven = OpConstant %int 7
%float = OpTypeFloat 32
%float_zero = OpConstant %float 0
%float_one = OpConstant %float 1
%main = OpFunction %void None %function
%label = OpLabel
%sum = OpIAdd %int %seven %zero
%product = OpIMul %int %sum %seven
%difference = OpISub %int %product %zero
%exclusive = OpBitwiseXor %int %difference %zero
%floating = OpFAdd %float %float_zero %float_one
OpReturn
OpFunctionEnd
)";

constexpr std::string_view kWrappingIntegerModule = R"(
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main"
OpExecutionMode %main LocalSize 1 1 1
%void = OpTypeVoid
%function = OpTypeFunction %void
%uint = OpTypeInt 32 0
%zero = OpConstant %uint 0
%one = OpConstant %uint 1
%maximum = OpConstant %uint 0xffffffff
%main = OpFunction %void None %function
%label = OpLabel
%wrapped = OpIAdd %uint %maximum %one
%masked = OpBitwiseAnd %uint %wrapped %maximum
OpReturn
OpFunctionEnd
)";

constexpr std::string_view kDynamicIntegerModule = R"(
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main"
OpExecutionMode %main LocalSize 1 1 1
%void = OpTypeVoid
%function = OpTypeFunction %void
%int = OpTypeInt 32 1
%zero = OpConstant %int 0
%dynamic = OpUndef %int
%main = OpFunction %void None %function
%label = OpLabel
%sum = OpIAdd %int %dynamic %zero
OpReturn
OpFunctionEnd
)";

bool assemble(std::string_view text, std::vector<std::uint32_t>& words) {
    spvtools::SpirvTools assembler(SPV_ENV_VULKAN_1_4);
    return assembler.Assemble(text.data(), text.size(), &words);
}

} // namespace

RIFT_TEST(test_spirv_integer_constant_fold_preserves_unsupported_ops) {
    std::vector<std::uint32_t> input;
    RIFT_CHECK(assemble(kFoldableIntegerModule, input));
    RIFT_CHECK(rift::spirv::validate_module(input).valid);

    const auto optimized = rift::spirv::fold_integer_constants(input);
    if (!optimized.success) {
        for (const std::string& diagnostic : optimized.diagnostics) {
            std::cerr << "integer fold diagnostic: " << diagnostic << '\n';
        }
    }
    RIFT_CHECK(optimized.success);
    RIFT_CHECK(rift::spirv::validate_module(optimized.words).valid);
    RIFT_CHECK(optimized.stats.input_instruction_count == 21U);
    RIFT_CHECK(optimized.stats.folded_integer_operations == 4U);
    RIFT_CHECK(optimized.stats.inserted_integer_constants == 1U);
    RIFT_CHECK(optimized.stats.output_instruction_count == 22U);

    std::size_t copies = 0U;
    std::size_t integer_arithmetic = 0U;
    std::size_t floating_adds = 0U;
    std::size_t folded_constant_49 = 0U;
    for (std::size_t offset = 5U; offset < optimized.words.size();) {
        const std::uint32_t header = optimized.words[offset];
        const std::size_t count =
            static_cast<std::size_t>(header >> 16U);
        const std::uint32_t opcode = header & 0xffffU;
        RIFT_CHECK(count > 0U);
        RIFT_CHECK(count <= optimized.words.size() - offset);
        if (opcode == 83U) ++copies; // OpCopyObject
        if (opcode == 128U || opcode == 130U || opcode == 132U ||
            opcode == 197U || opcode == 198U || opcode == 199U) {
            ++integer_arithmetic;
        }
        if (opcode == 129U) ++floating_adds; // OpFAdd is deliberately untouched.
        if (opcode == 43U && count == 4U &&
            optimized.words[offset + 3U] == 49U) {
            ++folded_constant_49;
        }
        offset += count;
    }
    RIFT_CHECK(copies == 4U);
    RIFT_CHECK(integer_arithmetic == 0U);
    RIFT_CHECK(floating_adds == 1U);
    RIFT_CHECK(folded_constant_49 == 1U);

    const auto second_pass =
        rift::spirv::fold_integer_constants(optimized.words);
    RIFT_CHECK(second_pass.success);
    RIFT_CHECK(second_pass.stats.folded_integer_operations == 0U);
    RIFT_CHECK(second_pass.words == optimized.words);
}

RIFT_TEST(test_spirv_integer_constant_fold_uses_modular_u32_arithmetic) {
    std::vector<std::uint32_t> input;
    RIFT_CHECK(assemble(kWrappingIntegerModule, input));
    const auto optimized = rift::spirv::fold_integer_constants(input);
    if (!optimized.success) {
        for (const std::string& diagnostic : optimized.diagnostics) {
            std::cerr << "wrapping integer fold diagnostic: "
                      << diagnostic << '\n';
        }
    }
    RIFT_CHECK(optimized.success);
    RIFT_CHECK(optimized.stats.folded_integer_operations == 2U);
    RIFT_CHECK(optimized.stats.inserted_integer_constants == 0U);
    RIFT_CHECK(rift::spirv::validate_module(optimized.words).valid);
}

RIFT_TEST(test_spirv_integer_constant_fold_leaves_dynamic_ops_untouched) {
    std::vector<std::uint32_t> input;
    RIFT_CHECK(assemble(kDynamicIntegerModule, input));
    const auto optimized = rift::spirv::fold_integer_constants(input);
    RIFT_CHECK(optimized.success);
    RIFT_CHECK(optimized.stats.folded_integer_operations == 0U);
    RIFT_CHECK(optimized.stats.inserted_integer_constants == 0U);
    RIFT_CHECK(optimized.words == input);
}

RIFT_TEST(test_spirv_integer_constant_fold_rejects_invalid_input_atomically) {
    const std::vector<std::uint32_t> invalid{0U, 0U, 0U, 0U, 0U};
    const auto optimized = rift::spirv::fold_integer_constants(invalid);
    RIFT_CHECK(!optimized.success);
    RIFT_CHECK(optimized.words.empty());
    RIFT_CHECK(!optimized.diagnostics.empty());
}
