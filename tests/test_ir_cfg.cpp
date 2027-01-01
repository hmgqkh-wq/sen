#include "test_support.hpp"

#include "rift/ir/cfg.hpp"
#include "rift/ir/cfg_passes.hpp"

#include <utility>
#include <unordered_map>
#include <vector>

namespace {

using rift::ir::BasicBlock;
using rift::ir::GraphFunction;
using rift::ir::Opcode;
using rift::ir::PhiIncoming;
using rift::ir::PhiNode;
using rift::ir::Terminator;
using rift::ir::TerminatorKind;
using rift::ir::ValueType;
using rift::ir::kInvalidBlock;
using rift::ir::kInvalidValue;

GraphFunction make_diamond() {
    BasicBlock entry{
        1U, {},
        {{10U, Opcode::parameter_u32, kInvalidValue, kInvalidValue, 0U},
         {11U, Opcode::parameter_bool, kInvalidValue, kInvalidValue, 1U}},
        {TerminatorKind::conditional_branch, kInvalidBlock, 2U, 3U, 11U},
        kInvalidBlock, kInvalidBlock};
    BasicBlock left{
        2U, {},
        {{13U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 10U}},
        {TerminatorKind::branch, 4U},
        kInvalidBlock, kInvalidBlock};
    BasicBlock right{
        3U, {},
        {{14U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 20U}},
        {TerminatorKind::branch, 4U},
        kInvalidBlock, kInvalidBlock};
    BasicBlock join{
        4U,
        {{15U, ValueType::u32, {{2U, 13U}, {3U, 14U}}}},
        {{16U, Opcode::add_u32, 10U, 15U, 0U}},
        {TerminatorKind::return_value, kInvalidBlock, kInvalidBlock,
         kInvalidBlock, kInvalidValue, 16U},
        kInvalidBlock, kInvalidBlock};
    return {"diamond", {ValueType::u32, ValueType::boolean}, false,
            ValueType::u32, {std::move(entry), std::move(left),
                             std::move(right), std::move(join)}};
}

GraphFunction make_loop_with_phi() {
    BasicBlock entry{
        1U, {},
        {{10U, Opcode::parameter_u32, kInvalidValue, kInvalidValue, 0U},
         {11U, Opcode::parameter_bool, kInvalidValue, kInvalidValue, 1U}},
        {TerminatorKind::branch, 2U},
        kInvalidBlock, kInvalidBlock};
    BasicBlock loop{
        2U,
        {{12U, ValueType::u32, {{1U, 10U}, {2U, 14U}}}},
        {{13U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 1U},
         {14U, Opcode::add_u32, 12U, 13U, 0U}},
        {TerminatorKind::conditional_branch, kInvalidBlock, 2U, 3U, 11U},
        3U, 2U};
    BasicBlock exit{
        3U, {},
        {},
        {TerminatorKind::return_value, kInvalidBlock, kInvalidBlock,
         kInvalidBlock, kInvalidValue, 12U},
        kInvalidBlock, kInvalidBlock};
    return {"loop_phi", {ValueType::u32, ValueType::boolean}, false,
            ValueType::u32, {std::move(entry), std::move(loop),
                             std::move(exit)}};
}

} // namespace

RIFT_TEST(test_cfg_accepts_diamond_with_typed_phi) {
    const GraphFunction function = make_diamond();
    RIFT_CHECK(rift::ir::verify_cfg(function).empty());
}

RIFT_TEST(test_cfg_rejects_phi_missing_predecessor_input) {
    GraphFunction function = make_diamond();
    function.blocks[3].phis[0].incoming.pop_back();
    RIFT_CHECK(!rift::ir::verify_cfg(function).empty());
}

RIFT_TEST(test_cfg_rejects_value_that_does_not_dominate_join) {
    GraphFunction function = make_diamond();
    function.blocks[3].phis.clear();
    function.blocks[3].instructions[0].src1 = 13U;
    RIFT_CHECK(!rift::ir::verify_cfg(function).empty());
}

RIFT_TEST(test_cfg_rejects_wrong_phi_input_type) {
    GraphFunction function = make_diamond();
    function.blocks[3].phis[0].incoming[1].value = 11U;
    RIFT_CHECK(!rift::ir::verify_cfg(function).empty());
}

RIFT_TEST(test_cfg_accepts_loop_carried_phi_value) {
    const GraphFunction function = make_loop_with_phi();
    RIFT_CHECK(rift::ir::verify_cfg(function).empty());
}

RIFT_TEST(test_cfg_rejects_missing_branch_target) {
    GraphFunction function = make_diamond();
    function.blocks[0].terminator.false_target = 99U;
    RIFT_CHECK(!rift::ir::verify_cfg(function).empty());
}

RIFT_TEST(test_cfg_optimizer_folds_unsigned_packed_u8x4_dot_product) {
    BasicBlock entry{
        1U, {},
        {{1U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 0x04030201U},
         {2U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 0x08070605U},
         {3U, Opcode::dot_u8x4_unsigned, 1U, 2U, 0U}},
        {TerminatorKind::return_value, kInvalidBlock, kInvalidBlock,
         kInvalidValue, kInvalidValue, 3U},
        kInvalidBlock, kInvalidBlock};
    GraphFunction function{
        "packed_u8x4_dot_fold", {}, false, ValueType::u32,
        {std::move(entry)}};
    RIFT_CHECK(rift::ir::verify_cfg(function).empty());

    rift::ir::CfgOptimizationStats stats;
    std::vector<rift::ir::CfgDiagnostic> diagnostics;
    RIFT_CHECK(rift::ir::optimize_cfg(function, stats, diagnostics));
    RIFT_CHECK(diagnostics.empty());
    RIFT_CHECK(function.blocks[0].instructions.size() == 1U);
    RIFT_CHECK(function.blocks[0].instructions[0].opcode == Opcode::constant_u32);
    RIFT_CHECK(function.blocks[0].instructions[0].immediate == 70U);
    RIFT_CHECK(rift::ir::verify_cfg(function).empty());
}

RIFT_TEST(test_cfg_accepts_f32_scalar_instructions) {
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
        "f32_graph", {ValueType::f32, ValueType::f32}, false,
        ValueType::f32, {std::move(entry)}};
    RIFT_CHECK(rift::ir::verify_cfg(function).empty());
}

