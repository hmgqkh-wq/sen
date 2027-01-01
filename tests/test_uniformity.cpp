#include "test_support.hpp"

#include "rift/ir/uniformity.hpp"

#include <utility>
#include <vector>

namespace {

using rift::ir::BasicBlock;
using rift::ir::GraphFunction;
using rift::ir::Opcode;
using rift::ir::TerminatorKind;
using rift::ir::Uniformity;
using rift::ir::ValueType;
using rift::ir::kInvalidBlock;
using rift::ir::kInvalidValue;

GraphFunction make_diamond() {
    BasicBlock entry{
        1U, {},
        {{10U, Opcode::parameter_u32, kInvalidValue, kInvalidValue, 0U},
         {11U, Opcode::parameter_bool, kInvalidValue, kInvalidValue, 1U}},
        {TerminatorKind::conditional_branch, kInvalidBlock, 2U, 3U, 11U},
        4U, kInvalidBlock};
    BasicBlock left{
        2U, {},
        {{13U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 10U}},
        {TerminatorKind::branch, 4U}, kInvalidBlock, kInvalidBlock};
    BasicBlock right{
        3U, {},
        {{14U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 20U}},
        {TerminatorKind::branch, 4U}, kInvalidBlock, kInvalidBlock};
    BasicBlock join{
        4U,
        {{15U, ValueType::u32, {{2U, 13U}, {3U, 14U}}}},
        {{16U, Opcode::add_u32, 10U, 15U, 0U}},
        {TerminatorKind::return_value, kInvalidBlock, kInvalidBlock,
         kInvalidBlock, kInvalidValue, 16U},
        kInvalidBlock, kInvalidBlock};
    return {"uniformity_diamond", {ValueType::u32, ValueType::boolean},
            false, ValueType::u32,
            {std::move(entry), std::move(left), std::move(right), std::move(join)}};
}

GraphFunction make_switch() {
    BasicBlock entry{
        1U, {},
        {{1U, Opcode::parameter_u32, kInvalidValue, kInvalidValue, 0U}},
        {TerminatorKind::switch_branch, 4U, kInvalidBlock, kInvalidBlock,
         kInvalidValue, kInvalidValue, {{1U, 2U}, {2U, 3U}}, 1U},
        5U, kInvalidBlock};
    BasicBlock first{
        2U, {},
        {{10U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 11U}},
        {TerminatorKind::branch, 5U}, kInvalidBlock, kInvalidBlock};
    BasicBlock second{
        3U, {},
        {{11U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 22U}},
        {TerminatorKind::branch, 5U}, kInvalidBlock, kInvalidBlock};
    BasicBlock fallback{
        4U, {},
        {{12U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 33U}},
        {TerminatorKind::branch, 5U}, kInvalidBlock, kInvalidBlock};
    BasicBlock merge{
        5U,
        {{13U, ValueType::u32, {{2U, 10U}, {3U, 11U}, {4U, 12U}}}},
        {},
        {TerminatorKind::return_value, kInvalidBlock, kInvalidBlock,
         kInvalidBlock, kInvalidValue, 13U},
        kInvalidBlock, kInvalidBlock};
    return {"uniformity_switch", {ValueType::u32}, false, ValueType::u32,
            {std::move(entry), std::move(first), std::move(second),
             std::move(fallback), std::move(merge)}};
}

} // namespace

RIFT_TEST(test_uniformity_propagates_uniform_and_divergent_scalar_values) {
    const GraphFunction function = make_diamond();
    const auto uniform = rift::ir::analyze_uniformity(
        function, {Uniformity::uniform, Uniformity::uniform});
    RIFT_CHECK(uniform.valid);
    RIFT_CHECK(uniform.value_of(10U) == Uniformity::uniform);
    RIFT_CHECK(uniform.value_of(11U) == Uniformity::uniform);
    RIFT_CHECK(uniform.value_of(13U) == Uniformity::uniform);
    RIFT_CHECK(uniform.value_of(15U) == Uniformity::uniform);
    RIFT_CHECK(uniform.value_of(16U) == Uniformity::uniform);

    const auto divergent = rift::ir::analyze_uniformity(
        function, {Uniformity::uniform, Uniformity::divergent});
    RIFT_CHECK(divergent.valid);
    RIFT_CHECK(divergent.value_of(11U) == Uniformity::divergent);
    RIFT_CHECK(divergent.value_of(13U) == Uniformity::uniform);
    RIFT_CHECK(divergent.value_of(15U) == Uniformity::divergent);
    RIFT_CHECK(divergent.value_of(16U) == Uniformity::divergent);
}

