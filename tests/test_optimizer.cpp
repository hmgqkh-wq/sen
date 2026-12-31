#include "test_support.hpp"

#include "rift/ir/passes.hpp"

#include <cstdint>

using rift::ir::Function;
using rift::ir::Instruction;
using rift::ir::Opcode;
using rift::ir::OptimizationStats;
using rift::ir::kInvalidValue;

RIFT_TEST(test_optimizer_folds_integer_expression) {
    Function function{
        "fold",
        {{1U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 6U},
         {2U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 7U},
         {3U, Opcode::multiply_u32, 1U, 2U, 0U},
         {4U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 5U},
         {5U, Opcode::add_u32, 3U, 4U, 0U}},
        {5U}};
    OptimizationStats stats;
    std::vector<rift::ir::Diagnostic> diagnostics;
    RIFT_CHECK(rift::ir::optimize(function, stats, diagnostics));
    RIFT_CHECK(diagnostics.empty());
    RIFT_CHECK(stats.folded_instructions == 2U);
    RIFT_CHECK(function.instructions.size() == 1U);
    RIFT_CHECK(function.instructions.front().opcode == Opcode::constant_u32);
    RIFT_CHECK(function.instructions.front().immediate == 47U);
}

RIFT_TEST(test_optimizer_uses_defined_unsigned_wraparound) {
    Function function{
        "wrap",
        {{1U, Opcode::constant_u32, kInvalidValue, kInvalidValue, UINT32_MAX},
         {2U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 1U},
         {3U, Opcode::add_u32, 1U, 2U, 0U}},
        {3U}};
    OptimizationStats stats;
    std::vector<rift::ir::Diagnostic> diagnostics;
    RIFT_CHECK(rift::ir::optimize(function, stats, diagnostics));
    RIFT_CHECK(function.instructions.size() == 1U);
    RIFT_CHECK(function.instructions.front().immediate == 0U);
}

RIFT_TEST(test_optimizer_removes_dead_pure_instructions) {
    Function function{
        "dce",
        {{1U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 9U},
         {2U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 10U},
         {3U, Opcode::add_u32, 1U, 2U, 0U}},
        {1U}};
    OptimizationStats stats;
    std::vector<rift::ir::Diagnostic> diagnostics;
    RIFT_CHECK(rift::ir::optimize(function, stats, diagnostics));
    RIFT_CHECK(function.instructions.size() == 1U);
    RIFT_CHECK(function.instructions.front().result == 1U);
    RIFT_CHECK(stats.removed_instructions == 2U);
}
