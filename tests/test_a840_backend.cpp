#include "test_support.hpp"

#include "rift/backend/a840_scalar_backend.hpp"
#include "rift/ir/passes.hpp"

#include <cstdint>
#include <limits>
#include <vector>

namespace {

rift::ir::Function make_add_xor_function() {
    using namespace rift::ir;
    return Function{
        "add_then_xor",
        {
            {1U, Opcode::parameter_u32, kInvalidValue, kInvalidValue, 0U},
            {2U, Opcode::parameter_u32, kInvalidValue, kInvalidValue, 1U},
            {3U, Opcode::add_u32, 1U, 2U, 0U},
            {4U, Opcode::xor_u32, 3U, 2U, 0U}
        },
        {4U},
        {ValueType::u32, ValueType::u32}
    };
}

} // namespace

RIFT_TEST(test_a840_cat2_encoder_and_decoder_round_trip_strict_gpr_fields) {
    using namespace rift::backend;
    const A840Cat2Instruction instruction{
        A840Cat2Opcode::add_u, 3U, 1U, 2U};
    const auto encoded = encode_a840_cat2(instruction);
    RIFT_CHECK(encoded.has_value());

    const std::uint64_t expected =
        (std::uint64_t{0b010U} << 61U) |
        (std::uint64_t{1U} << 52U) |
        (std::uint64_t{1U} << 51U) |
        (std::uint64_t{1U} << 43U) |
        (std::uint64_t{0x10U} << 53U) |
        (std::uint64_t{3U} << 32U) |
        (std::uint64_t{2U} << 16U) |
        std::uint64_t{1U};
    RIFT_CHECK(*encoded == expected);

    const auto decoded = decode_a840_cat2(*encoded);
    RIFT_CHECK(decoded.has_value());
    RIFT_CHECK(decoded->opcode == A840Cat2Opcode::add_u);
    RIFT_CHECK(decoded->destination == 3U);
    RIFT_CHECK(decoded->source0 == 1U);
    RIFT_CHECK(decoded->source1 == 2U);
    RIFT_CHECK(!decoded->source0_last_use);
    RIFT_CHECK(!decoded->source1_last_use);

    RIFT_CHECK(!decode_a840_cat2(0U).has_value());
    RIFT_CHECK(!decode_a840_cat2(*encoded | (std::uint64_t{1U} << 42U)).has_value());
    RIFT_CHECK(!decode_a840_cat2(*encoded & ~(std::uint64_t{1U} << 52U)).has_value());
}

RIFT_TEST(test_a840_machine_lowering_maps_supported_scalar_ir_only) {
    const auto lowered =
        rift::backend::lower_a840_machine_ir(make_add_xor_function());
    RIFT_CHECK(lowered.success);
    RIFT_CHECK(lowered.program.name == "add_then_xor");
    RIFT_CHECK(lowered.program.parameter_values.size() == 2U);
    RIFT_CHECK(lowered.program.parameter_values[0U] == 1U);
    RIFT_CHECK(lowered.program.parameter_values[1U] == 2U);
    RIFT_CHECK(lowered.program.instructions.size() == 2U);
    RIFT_CHECK(lowered.program.instructions[0U].opcode ==
               rift::backend::A840Cat2Opcode::add_u);
    RIFT_CHECK(lowered.program.instructions[1U].opcode ==
               rift::backend::A840Cat2Opcode::xor_b);
}