RIFT_TEST(test_uniformity_tracks_divergent_control_and_reconvergence) {
    const GraphFunction function = make_diamond();
    const auto result = rift::ir::analyze_uniformity(
        function, {Uniformity::uniform, Uniformity::divergent});
    RIFT_CHECK(result.valid);
    RIFT_CHECK(result.control_of(1U) == Uniformity::uniform);
    RIFT_CHECK(result.control_of(2U) == Uniformity::divergent);
    RIFT_CHECK(result.control_of(3U) == Uniformity::divergent);
    RIFT_CHECK(result.control_of(4U) == Uniformity::uniform);
    RIFT_CHECK(result.reconvergence_of(4U) == Uniformity::divergent);
}

RIFT_TEST(test_uniformity_keeps_unknown_inputs_unproven) {
    const GraphFunction function = make_diamond();
    const auto result = rift::ir::analyze_uniformity(
        function, {Uniformity::uniform, Uniformity::unknown});
    RIFT_CHECK(result.valid);
    RIFT_CHECK(result.value_of(11U) == Uniformity::unknown);
    RIFT_CHECK(result.control_of(2U) == Uniformity::unknown);
    RIFT_CHECK(result.control_of(3U) == Uniformity::unknown);
    RIFT_CHECK(result.reconvergence_of(4U) == Uniformity::unknown);
    RIFT_CHECK(result.value_of(15U) == Uniformity::unknown);
}

RIFT_TEST(test_uniformity_same_phi_source_ignores_divergent_path_selection) {
    GraphFunction function = make_diamond();
    function.blocks[3].phis[0].incoming[0].value = 10U;
    function.blocks[3].phis[0].incoming[1].value = 10U;
    RIFT_CHECK(rift::ir::verify_cfg(function).empty());
    const auto result = rift::ir::analyze_uniformity(
        function, {Uniformity::uniform, Uniformity::divergent});
    RIFT_CHECK(result.valid);
    RIFT_CHECK(result.reconvergence_of(4U) == Uniformity::divergent);
    RIFT_CHECK(result.value_of(15U) == Uniformity::uniform);
}

RIFT_TEST(test_uniformity_select_with_equivalent_arms_ignores_condition) {
    BasicBlock entry{
        1U, {},
        {{1U, Opcode::parameter_bool, kInvalidValue, kInvalidValue, 0U},
         {2U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 42U},
         {3U, Opcode::select_u32, 1U, 2U, 0U, 2U}},
        {TerminatorKind::return_value, kInvalidBlock, kInvalidBlock,
         kInvalidBlock, kInvalidValue, 3U},
        kInvalidBlock, kInvalidBlock};
    GraphFunction function{
        "uniform_select", {ValueType::boolean}, false, ValueType::u32,
        {std::move(entry)}};
    const auto result = rift::ir::analyze_uniformity(
        function, {Uniformity::divergent});
    RIFT_CHECK(result.valid);
    RIFT_CHECK(result.value_of(3U) == Uniformity::uniform);
}

RIFT_TEST(test_uniformity_handles_switch_selector_and_merge) {
    const GraphFunction function = make_switch();
    RIFT_CHECK(rift::ir::verify_cfg(function).empty());
    const auto result = rift::ir::analyze_uniformity(
        function, {Uniformity::divergent});
    RIFT_CHECK(result.valid);
    RIFT_CHECK(result.control_of(2U) == Uniformity::divergent);
    RIFT_CHECK(result.control_of(3U) == Uniformity::divergent);
    RIFT_CHECK(result.control_of(4U) == Uniformity::divergent);
    RIFT_CHECK(result.reconvergence_of(5U) == Uniformity::divergent);
    RIFT_CHECK(result.value_of(13U) == Uniformity::divergent);
}

RIFT_TEST(test_uniformity_rejects_bad_cfg_and_parameter_seed_count) {
    GraphFunction function = make_diamond();
    const auto good = rift::ir::analyze_uniformity(
        function, {Uniformity::uniform, Uniformity::uniform});
    RIFT_CHECK(good.valid);

    function.blocks[0].terminator.false_target = 99U;
    const auto invalid = rift::ir::analyze_uniformity(
        function, {Uniformity::uniform, Uniformity::uniform});
    RIFT_CHECK(!invalid.valid);
    RIFT_CHECK(!invalid.diagnostics.empty());
    RIFT_CHECK(invalid.values.empty());

    function = make_diamond();
    const auto bad_seeds = rift::ir::analyze_uniformity(
        function, {Uniformity::uniform});
    RIFT_CHECK(!bad_seeds.valid);
    RIFT_CHECK(!bad_seeds.diagnostics.empty());
}