RIFT_TEST(test_cfg_rejects_invalid_phi_type) {
    GraphFunction function = make_diamond();
    function.blocks[3].phis[0].type = static_cast<ValueType>(0xffU);
    RIFT_CHECK(!rift::ir::verify_cfg(function).empty());
}

RIFT_TEST(test_cfg_rejects_unexpected_instruction_immediate) {
    GraphFunction function = make_diamond();
    function.blocks[3].instructions[0].immediate = 7U;
    RIFT_CHECK(!rift::ir::verify_cfg(function).empty());
}

RIFT_TEST(test_cfg_dce_removes_dead_instructions_and_unused_phi) {
    GraphFunction function = make_diamond();
    function.blocks[1].instructions.push_back(
        {17U, Opcode::add_u32, 10U, 13U, 0U});
    function.blocks[3].phis.push_back(
        {18U, ValueType::u32, {{2U, 13U}, {3U, 14U}}});
    function.blocks[3].instructions.push_back(
        {19U, Opcode::multiply_u32, 10U, 15U, 0U});

    RIFT_CHECK(rift::ir::verify_cfg(function).empty());
    rift::ir::CfgOptimizationStats stats;
    std::vector<rift::ir::CfgDiagnostic> diagnostics;
    RIFT_CHECK(rift::ir::eliminate_dead_values(function, stats, diagnostics));
    RIFT_CHECK(diagnostics.empty());
    RIFT_CHECK(stats.instructions_removed == 2U);
    RIFT_CHECK(stats.phis_removed == 1U);
    RIFT_CHECK(function.blocks[1].instructions.size() == 1U);
    RIFT_CHECK(function.blocks[3].phis.size() == 1U);
    RIFT_CHECK(function.blocks[3].instructions.size() == 1U);
    RIFT_CHECK(rift::ir::verify_cfg(function).empty());
}

RIFT_TEST(test_cfg_dce_preserves_signature_and_rejects_invalid_input_atomically) {
    GraphFunction function = make_diamond();
    function.blocks[1].instructions.push_back(
        {17U, Opcode::add_u32, 10U, 13U, 0U});
    const std::size_t original_parameters = function.parameters.size();

    rift::ir::CfgOptimizationStats stats;
    std::vector<rift::ir::CfgDiagnostic> diagnostics;
    RIFT_CHECK(rift::ir::eliminate_dead_values(function, stats, diagnostics));
    RIFT_CHECK(function.parameters.size() == original_parameters);
    RIFT_CHECK(function.blocks[0].instructions.size() == 2U);

    GraphFunction invalid = make_diamond();
    invalid.blocks[3].phis[0].incoming.pop_back();
    const GraphFunction before = invalid;
    const std::size_t invalid_left_instructions =
        invalid.blocks[1].instructions.size();
    diagnostics.clear();
    RIFT_CHECK(!rift::ir::eliminate_dead_values(invalid, stats, diagnostics));
    RIFT_CHECK(!diagnostics.empty());
    RIFT_CHECK(invalid.blocks[3].phis[0].incoming.size() ==
               before.blocks[3].phis[0].incoming.size());
    RIFT_CHECK(invalid.blocks[1].instructions.size() ==
               invalid_left_instructions);
}

RIFT_TEST(test_cfg_verifier_accepts_switch_edges_with_one_phi_input_per_predecessor) {
    using rift::ir::SwitchCase;
    using rift::ir::TerminatorKind;

    rift::ir::BasicBlock entry;
    entry.id = 1U;
    entry.instructions.push_back(
        {10U, Opcode::parameter_u32, kInvalidValue, kInvalidValue, 0U});
    entry.terminator.kind = TerminatorKind::switch_branch;
    entry.terminator.target = 4U;
    entry.terminator.selector = 10U;
    entry.terminator.switch_cases = {{1U, 2U}, {2U, 3U}};

    rift::ir::BasicBlock case_one;
    case_one.id = 2U;
    case_one.instructions.push_back(
        {20U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 11U});
    case_one.terminator.kind = TerminatorKind::branch;
    case_one.terminator.target = 5U;

    rift::ir::BasicBlock case_two;
    case_two.id = 3U;
    case_two.instructions.push_back(
        {30U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 22U});
    case_two.terminator.kind = TerminatorKind::branch;
    case_two.terminator.target = 5U;

    rift::ir::BasicBlock default_case;
    default_case.id = 4U;
    default_case.instructions.push_back(
        {40U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 33U});
    default_case.terminator.kind = TerminatorKind::branch;
    default_case.terminator.target = 5U;

    rift::ir::BasicBlock merge;
    merge.id = 5U;
    merge.phis.push_back(
        {50U, ValueType::u32, {{2U, 20U}, {3U, 30U}, {4U, 40U}}});
    merge.terminator.kind = TerminatorKind::return_value;
    merge.terminator.return_value = 50U;

    GraphFunction function{
        "switch_graph", {ValueType::u32}, false, ValueType::u32,
        {std::move(entry), std::move(case_one), std::move(case_two),
         std::move(default_case), std::move(merge)}};
    RIFT_CHECK(rift::ir::verify_cfg(function).empty());
}

RIFT_TEST(test_cfg_verifier_rejects_duplicate_switch_literals_and_missing_phi_edge) {
    using rift::ir::TerminatorKind;
    using rift::ir::SwitchCase;

    rift::ir::BasicBlock entry;
    entry.id = 1U;
    entry.instructions.push_back(
        {10U, Opcode::parameter_u32, kInvalidValue, kInvalidValue, 0U});
    entry.terminator.kind = TerminatorKind::switch_branch;
    entry.terminator.target = 4U;
    entry.terminator.selector = 10U;
    entry.terminator.switch_cases = {{1U, 2U}, {2U, 3U}};

    rift::ir::BasicBlock case_one;
    case_one.id = 2U;
    case_one.instructions.push_back(
        {20U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 11U});
    case_one.terminator.kind = TerminatorKind::branch;
    case_one.terminator.target = 5U;

    rift::ir::BasicBlock case_two;
    case_two.id = 3U;
    case_two.instructions.push_back(
        {30U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 22U});
    case_two.terminator.kind = TerminatorKind::branch;
    case_two.terminator.target = 5U;

    rift::ir::BasicBlock default_case;
    default_case.id = 4U;
    default_case.instructions.push_back(
        {40U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 33U});
    default_case.terminator.kind = TerminatorKind::branch;
    default_case.terminator.target = 5U;

    rift::ir::BasicBlock merge;
    merge.id = 5U;
    merge.phis.push_back(
        {50U, ValueType::u32, {{2U, 20U}, {3U, 30U}, {4U, 40U}}});
    merge.terminator.kind = TerminatorKind::return_value;
    merge.terminator.return_value = 50U;

    GraphFunction function{
        "invalid_switch", {ValueType::u32}, false, ValueType::u32,
        {std::move(entry), std::move(case_one), std::move(case_two),
         std::move(default_case), std::move(merge)}};
    function.blocks[0].terminator.switch_cases[1].literal = 1U;
    RIFT_CHECK(!rift::ir::verify_cfg(function).empty());

    function.blocks[0].terminator.switch_cases[1].literal = 2U;
    function.blocks[4].phis[0].incoming.pop_back();
    RIFT_CHECK(!rift::ir::verify_cfg(function).empty());
}