RIFT_TEST(test_a840_machine_lowering_preserves_parameter_index_order) {
    using namespace rift::ir;
    Function function{
        "reordered_parameters",
        {
            {10U, Opcode::parameter_u32, kInvalidValue, kInvalidValue, 1U},
            {20U, Opcode::parameter_u32, kInvalidValue, kInvalidValue, 0U},
            {30U, Opcode::subtract_u32, 20U, 10U, 0U}
        },
        {30U},
        {ValueType::u32, ValueType::u32}
    };
    RIFT_CHECK(verify(function).empty());
    const auto lowered = rift::backend::lower_a840_machine_ir(function);
    RIFT_CHECK(lowered.success);
    RIFT_CHECK(lowered.program.parameter_values.size() == 2U);
    RIFT_CHECK(lowered.program.parameter_values[0U] == 20U);
    RIFT_CHECK(lowered.program.parameter_values[1U] == 10U);

    const auto compiled = rift::backend::compile_a840_scalar_alu_candidate(
        function, {rift::platform::kAdreno840ChipId, 4U});
    RIFT_CHECK(compiled.success);
    RIFT_CHECK(compiled.parameter_registers.size() == 2U);
    const auto assignment_for = [&compiled](const ValueId value) {
        for (const auto& item : compiled.assignments)
            if (item.value == value) return item.physical_register;
        return std::uint8_t{0xffU};
    };
    RIFT_CHECK(compiled.parameter_registers[0U] == assignment_for(20U));
    RIFT_CHECK(compiled.parameter_registers[1U] == assignment_for(10U));
}
RIFT_TEST(test_a840_scalar_candidate_compiler_allocates_gprs_and_emits_cat2_words) {
    using namespace rift::backend;
    const A840ScalarCompileResult result =
        compile_a840_scalar_alu_candidate(
            make_add_xor_function(),
            {rift::platform::kAdreno840ChipId, 3U});
    RIFT_CHECK(result.success);
    RIFT_CHECK(result.candidate_only);
    RIFT_CHECK(!result.complete_shader);
    RIFT_CHECK(!result.device_executable);
    RIFT_CHECK(result.instruction_words.size() == 2U);
    RIFT_CHECK(result.peak_live_gprs == 3U);
    RIFT_CHECK(result.return_register < 3U);

    const auto first = decode_a840_cat2(result.instruction_words[0U]);
    const auto second = decode_a840_cat2(result.instruction_words[1U]);
    RIFT_CHECK(first.has_value());
    RIFT_CHECK(second.has_value());
    RIFT_CHECK(first->opcode == A840Cat2Opcode::add_u);
    RIFT_CHECK(second->opcode == A840Cat2Opcode::xor_b);

    const auto register_of = [&result](const rift::ir::ValueId value) {
        for (const auto& item : result.assignments)
            if (item.value == value) return item.physical_register;
        return std::uint8_t{0xffU};
    };
    RIFT_CHECK(first->destination == register_of(3U));
    RIFT_CHECK(first->source0 == register_of(1U));
    RIFT_CHECK(first->source1 == register_of(2U));
    RIFT_CHECK(second->destination == register_of(4U));
    RIFT_CHECK(second->source0 == register_of(3U));
    RIFT_CHECK(second->source1 == register_of(2U));
    RIFT_CHECK(result.return_register == register_of(4U));
}

RIFT_TEST(test_a840_scalar_candidate_uses_private_optimized_ir_before_allocation) {
    using namespace rift::ir;
    Function function{
        "optimized_add_candidate",
        {
            {1U, Opcode::parameter_u32, kInvalidValue, kInvalidValue, 0U},
            {2U, Opcode::parameter_u32, kInvalidValue, kInvalidValue, 1U},
            {3U, Opcode::constant_u32, kInvalidValue, kInvalidValue, 0U},
            {4U, Opcode::add_u32, 1U, 3U, 0U},
            {5U, Opcode::add_u32, 1U, 2U, 0U},
            {6U, Opcode::add_u32, 1U, 2U, 0U},
            {7U, Opcode::xor_u32, 1U, 2U, 0U}
        },
        {6U},
        {ValueType::u32, ValueType::u32}
    };
    RIFT_CHECK(verify(function).empty());
    const std::size_t original_size = function.instructions.size();

    const auto candidate =
        rift::backend::compile_a840_scalar_alu_candidate(
            function, {rift::platform::kAdreno840ChipId, 3U});
    RIFT_CHECK(candidate.success);
    RIFT_CHECK(candidate.candidate_only);
    RIFT_CHECK(candidate.source_ir_instruction_count == original_size);
    RIFT_CHECK(candidate.optimized_ir_instruction_count == 3U);
    RIFT_CHECK(candidate.instruction_words.size() == 1U);
    const auto decoded =
        rift::backend::decode_a840_cat2(candidate.instruction_words.front());
    RIFT_CHECK(decoded.has_value());
    RIFT_CHECK(decoded->opcode == rift::backend::A840Cat2Opcode::add_u);

    // Compiling a candidate must not rewrite caller-owned IR.
    RIFT_CHECK(function.instructions.size() == original_size);
    RIFT_CHECK(function.instructions[2U].opcode == Opcode::constant_u32);
    RIFT_CHECK(function.instructions[3U].opcode == Opcode::add_u32);
}

RIFT_TEST(test_a840_scalar_candidate_rejects_unknown_architecture_and_spilling) {
    using namespace rift::backend;
    const auto function = make_add_xor_function();
    const auto wrong_chip = compile_a840_scalar_alu_candidate(
        function, {0x43050A31U, 8U});
    RIFT_CHECK(!wrong_chip.success);
    RIFT_CHECK(wrong_chip.instruction_words.empty());

    const auto no_registers = compile_a840_scalar_alu_candidate(
        function, {rift::platform::kAdreno840ChipId, 0U});
    RIFT_CHECK(!no_registers.success);

    const auto too_few_registers = compile_a840_scalar_alu_candidate(
        function, {rift::platform::kAdreno840ChipId, 2U});
    RIFT_CHECK(!too_few_registers.success);
    RIFT_CHECK(too_few_registers.instruction_words.empty());
    RIFT_CHECK(too_few_registers.assignments.empty());

    const auto overlaps_shared_window = compile_a840_scalar_alu_candidate(
        function, {rift::platform::kAdreno840ChipId, 193U});
    RIFT_CHECK(!overlaps_shared_window.success);
    RIFT_CHECK(overlaps_shared_window.instruction_words.empty());
}

