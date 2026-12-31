#include "test_support.hpp"

#include "rift/ir/cfg.hpp"
#include "rift/spirv/lower_cfg.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

#include <spirv-tools/libspirv.hpp>

namespace {

constexpr std::string_view kDiamondModule = R"(
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main"
OpExecutionMode %main LocalSize 1 1 1
OpName %main "main"
OpName %choose "choose"
%void = OpTypeVoid
%u32 = OpTypeInt 32 0
%bool = OpTypeBool
%void_fn = OpTypeFunction %void
%choose_fn = OpTypeFunction %u32 %bool %u32 %u32
%main = OpFunction %void None %void_fn
%main_entry = OpLabel
OpReturn
OpFunctionEnd
%choose = OpFunction %u32 None %choose_fn
%condition = OpFunctionParameter %bool
%left_value = OpFunctionParameter %u32
%right_value = OpFunctionParameter %u32
%entry = OpLabel
OpSelectionMerge %merge None
OpBranchConditional %condition %left %right
%left = OpLabel
OpBranch %merge
%right = OpLabel
OpBranch %merge
%merge = OpLabel
%result = OpPhi %u32 %left_value %left %right_value %right
OpReturnValue %result
OpFunctionEnd
)";

constexpr std::string_view kLoopModule = R"(
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main"
OpExecutionMode %main LocalSize 1 1 1
OpName %main "main"
OpName %loop "loop"
%void = OpTypeVoid
%u32 = OpTypeInt 32 0
%bool = OpTypeBool
%void_fn = OpTypeFunction %void
%loop_fn = OpTypeFunction %u32 %bool %u32
%one = OpConstant %u32 1
%main = OpFunction %void None %void_fn
%main_entry = OpLabel
OpReturn
OpFunctionEnd
%loop = OpFunction %u32 None %loop_fn
%condition = OpFunctionParameter %bool
%initial = OpFunctionParameter %u32
%entry = OpLabel
OpBranch %header
%header = OpLabel
%value = OpPhi %u32 %initial %entry %next %continue
OpLoopMerge %merge %continue None
OpBranchConditional %condition %continue %merge
%continue = OpLabel
%next = OpIAdd %u32 %value %one
OpBranch %header
%merge = OpLabel
OpReturnValue %value
OpFunctionEnd
)";

constexpr std::string_view kUnsupportedModule = R"(
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main"
OpExecutionMode %main LocalSize 1 1 1
OpName %main "main"
OpName %copy_function "copy_function"
%void = OpTypeVoid
%u32 = OpTypeInt 32 0
%void_fn = OpTypeFunction %void
%copy_fn = OpTypeFunction %u32 %u32
%main = OpFunction %void None %void_fn
%main_entry = OpLabel
OpReturn
OpFunctionEnd
%copy_function = OpFunction %u32 None %copy_fn
%value = OpFunctionParameter %u32
%copy_entry = OpLabel
%copy = OpCopyObject %u32 %value
OpReturnValue %copy
OpFunctionEnd
)";

std::vector<std::uint32_t> assemble(const std::string_view source) {
    spvtools::SpirvTools tools(SPV_ENV_VULKAN_1_4);
    std::vector<std::uint32_t> words;
    if (!tools.Assemble(source.data(), source.size(), &words)) {
        return {};
    }
    return words;
}

} // namespace

RIFT_TEST(test_spirv_cfg_lowers_diamond_and_typed_phi) {
    const std::vector<std::uint32_t> words = assemble(kDiamondModule);
    RIFT_CHECK(!words.empty());

    const auto lowered =
        rift::spirv::lower_scalar_cfg_function(words, "choose");
    if (!lowered.success) {
        for (const auto& diagnostic : lowered.diagnostics) {
            std::cerr << "diamond CFG lowering diagnostic: "
                      << diagnostic.message << '\\n';
        }
    }
    RIFT_CHECK(lowered.success);
    RIFT_CHECK(lowered.diagnostics.empty());
    RIFT_CHECK(lowered.function.blocks.size() == 4U);
    RIFT_CHECK(lowered.function.parameters.size() == 3U);
    RIFT_CHECK(lowered.function.blocks[0].terminator.kind ==
               rift::ir::TerminatorKind::conditional_branch);
    RIFT_CHECK(lowered.function.blocks[3].phis.size() == 1U);
    RIFT_CHECK(lowered.function.blocks[3].phis[0].incoming.size() == 2U);
    RIFT_CHECK(rift::ir::verify_cfg(lowered.function).empty());

    const auto main = rift::spirv::lower_scalar_cfg_function(words, "main");
    RIFT_CHECK(main.success);
    RIFT_CHECK(main.function.returns_void);
    RIFT_CHECK(main.function.blocks.size() == 1U);
}

RIFT_TEST(test_spirv_cfg_lowers_loop_carried_phi_and_merges) {
    const std::vector<std::uint32_t> words = assemble(kLoopModule);
    RIFT_CHECK(!words.empty());

    const auto lowered =
        rift::spirv::lower_scalar_cfg_function(words, "loop");
    if (!lowered.success) {
        for (const auto& diagnostic : lowered.diagnostics) {
            std::cerr << "loop CFG lowering diagnostic: "
                      << diagnostic.message << '\\n';
        }
    }
    RIFT_CHECK(lowered.success);
    RIFT_CHECK(lowered.diagnostics.empty());
    RIFT_CHECK(lowered.function.blocks.size() == 4U);
    RIFT_CHECK(lowered.function.blocks[1].phis.size() == 1U);
    RIFT_CHECK(lowered.function.blocks[1].merge_block != rift::ir::kInvalidBlock);
    RIFT_CHECK(lowered.function.blocks[1].continue_block != rift::ir::kInvalidBlock);
    RIFT_CHECK(rift::ir::verify_cfg(lowered.function).empty());
}

RIFT_TEST(test_spirv_cfg_rejects_unsupported_opcode_without_partial_graph) {
    const std::vector<std::uint32_t> words = assemble(kUnsupportedModule);
    RIFT_CHECK(!words.empty());

    const auto lowered =
        rift::spirv::lower_scalar_cfg_function(words, "copy_function");
    RIFT_CHECK(!lowered.success);
    RIFT_CHECK(!lowered.diagnostics.empty());
    RIFT_CHECK(lowered.function.blocks.empty());
}

RIFT_TEST(test_spirv_cfg_rejects_unknown_function_name) {
    const std::vector<std::uint32_t> words = assemble(kDiamondModule);
    RIFT_CHECK(!words.empty());

    const auto lowered =
        rift::spirv::lower_scalar_cfg_function(words, "unknown");
    RIFT_CHECK(!lowered.success);
    RIFT_CHECK(!lowered.diagnostics.empty());
    RIFT_CHECK(lowered.function.blocks.empty());
}
