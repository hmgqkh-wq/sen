#include "test_support.hpp"

#include "rift/ir/passes.hpp"

using rift::ir::Function;
using rift::ir::Instruction;
using rift::ir::Opcode;
using rift::ir::kInvalidValue;

RIFT_TEST(test_ir_accepts_valid_ssa) {
    Function function{
        "valid",
        {{1U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 3U},
         {2U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 4U},
         {3U, Opcode::add_u32, 1U, 2U, 0U}},
        {3U}};
    RIFT_CHECK(rift::ir::verify(function).empty());
}

RIFT_TEST(test_ir_rejects_use_before_definition) {
    Function function{
        "bad_order",
        {{3U, Opcode::add_u32, 1U, 2U, 0U},
         {1U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 3U},
         {2U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 4U}},
        {3U}};
    RIFT_CHECK(!rift::ir::verify(function).empty());
}

RIFT_TEST(test_ir_rejects_duplicate_definition) {
    Function function{
        "duplicate",
        {{1U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 1U},
         {1U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 2U}},
        {1U}};
    RIFT_CHECK(!rift::ir::verify(function).empty());
}