RIFT_TEST(test_a840_scalar_candidate_fails_closed_for_unsupported_ops) {
    using namespace rift::ir;
    Function function{
        "unsupported_mul_u32",
        {
            {1U, Opcode::parameter_u32, kInvalidValue, kInvalidValue, 0U},
            {2U, Opcode::parameter_u32, kInvalidValue, kInvalidValue, 1U},
            {3U, Opcode::multiply_u32, 1U, 2U, 0U}
        },
        {3U},
        {ValueType::u32, ValueType::u32}
    };
    const auto result =
        rift::backend::compile_a840_scalar_alu_candidate(
            function,
            {rift::platform::kAdreno840ChipId, 8U});
    RIFT_CHECK(!result.success);
    RIFT_CHECK(result.instruction_words.empty());
    RIFT_CHECK(result.assignments.empty());
}



RIFT_TEST(test_a840_cat2_add_u_matches_observed_a8xx_gen8_golden_vector) {
    using namespace rift::backend;

    // Observed in an Adreno 830 / A8XX Gen8 compute capture:
    // add.u r0.x, r48.x, (last)r0.x
    // The vector is a Gen8 ISA reference, not an Adreno 840 device proof.
    const A840Cat2Instruction instruction{
        A840Cat2Opcode::add_u, 0x00U, 0xC0U, 0x00U, false, true, true};
    const auto encoded = encode_a840_cat2(instruction);
    RIFT_CHECK(encoded.has_value());
    RIFT_CHECK(*encoded == 0x42181800040000C0ULL);

    const auto decoded = decode_a840_cat2(*encoded);
    RIFT_CHECK(decoded.has_value());
    RIFT_CHECK(decoded->opcode == A840Cat2Opcode::add_u);
    RIFT_CHECK(decoded->destination == 0U);
    RIFT_CHECK(decoded->source0 == 0xC0U);
    RIFT_CHECK(decoded->source1 == 0U);
    RIFT_CHECK(!decoded->source0_last_use);
    RIFT_CHECK(decoded->source1_last_use);
    RIFT_CHECK(decoded->sync);
}

RIFT_TEST(test_a840_cat2_rejects_non_gpr_and_missing_register_mode_fields) {
    using namespace rift::backend;

    const A840Cat2Instruction instruction{
        A840Cat2Opcode::add_u, 0U, 0xC0U, 0U, false, true};
    const auto encoded = encode_a840_cat2(instruction);
    RIFT_CHECK(encoded.has_value());

    RIFT_CHECK(!decode_a840_cat2(*encoded & ~(std::uint64_t{1U} << 43U)));
    RIFT_CHECK(!decode_a840_cat2(*encoded & ~(std::uint64_t{1U} << 51U)));
    RIFT_CHECK(!decode_a840_cat2(*encoded | (std::uint64_t{1U} << 8U)));
    RIFT_CHECK(!decode_a840_cat2(*encoded | (std::uint64_t{1U} << 27U)));
    RIFT_CHECK(!decode_a840_cat2(*encoded | (std::uint64_t{1U} << 14U)));
    RIFT_CHECK(!decode_a840_cat2(*encoded | (std::uint64_t{1U} << 30U)));
    RIFT_CHECK(decode_a840_cat2(*encoded | (std::uint64_t{1U} << 44U)).has_value());
    RIFT_CHECK(!decode_a840_cat2(*encoded | (std::uint64_t{1U} << 45U)));
}

RIFT_TEST(test_a840_cat2_emits_last_use_only_at_final_source_consumption) {
    using namespace rift::backend;

    auto function = make_add_xor_function();
    const A840ScalarCompileResult compiled =
        compile_a840_scalar_alu_candidate(
            function, {rift::platform::kAdreno840ChipId, 8U});
    RIFT_CHECK(compiled.success);
    RIFT_CHECK(compiled.instruction_words.size() == 2U);

    const auto add = decode_a840_cat2(compiled.instruction_words[0U]);
    const auto bit_xor = decode_a840_cat2(compiled.instruction_words[1U]);
    RIFT_CHECK(add.has_value());
    RIFT_CHECK(bit_xor.has_value());

    // lhs is consumed only by add; rhs is reused by xor.
    RIFT_CHECK(add->source0_last_use);
    RIFT_CHECK(!add->source1_last_use);
    // The add result and rhs are both at their final uses in xor.
    RIFT_CHECK(bit_xor->source0_last_use);
    RIFT_CHECK(bit_xor->source1_last_use);
}