RIFT_TEST(test_cfg_rejects_unreachable_block) {
    GraphFunction function = make_diamond();
    function.blocks.push_back(BasicBlock{
        5U, {}, {{17U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 4U}},
        {TerminatorKind::return_value, kInvalidBlock, kInvalidBlock,
         kInvalidBlock, kInvalidValue, 17U},
        kInvalidBlock, kInvalidBlock});
    RIFT_CHECK(!rift::ir::verify_cfg(function).empty());
}


RIFT_TEST(test_cfg_dce_statistics_are_per_invocation) {
    GraphFunction function = make_diamond();
    function.blocks[1].instructions.push_back(
        {17U, Opcode::add_u32, 10U, 13U, 0U});

    rift::ir::CfgOptimizationStats stats{99U, 99U};
    std::vector<rift::ir::CfgDiagnostic> diagnostics;
    RIFT_CHECK(rift::ir::eliminate_dead_values(function, stats, diagnostics));
    RIFT_CHECK(stats.instructions_removed == 1U);
    RIFT_CHECK(stats.phis_removed == 0U);

    RIFT_CHECK(rift::ir::eliminate_dead_values(function, stats, diagnostics));
    RIFT_CHECK(stats.instructions_removed == 0U);
    RIFT_CHECK(stats.phis_removed == 0U);
}


RIFT_TEST(test_cfg_optimizer_folds_constants_across_non_topological_blocks) {
    BasicBlock entry{
        10U, {}, {},
        {TerminatorKind::branch, 30U},
        kInvalidBlock, kInvalidBlock};
    BasicBlock use{
        20U, {},
        {{4U, Opcode::add_u32, 3U, 1U, 0U}},
        {TerminatorKind::return_value, kInvalidBlock, kInvalidBlock,
         kInvalidBlock, kInvalidValue, 4U},
        kInvalidBlock, kInvalidBlock};
    BasicBlock definitions{
        30U, {},
        {{1U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 4294967295U},
         {2U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 2U},
         {3U, Opcode::add_u32, 1U, 2U, 0U}},
        {TerminatorKind::branch, 20U},
        kInvalidBlock, kInvalidBlock};
    GraphFunction function{
        "non_topological_constants", {}, false, ValueType::u32,
        {std::move(entry), std::move(use), std::move(definitions)}};

    RIFT_CHECK(rift::ir::verify_cfg(function).empty());
    rift::ir::CfgOptimizationStats stats;
    std::vector<rift::ir::CfgDiagnostic> diagnostics;
    RIFT_CHECK(rift::ir::optimize_cfg(function, stats, diagnostics));
    RIFT_CHECK(diagnostics.empty());
    RIFT_CHECK(stats.instructions_folded == 2U);
    RIFT_CHECK(stats.instructions_removed == 3U);
    RIFT_CHECK(stats.phis_removed == 0U);
    RIFT_CHECK(function.blocks.size() == 3U);
    RIFT_CHECK(function.blocks[0].terminator.kind == TerminatorKind::branch);
    RIFT_CHECK(function.blocks[2].terminator.kind == TerminatorKind::branch);
    RIFT_CHECK(function.blocks[1].instructions.size() == 1U);
    RIFT_CHECK(function.blocks[1].instructions[0].opcode == Opcode::constant_u32);
    RIFT_CHECK(function.blocks[1].instructions[0].immediate == 0U);
    RIFT_CHECK(function.blocks[2].instructions.empty());
    RIFT_CHECK(rift::ir::verify_cfg(function).empty());
}

RIFT_TEST(test_cfg_optimizer_folds_boolean_branch_condition_without_rewriting_cfg) {
    BasicBlock entry{
        1U, {},
        {{1U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 42U},
         {2U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 42U},
         {3U, Opcode::equal_u32, 1U, 2U, 0U}},
        {TerminatorKind::conditional_branch, kInvalidBlock, 2U, 3U, 3U},
        kInvalidBlock, kInvalidBlock};
    BasicBlock when_true{
        2U, {},
        {{4U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 11U}},
        {TerminatorKind::return_value, kInvalidBlock, kInvalidBlock,
         kInvalidBlock, kInvalidValue, 4U},
        kInvalidBlock, kInvalidBlock};
    BasicBlock when_false{
        3U, {},
        {{5U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 22U}},
        {TerminatorKind::return_value, kInvalidBlock, kInvalidBlock,
         kInvalidBlock, kInvalidValue, 5U},
        kInvalidBlock, kInvalidBlock};
    GraphFunction function{
        "constant_branch_condition", {}, false, ValueType::u32,
        {std::move(entry), std::move(when_true), std::move(when_false)}};

    RIFT_CHECK(rift::ir::verify_cfg(function).empty());
    rift::ir::CfgOptimizationStats stats;
    std::vector<rift::ir::CfgDiagnostic> diagnostics;
    RIFT_CHECK(rift::ir::optimize_cfg(function, stats, diagnostics));
    RIFT_CHECK(diagnostics.empty());
    RIFT_CHECK(stats.instructions_folded == 1U);
    RIFT_CHECK(stats.instructions_removed == 2U);
    RIFT_CHECK(function.blocks.size() == 3U);
    RIFT_CHECK(function.blocks[0].terminator.kind ==
               TerminatorKind::conditional_branch);
    RIFT_CHECK(function.blocks[0].terminator.true_target == 2U);
    RIFT_CHECK(function.blocks[0].terminator.false_target == 3U);
    RIFT_CHECK(function.blocks[0].instructions.size() == 1U);
    RIFT_CHECK(function.blocks[0].instructions[0].opcode == Opcode::constant_bool);
    RIFT_CHECK(function.blocks[0].instructions[0].immediate == 1U);
    RIFT_CHECK(rift::ir::verify_cfg(function).empty());
}