RIFT_TEST(test_uniformity_propagates_float_operations_without_rewriting_them) {
    BasicBlock entry{
        1U, {},
        {{1U, Opcode::parameter_f32, kInvalidValue, kInvalidValue, 0U},
         {2U, Opcode::parameter_f32, kInvalidValue, kInvalidValue, 1U},
         {3U, Opcode::add_f32, 1U, 2U, 0U},
         {4U, Opcode::negate_f32, 3U, kInvalidValue, 0U}},
        {TerminatorKind::return_value, kInvalidBlock, kInvalidBlock,
         kInvalidBlock, kInvalidValue, 4U},
        kInvalidBlock, kInvalidBlock};
    GraphFunction function{
        "uniformity_float", {ValueType::f32, ValueType::f32}, false,
        ValueType::f32, {std::move(entry)}};
    const auto result = rift::ir::analyze_uniformity(
        function, {Uniformity::uniform, Uniformity::divergent});
    RIFT_CHECK(result.valid);
    RIFT_CHECK(result.value_of(3U) == Uniformity::divergent);
    RIFT_CHECK(result.value_of(4U) == Uniformity::divergent);
}

RIFT_TEST(test_uniformity_rejects_non_postdominating_merge_hint) {
    BasicBlock entry{
        1U, {},
        {{1U, Opcode::parameter_bool, kInvalidValue, kInvalidValue, 0U}},
        {TerminatorKind::conditional_branch, kInvalidBlock, 2U, 3U, 1U},
        4U, kInvalidBlock};
    BasicBlock merge_path{
        2U, {},
        {{2U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 7U}},
        {TerminatorKind::branch, 4U}, kInvalidBlock, kInvalidBlock};
    BasicBlock early_exit{
        3U, {},
        {{3U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 9U}},
        {TerminatorKind::return_value, kInvalidBlock, kInvalidBlock,
         kInvalidBlock, kInvalidValue, 3U}, kInvalidBlock, kInvalidBlock};
    BasicBlock claimed_merge{
        4U,
        {{4U, ValueType::u32, {{2U, 2U}}}},
        {},
        {TerminatorKind::return_value, kInvalidBlock, kInvalidBlock,
         kInvalidBlock, kInvalidValue, 4U}, kInvalidBlock, kInvalidBlock};
    GraphFunction function{
        "non_postdominating_merge", {ValueType::boolean}, false,
        ValueType::u32,
        {std::move(entry), std::move(merge_path), std::move(early_exit),
         std::move(claimed_merge)}};
    RIFT_CHECK(rift::ir::verify_cfg(function).empty());

    const auto result = rift::ir::analyze_uniformity(
        function, {Uniformity::divergent});
    RIFT_CHECK(result.valid);
    RIFT_CHECK(result.control_of(2U) == Uniformity::divergent);
    RIFT_CHECK(result.control_of(3U) == Uniformity::divergent);
    RIFT_CHECK(result.control_of(4U) == Uniformity::divergent);
    RIFT_CHECK(result.reconvergence_of(4U) == Uniformity::unknown);
}

RIFT_TEST(test_uniformity_does_not_claim_reconvergence_across_nonterminating_cycle) {
    BasicBlock entry{
        1U, {},
        {{1U, Opcode::parameter_bool, kInvalidValue, kInvalidValue, 0U}},
        {TerminatorKind::conditional_branch, kInvalidBlock, 2U, 3U, 1U},
        4U, kInvalidBlock};
    BasicBlock cycle{
        2U, {},
        {},
        {TerminatorKind::branch, 2U}, kInvalidBlock, kInvalidBlock};
    BasicBlock path_to_merge{
        3U, {},
        {{2U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 8U}},
        {TerminatorKind::branch, 4U}, kInvalidBlock, kInvalidBlock};
    BasicBlock merge{
        4U, {},
        {{3U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 4U}},
        {TerminatorKind::return_value, kInvalidBlock, kInvalidBlock,
         kInvalidBlock, kInvalidValue, 3U}, kInvalidBlock, kInvalidBlock};
    GraphFunction function{
        "merge_after_infinite_loop", {ValueType::boolean}, false,
        ValueType::u32,
        {std::move(entry), std::move(cycle), std::move(path_to_merge),
         std::move(merge)}};
    RIFT_CHECK(rift::ir::verify_cfg(function).empty());

    const auto result = rift::ir::analyze_uniformity(
        function, {Uniformity::divergent});
    RIFT_CHECK(result.valid);
    RIFT_CHECK(result.control_of(2U) == Uniformity::divergent);
    RIFT_CHECK(result.control_of(3U) == Uniformity::divergent);
    RIFT_CHECK(result.control_of(4U) == Uniformity::divergent);
    RIFT_CHECK(result.reconvergence_of(4U) == Uniformity::unknown);
}