RIFT_TEST(test_cfg_optimizer_does_not_fold_phi_or_f32_values) {
    GraphFunction diamond = make_diamond();
    rift::ir::CfgOptimizationStats diamond_stats;
    std::vector<rift::ir::CfgDiagnostic> diagnostics;
    RIFT_CHECK(rift::ir::optimize_cfg(diamond, diamond_stats, diagnostics));
    RIFT_CHECK(diamond_stats.instructions_folded == 0U);
    RIFT_CHECK(diamond.blocks[3].phis.size() == 1U);
    RIFT_CHECK(diamond.blocks[0].terminator.kind ==
               TerminatorKind::conditional_branch);

    BasicBlock entry{
        1U, {},
        {{1U, Opcode::parameter_f32, kInvalidValue, kInvalidValue, 0U},
         {2U, Opcode::parameter_f32, kInvalidValue, kInvalidValue, 1U},
         {3U, Opcode::parameter_f32, kInvalidValue, kInvalidValue, 2U},
         {4U, Opcode::add_f32, 1U, 2U, 0U},
         {5U, Opcode::multiply_f32, 4U, 3U, 0U}},
        {TerminatorKind::return_value, kInvalidBlock, kInvalidBlock,
         kInvalidBlock, kInvalidValue, 4U},
        kInvalidBlock, kInvalidBlock};
    GraphFunction f32_function{
        "f32_preservation", {ValueType::f32, ValueType::f32, ValueType::f32},
        false, ValueType::f32, {std::move(entry)}};
    rift::ir::CfgOptimizationStats f32_stats;
    RIFT_CHECK(rift::ir::optimize_cfg(f32_function, f32_stats, diagnostics));
    RIFT_CHECK(f32_stats.instructions_folded == 0U);
    RIFT_CHECK(f32_stats.instructions_removed == 1U);
    RIFT_CHECK(f32_function.blocks[0].instructions.size() == 4U);
    RIFT_CHECK(f32_function.blocks[0].instructions[3].opcode == Opcode::add_f32);
    RIFT_CHECK(rift::ir::verify_cfg(f32_function).empty());
}

RIFT_TEST(test_cfg_optimizer_composes_all_integer_and_boolean_folds_into_result) {
    BasicBlock entry{
        1U, {},
        {{1U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 10U},
         {2U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 3U},
         {3U, Opcode::constant_bool, kInvalidValue, kInvalidValue, 1U},
         {4U, Opcode::constant_bool, kInvalidValue, kInvalidValue, 0U},
         {5U, Opcode::subtract_u32, 1U, 2U, 0U},
         {6U, Opcode::multiply_u32, 1U, 2U, 0U},
         {7U, Opcode::xor_u32, 1U, 2U, 0U},
         {8U, Opcode::and_u32, 1U, 2U, 0U},
         {9U, Opcode::or_u32, 1U, 2U, 0U},
         {10U, Opcode::equal_u32, 1U, 2U, 0U},
         {11U, Opcode::unsigned_less_than_u32, 2U, 1U, 0U},
         {12U, Opcode::logical_not, 3U, kInvalidValue, 0U},
         {13U, Opcode::logical_and, 3U, 4U, 0U},
         {14U, Opcode::logical_or, 3U, 4U, 0U},
         {15U, Opcode::select_u32, 3U, 5U, 0U, 6U},
         {16U, Opcode::select_u32, 4U, 5U, 0U, 6U},
         {17U, Opcode::add_u32, 5U, 6U, 0U},
         {18U, Opcode::add_u32, 7U, 8U, 0U},
         {19U, Opcode::add_u32, 9U, 10U, 0U},
         {20U, Opcode::add_u32, 11U, 12U, 0U},
         {21U, Opcode::add_u32, 13U, 14U, 0U},
         {22U, Opcode::add_u32, 15U, 16U, 0U},
         {23U, Opcode::add_u32, 17U, 18U, 0U},
         {24U, Opcode::add_u32, 19U, 20U, 0U},
         {25U, Opcode::add_u32, 21U, 22U, 0U},
         {26U, Opcode::add_u32, 23U, 24U, 0U},
         {27U, Opcode::add_u32, 26U, 25U, 0U}},
        {TerminatorKind::return_value, kInvalidBlock, kInvalidBlock,
         kInvalidBlock, kInvalidValue, 27U},
        kInvalidBlock, kInvalidBlock};
    GraphFunction function{
        "composed_constant_folds", {}, false, ValueType::u32,
        {std::move(entry)}};

    RIFT_CHECK(rift::ir::verify_cfg(function).empty());
    rift::ir::CfgOptimizationStats stats;
    std::vector<rift::ir::CfgDiagnostic> diagnostics;
    RIFT_CHECK(rift::ir::optimize_cfg(function, stats, diagnostics));
    RIFT_CHECK(diagnostics.empty());
    RIFT_CHECK(stats.instructions_folded == 23U);
    RIFT_CHECK(stats.instructions_removed == 26U);
    RIFT_CHECK(stats.phis_removed == 0U);
    RIFT_CHECK(function.blocks[0].instructions.size() == 1U);
    RIFT_CHECK(function.blocks[0].instructions[0].result == 27U);
    RIFT_CHECK(function.blocks[0].instructions[0].opcode == Opcode::constant_u32);
    RIFT_CHECK(function.blocks[0].instructions[0].immediate == 98U);
    RIFT_CHECK(rift::ir::verify_cfg(function).empty());
}

RIFT_TEST(test_cfg_optimizer_rejects_invalid_graph_without_mutation) {
    GraphFunction function = make_diamond();
    function.blocks[3].phis[0].incoming.pop_back();
    const std::size_t original_phi_inputs =
        function.blocks[3].phis[0].incoming.size();
    rift::ir::CfgOptimizationStats stats{99U, 99U, 99U};
    std::vector<rift::ir::CfgDiagnostic> diagnostics;
    RIFT_CHECK(!rift::ir::optimize_cfg(function, stats, diagnostics));
    RIFT_CHECK(!diagnostics.empty());
    RIFT_CHECK(stats.instructions_removed == 0U);
    RIFT_CHECK(stats.phis_removed == 0U);
    RIFT_CHECK(stats.instructions_folded == 0U);
    RIFT_CHECK(function.blocks[3].phis[0].incoming.size() ==
               original_phi_inputs);
}


RIFT_TEST(test_cfg_optimizer_eliminates_chained_u32_algebraic_identities) {
    BasicBlock entry{
        1U, {},
        {{1U, Opcode::parameter_u32, kInvalidValue, kInvalidValue, 0U},
         {2U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 0U},
         {3U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 1U},
         {4U, Opcode::constant_u32, kInvalidValue, kInvalidValue, UINT32_MAX},
         {5U, Opcode::add_u32, 1U, 2U, 0U},
         {6U, Opcode::multiply_u32, 5U, 3U, 0U},
         {7U, Opcode::xor_u32, 6U, 2U, 0U},
         {8U, Opcode::and_u32, 7U, 4U, 0U},
         {9U, Opcode::or_u32, 8U, 2U, 0U},
         {10U, Opcode::subtract_u32, 9U, 9U, 0U}},
        {TerminatorKind::return_value, kInvalidBlock, kInvalidBlock,
         kInvalidBlock, kInvalidValue, 10U},
        kInvalidBlock, kInvalidBlock};
    GraphFunction function{
        "identity_chain", {ValueType::u32}, false, ValueType::u32,
        {std::move(entry)}};

    RIFT_CHECK(rift::ir::verify_cfg(function).empty());
    rift::ir::CfgOptimizationStats stats;
    std::vector<rift::ir::CfgDiagnostic> diagnostics;
    RIFT_CHECK(rift::ir::optimize_cfg(function, stats, diagnostics));
    RIFT_CHECK(diagnostics.empty());
    RIFT_CHECK(stats.instructions_folded == 1U);
    RIFT_CHECK(stats.instructions_removed == 8U);
    RIFT_CHECK(function.blocks[0].instructions.size() == 2U);
    RIFT_CHECK(function.blocks[0].instructions[0].opcode ==
               Opcode::parameter_u32);
    RIFT_CHECK(function.blocks[0].instructions[1].opcode ==
               Opcode::constant_u32);
    RIFT_CHECK(function.blocks[0].instructions[1].immediate == 0U);
    RIFT_CHECK(function.blocks[0].terminator.return_value == 10U);
    RIFT_CHECK(rift::ir::verify_cfg(function).empty());
}

RIFT_TEST(test_cfg_optimizer_folds_every_supported_integer_and_boolean_opcode) {
    BasicBlock entry{
        1U, {},
        {{1U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 10U},
         {2U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 3U},
         {3U, Opcode::constant_bool, kInvalidValue, kInvalidValue, 1U},
         {4U, Opcode::constant_bool, kInvalidValue, kInvalidValue, 0U},
         {5U, Opcode::subtract_u32, 1U, 2U, 0U},
         {6U, Opcode::multiply_u32, 1U, 2U, 0U},
         {7U, Opcode::xor_u32, 1U, 2U, 0U},
         {8U, Opcode::and_u32, 1U, 2U, 0U},
         {9U, Opcode::or_u32, 1U, 2U, 0U},
         {10U, Opcode::equal_u32, 1U, 2U, 0U},
         {11U, Opcode::unsigned_less_than_u32, 2U, 1U, 0U},
         {12U, Opcode::logical_not, 3U, kInvalidValue, 0U},
         {13U, Opcode::logical_and, 3U, 4U, 0U},
         {14U, Opcode::logical_or, 3U, 4U, 0U},
         {15U, Opcode::select_u32, 3U, 5U, 0U, 6U},
         {16U, Opcode::select_u32, 4U, 5U, 0U, 6U}},
        {TerminatorKind::return_value, kInvalidBlock, kInvalidBlock,
         kInvalidBlock, kInvalidValue, 16U},
        kInvalidBlock, kInvalidBlock};
    GraphFunction function{
        "all_integer_boolean_folds", {}, false, ValueType::u32,
        {std::move(entry)}};

    RIFT_CHECK(rift::ir::verify_cfg(function).empty());
    rift::ir::CfgOptimizationStats stats;
    std::vector<rift::ir::CfgDiagnostic> diagnostics;
    RIFT_CHECK(rift::ir::optimize_cfg(function, stats, diagnostics));
    RIFT_CHECK(diagnostics.empty());
    RIFT_CHECK(stats.instructions_folded == 12U);
    RIFT_CHECK(stats.instructions_removed == 15U);
    RIFT_CHECK(function.blocks[0].instructions.size() == 1U);
    RIFT_CHECK(function.blocks[0].instructions[0].result == 16U);
    RIFT_CHECK(function.blocks[0].instructions[0].opcode == Opcode::constant_u32);
    RIFT_CHECK(function.blocks[0].instructions[0].immediate == 30U);
    RIFT_CHECK(rift::ir::verify_cfg(function).empty());
}



RIFT_TEST(test_cfg_optimizer_preserves_u32_semantics_across_boundary_inputs) {
    const auto make_function = [] {
        BasicBlock entry{
            1U, {},
            {{1U, Opcode::parameter_u32, kInvalidValue, kInvalidValue, 0U},
             {2U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 0U},
             {3U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 1U},
             {4U, Opcode::constant_u32, kInvalidValue, kInvalidValue, UINT32_MAX},
             {5U, Opcode::add_u32, 1U, 2U, 0U},
             {6U, Opcode::multiply_u32, 5U, 3U, 0U},
             {7U, Opcode::xor_u32, 6U, 2U, 0U},
             {8U, Opcode::and_u32, 7U, 4U, 0U},
             {9U, Opcode::or_u32, 8U, 2U, 0U},
             {10U, Opcode::subtract_u32, 9U, 9U, 0U}},
            {TerminatorKind::return_value, kInvalidBlock, kInvalidBlock,
             kInvalidBlock, kInvalidValue, 10U},
            kInvalidBlock, kInvalidBlock};
        return GraphFunction{"u32_semantic_regression", {ValueType::u32},
                             false, ValueType::u32, {std::move(entry)}};
    };

    const auto evaluate = [](const GraphFunction& function,
                             const std::uint32_t input,
                             std::uint32_t& output) {
        std::unordered_map<rift::ir::ValueId, std::uint32_t> values;
        for (const auto& instruction : function.blocks[0].instructions) {
            std::uint32_t lhs = 0U;
            std::uint32_t rhs = 0U;
            if (instruction.src0 != kInvalidValue) {
                const auto found = values.find(instruction.src0);
                if (found == values.end()) return false;
                lhs = found->second;
            }
            if (instruction.src1 != kInvalidValue) {
                const auto found = values.find(instruction.src1);
                if (found == values.end()) return false;
                rhs = found->second;
            }
            std::uint32_t result = instruction.immediate;
            switch (instruction.opcode) {
            case Opcode::parameter_u32: result = input; break;
            case Opcode::constant_u32: break;
            case Opcode::add_u32: result = lhs + rhs; break;
            case Opcode::subtract_u32: result = lhs - rhs; break;
            case Opcode::multiply_u32: result = lhs * rhs; break;
            case Opcode::xor_u32: result = lhs ^ rhs; break;
            case Opcode::and_u32: result = lhs & rhs; break;
            case Opcode::or_u32: result = lhs | rhs; break;
            default: return false;
            }
            values.emplace(instruction.result, result);
        }
        const auto returned =
            values.find(function.blocks[0].terminator.return_value);
        if (returned == values.end()) return false;
        output = returned->second;
        return true;
    };

    const std::uint32_t inputs[] = {
        0U, 1U, 2U, 3U, 7U, 0x7fffffffU, 0x80000000U,
        0xfffffffeU, 0xffffffffU, 0x55555555U, 0xaaaaaaaaU};
    for (const std::uint32_t input : inputs) {
        GraphFunction original = make_function();
        GraphFunction optimized = original;
        rift::ir::CfgOptimizationStats stats;
        std::vector<rift::ir::CfgDiagnostic> diagnostics;
        RIFT_CHECK(rift::ir::optimize_cfg(
            optimized, stats, diagnostics));
        RIFT_CHECK(diagnostics.empty());
        std::uint32_t before = 0U;
        std::uint32_t after = 0U;
        RIFT_CHECK(evaluate(original, input, before));
        RIFT_CHECK(evaluate(optimized, input, after));
        RIFT_CHECK(before == after);
    }
}


RIFT_TEST(test_cfg_global_value_numbering_respects_dominance) {
    using namespace rift::ir;

    // The second add is commutatively identical to the first. Its result is
    // consumed, so the test proves operand rewriting as well as deletion.
    BasicBlock local{
        0U, {},
        {{1U, Opcode::parameter_u32, kInvalidValue, kInvalidValue, 0U},
         {2U, Opcode::parameter_u32, kInvalidValue, kInvalidValue, 1U},
         {3U, Opcode::add_u32, 1U, 2U, 0U},
         {4U, Opcode::add_u32, 2U, 1U, 0U},
         {5U, Opcode::multiply_u32, 3U, 4U, 0U}},
        {TerminatorKind::return_value, kInvalidBlock, kInvalidBlock,
         kInvalidBlock, kInvalidValue, 5U},
        kInvalidBlock, kInvalidBlock};
    GraphFunction local_function{
        "local_gvn", {ValueType::u32, ValueType::u32}, false,
        ValueType::u32, {std::move(local)}};
    CfgOptimizationStats local_stats;
    std::vector<CfgDiagnostic> diagnostics;
    RIFT_CHECK(optimize_cfg(local_function, local_stats, diagnostics));
    RIFT_CHECK(diagnostics.empty());
    RIFT_CHECK(local_stats.common_subexpressions_removed == 1U);
    RIFT_CHECK(local_function.blocks[0U].instructions.size() == 4U);
    bool saw_multiply = false;
    for (const Instruction& instruction :
         local_function.blocks[0U].instructions) {
        RIFT_CHECK(instruction.result != 4U);
        if (instruction.result == 5U) {
            saw_multiply = true;
            RIFT_CHECK(instruction.src0 == 3U);
            RIFT_CHECK(instruction.src1 == 3U);
        }
    }
    RIFT_CHECK(saw_multiply);

    // A definition in the entry block dominates both successors. The second
    // add must therefore reuse it, including on the predecessor-specific phi
    // input of the join block.
    BasicBlock entry{
        10U, {},
        {{11U, Opcode::parameter_u32, kInvalidValue, kInvalidValue, 0U},
         {12U, Opcode::parameter_u32, kInvalidValue, kInvalidValue, 1U},
         {13U, Opcode::parameter_bool, kInvalidValue, kInvalidValue, 2U},
         {14U, Opcode::add_u32, 11U, 12U, 0U}},
        {TerminatorKind::conditional_branch, kInvalidBlock, 20U, 30U, 13U},
        kInvalidBlock, kInvalidBlock};
    BasicBlock left{
        20U, {},
        {{21U, Opcode::add_u32, 12U, 11U, 0U}},
        {TerminatorKind::branch, 40U},
        kInvalidBlock, kInvalidBlock};
    BasicBlock right{
        30U, {}, {},
        {TerminatorKind::branch, 40U},
        kInvalidBlock, kInvalidBlock};
    BasicBlock join{
        40U,
        {{41U, ValueType::u32, {{20U, 21U}, {30U, 14U}}}},
        {},
        {TerminatorKind::return_value, kInvalidBlock, kInvalidBlock,
         kInvalidBlock, kInvalidValue, 41U},
        kInvalidBlock, kInvalidBlock};
    GraphFunction dominated_function{
        "dominated_gvn",
        {ValueType::u32, ValueType::u32, ValueType::boolean},
        false, ValueType::u32,
        {std::move(entry), std::move(left), std::move(right), std::move(join)}};
    CfgOptimizationStats dominated_stats;
    diagnostics.clear();
    RIFT_CHECK(optimize_cfg(
        dominated_function, dominated_stats, diagnostics));
    RIFT_CHECK(diagnostics.empty());
    RIFT_CHECK(dominated_stats.common_subexpressions_removed == 1U);
    RIFT_CHECK(dominated_function.blocks[1U].instructions.empty());
    RIFT_CHECK(dominated_function.blocks[3U].phis.size() == 1U);
    RIFT_CHECK(dominated_function.blocks[3U].phis[0U].incoming[0U].value ==
               14U);
    RIFT_CHECK(dominated_function.blocks[3U].phis[0U].incoming[1U].value ==
               14U);
    RIFT_CHECK(verify_cfg(dominated_function).empty());

    // Expressions computed in sibling branches are not mutually available:
    // neither definition dominates the other branch or the join.
    BasicBlock sibling_entry{
        50U, {},
        {{51U, Opcode::parameter_u32, kInvalidValue, kInvalidValue, 0U},
         {52U, Opcode::parameter_u32, kInvalidValue, kInvalidValue, 1U},
         {53U, Opcode::parameter_bool, kInvalidValue, kInvalidValue, 2U}},
        {TerminatorKind::conditional_branch, kInvalidBlock, 60U, 70U, 53U},
        kInvalidBlock, kInvalidBlock};
    BasicBlock sibling_left{
        60U, {},
        {{61U, Opcode::add_u32, 51U, 52U, 0U}},
        {TerminatorKind::branch, 80U},
        kInvalidBlock, kInvalidBlock};
    BasicBlock sibling_right{
        70U, {},
        {{71U, Opcode::add_u32, 51U, 52U, 0U}},
        {TerminatorKind::branch, 80U},
        kInvalidBlock, kInvalidBlock};
    BasicBlock sibling_join{
        80U,
        {{81U, ValueType::u32, {{60U, 61U}, {70U, 71U}}}},
        {},
        {TerminatorKind::return_value, kInvalidBlock, kInvalidBlock,
         kInvalidBlock, kInvalidValue, 81U},
        kInvalidBlock, kInvalidBlock};
    GraphFunction sibling_function{
        "sibling_gvn",
        {ValueType::u32, ValueType::u32, ValueType::boolean},
        false, ValueType::u32,
        {std::move(sibling_entry), std::move(sibling_left),
         std::move(sibling_right), std::move(sibling_join)}};
    CfgOptimizationStats sibling_stats;
    diagnostics.clear();
    RIFT_CHECK(optimize_cfg(
        sibling_function, sibling_stats, diagnostics));
    RIFT_CHECK(diagnostics.empty());
    RIFT_CHECK(sibling_stats.common_subexpressions_removed == 0U);
    RIFT_CHECK(sibling_function.blocks[1U].instructions.size() == 1U);
    RIFT_CHECK(sibling_function.blocks[2U].instructions.size() == 1U);
    RIFT_CHECK(verify_cfg(sibling_function).empty());
}


RIFT_TEST(test_cfg_global_value_numbering_handles_loop_and_switch_edges) {
    using namespace rift::ir;

    // The entry expression dominates the loop header and body, including the
    // back-edge. Reuse must not depend on physical block order.
    BasicBlock entry{
        10U, {},
        {{11U, Opcode::parameter_u32, kInvalidValue, kInvalidValue, 0U},
         {12U, Opcode::parameter_u32, kInvalidValue, kInvalidValue, 1U},
         {13U, Opcode::parameter_bool, kInvalidValue, kInvalidValue, 2U},
         {14U, Opcode::add_u32, 11U, 12U, 0U}},
        {TerminatorKind::branch, 20U},
        kInvalidBlock, kInvalidBlock};
    BasicBlock header{
        20U,
        {{21U, ValueType::u32, {{10U, 11U}, {30U, 32U}}}},
        {{22U, Opcode::add_u32, 12U, 11U, 0U}},
        {TerminatorKind::conditional_branch, kInvalidBlock, 30U, 40U, 13U},
        40U, 30U};
    BasicBlock body{
        30U, {},
        {{31U, Opcode::add_u32, 11U, 12U, 0U},
         {32U, Opcode::add_u32, 21U, 31U, 0U}},
        {TerminatorKind::branch, 20U},
        kInvalidBlock, kInvalidBlock};
    BasicBlock exit{
        40U, {},
        {},
        {TerminatorKind::return_value, kInvalidBlock, kInvalidBlock,
         kInvalidBlock, kInvalidValue, 21U},
        kInvalidBlock, kInvalidBlock};
    GraphFunction loop{
        "loop_gvn", {ValueType::u32, ValueType::u32, ValueType::boolean},
        false, ValueType::u32,
        {std::move(entry), std::move(header), std::move(body), std::move(exit)}};

    RIFT_CHECK(verify_cfg(loop).empty());
    CfgOptimizationStats loop_stats;
    std::vector<CfgDiagnostic> diagnostics;
    RIFT_CHECK(optimize_cfg(loop, loop_stats, diagnostics));
    RIFT_CHECK(diagnostics.empty());
    RIFT_CHECK(loop_stats.common_subexpressions_removed == 2U);
    RIFT_CHECK(loop.blocks[1U].instructions.empty());
    RIFT_CHECK(loop.blocks[2U].instructions.size() == 1U);
    RIFT_CHECK(loop.blocks[2U].instructions[0U].result == 32U);
    RIFT_CHECK(loop.blocks[2U].instructions[0U].src0 == 21U);
    RIFT_CHECK(loop.blocks[2U].instructions[0U].src1 == 14U);
    RIFT_CHECK(loop.blocks[1U].phis[0U].incoming[1U].value == 32U);
    RIFT_CHECK(verify_cfg(loop).empty());

    // A switch's default and explicit case edges share a dominating
    // expression. Each predecessor-specific phi input must be rewritten.
    BasicBlock switch_entry{
        1U, {},
        {{11U, Opcode::parameter_u32, kInvalidValue, kInvalidValue, 0U},
         {12U, Opcode::parameter_u32, kInvalidValue, kInvalidValue, 1U},
         {13U, Opcode::parameter_u32, kInvalidValue, kInvalidValue, 2U},
         {14U, Opcode::add_u32, 11U, 12U, 0U}},
        {TerminatorKind::switch_branch, 40U, kInvalidBlock, kInvalidBlock,
         kInvalidValue, kInvalidValue, {{1U, 20U}, {2U, 30U}}, 13U},
        50U, kInvalidBlock};
    BasicBlock case_one{
        20U, {},
        {{21U, Opcode::add_u32, 12U, 11U, 0U}},
        {TerminatorKind::branch, 50U},
        kInvalidBlock, kInvalidBlock};
    BasicBlock case_two{
        30U, {},
        {{31U, Opcode::add_u32, 11U, 12U, 0U}},
        {TerminatorKind::branch, 50U},
        kInvalidBlock, kInvalidBlock};
    BasicBlock default_case{
        40U, {},
        {{41U, Opcode::add_u32, 12U, 11U, 0U}},
        {TerminatorKind::branch, 50U},
        kInvalidBlock, kInvalidBlock};
    BasicBlock merge{
        50U,
        {{51U, ValueType::u32,
          {{20U, 21U}, {30U, 31U}, {40U, 41U}}}},
        {},
        {TerminatorKind::return_value, kInvalidBlock, kInvalidBlock,
         kInvalidBlock, kInvalidValue, 51U},
        kInvalidBlock, kInvalidBlock};
    GraphFunction switch_function{
        "switch_gvn", {ValueType::u32, ValueType::u32, ValueType::u32},
        false, ValueType::u32,
        {std::move(switch_entry), std::move(case_one), std::move(case_two),
         std::move(default_case), std::move(merge)}};

    RIFT_CHECK(verify_cfg(switch_function).empty());
    CfgOptimizationStats switch_stats;
    diagnostics.clear();
    RIFT_CHECK(optimize_cfg(switch_function, switch_stats, diagnostics));
    RIFT_CHECK(diagnostics.empty());
    RIFT_CHECK(switch_stats.common_subexpressions_removed == 3U);
    RIFT_CHECK(switch_function.blocks[1U].instructions.empty());
    RIFT_CHECK(switch_function.blocks[2U].instructions.empty());
    RIFT_CHECK(switch_function.blocks[3U].instructions.empty());
    const PhiNode& result_phi = switch_function.blocks[4U].phis[0U];
    RIFT_CHECK(result_phi.incoming.size() == 3U);
    RIFT_CHECK(result_phi.incoming[0U].value == 14U);
    RIFT_CHECK(result_phi.incoming[1U].value == 14U);
    RIFT_CHECK(result_phi.incoming[2U].value == 14U);
    RIFT_CHECK(verify_cfg(switch_function).empty());
}

RIFT_TEST(test_cfg_global_value_numbering_merges_dominated_literal_constants) {
    using namespace rift::ir;

    BasicBlock entry{
        1U, {},
        {{1U, Opcode::parameter_bool, kInvalidValue, kInvalidValue, 0U},
         {2U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 17U},
         {3U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 17U}},
        {TerminatorKind::branch, 20U},
        kInvalidBlock, kInvalidBlock};
    BasicBlock child{
        20U, {},
        {{4U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 17U},
         {5U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 23U},
         {6U, Opcode::select_u32, 1U, 4U, 0U, 5U}},
        {TerminatorKind::return_value, kInvalidBlock, kInvalidBlock,
         kInvalidBlock, kInvalidValue, 6U},
        kInvalidBlock, kInvalidBlock};
    GraphFunction function{
        "dominated_literal_gvn", {ValueType::boolean}, false,
        ValueType::u32, {std::move(entry), std::move(child)}};

    RIFT_CHECK(verify_cfg(function).empty());
    CfgOptimizationStats stats;
    std::vector<CfgDiagnostic> diagnostics;
    RIFT_CHECK(optimize_cfg(function, stats, diagnostics));
    RIFT_CHECK(diagnostics.empty());
    RIFT_CHECK(stats.common_subexpressions_removed == 2U);
    RIFT_CHECK(stats.instructions_removed == 2U);

    const BasicBlock& optimized_entry = function.blocks[0U];
    const BasicBlock& optimized_child = function.blocks[1U];
    RIFT_CHECK(optimized_entry.instructions.size() == 2U);
    RIFT_CHECK(optimized_child.instructions.size() == 2U);
    RIFT_CHECK(optimized_entry.instructions[1U].result == 2U);
    RIFT_CHECK(optimized_child.instructions[0U].result == 5U);
    RIFT_CHECK(optimized_child.instructions[1U].result == 6U);
    RIFT_CHECK(optimized_child.instructions[1U].src1 == 2U);
    RIFT_CHECK(optimized_child.instructions[1U].src2 == 5U);
    RIFT_CHECK(verify_cfg(function).empty());
}


RIFT_TEST(test_cfg_optimizer_folds_constant_phi_nodes) {
    using namespace rift::ir;

    const auto make_function = [](const std::uint32_t right_value) {
        BasicBlock entry{
            1U, {},
            {{1U, Opcode::parameter_bool, kInvalidValue, kInvalidValue, 0U},
             {2U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 19U},
             {3U, Opcode::constant_u32, kInvalidValue, kInvalidValue, right_value}},
            {TerminatorKind::conditional_branch, kInvalidBlock, 10U, 20U, 1U},
            30U, kInvalidBlock};
        BasicBlock left{
            10U, {}, {},
            {TerminatorKind::branch, 30U},
            kInvalidBlock, kInvalidBlock};
        BasicBlock right{
            20U, {}, {},
            {TerminatorKind::branch, 30U},
            kInvalidBlock, kInvalidBlock};
        BasicBlock join{
            30U,
            {{4U, ValueType::u32, {{10U, 2U}, {20U, 3U}}}},
            {},
            {TerminatorKind::return_value, kInvalidBlock, kInvalidBlock,
             kInvalidBlock, kInvalidValue, 4U},
            kInvalidBlock, kInvalidBlock};
        return GraphFunction{
            "constant_phi", {ValueType::boolean}, false, ValueType::u32,
            {std::move(entry), std::move(left), std::move(right), std::move(join)}};
    };

    GraphFunction equivalent = make_function(19U);
    RIFT_CHECK(verify_cfg(equivalent).empty());
    CfgOptimizationStats equivalent_stats;
    std::vector<CfgDiagnostic> diagnostics;
    RIFT_CHECK(optimize_cfg(equivalent, equivalent_stats, diagnostics));
    RIFT_CHECK(diagnostics.empty());
    RIFT_CHECK(equivalent_stats.phis_folded == 1U);
    RIFT_CHECK(equivalent_stats.common_subexpressions_removed == 2U);
    RIFT_CHECK(equivalent_stats.instructions_removed == 2U);
    RIFT_CHECK(equivalent.blocks[3U].phis.empty());
    RIFT_CHECK(equivalent.blocks[3U].instructions.empty());
    RIFT_CHECK(equivalent.blocks[3U].terminator.return_value == 2U);
    RIFT_CHECK(verify_cfg(equivalent).empty());

    GraphFunction distinct = make_function(27U);
    RIFT_CHECK(verify_cfg(distinct).empty());
    CfgOptimizationStats distinct_stats;
    diagnostics.clear();
    RIFT_CHECK(optimize_cfg(distinct, distinct_stats, diagnostics));
    RIFT_CHECK(diagnostics.empty());
    RIFT_CHECK(distinct_stats.phis_folded == 0U);
    RIFT_CHECK(distinct.blocks[3U].phis.size() == 1U);
    RIFT_CHECK(distinct.blocks[3U].phis[0U].incoming[0U].value == 2U);
    RIFT_CHECK(distinct.blocks[3U].phis[0U].incoming[1U].value == 3U);
    RIFT_CHECK(verify_cfg(distinct).empty());
}
