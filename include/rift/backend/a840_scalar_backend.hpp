#pragma once

#include "rift/ir/ir.hpp"
#include "rift/platform/adreno_profile.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace rift::backend {

// The first independently-authored machine subset is intentionally narrow:
// Cat2 scalar ALU, full 32-bit operands, GPR-only sources, no modifiers.
enum class A840Cat2Opcode : std::uint8_t {
    add_f = 0x00U,
    multiply_f = 0x03U,
    add_u = 0x10U,
    subtract_u = 0x12U,
    and_b = 0x1cU,
    or_b = 0x1dU,
    xor_b = 0x1fU
};

struct A840Cat2Instruction final {
    A840Cat2Opcode opcode{A840Cat2Opcode::add_u};
    std::uint8_t destination{0U};
    std::uint8_t source0{0U};
    std::uint8_t source1{0U};
    bool source0_last_use{false};
    bool source1_last_use{false};
    bool sync{false};
};

struct A840DecodedCat2Instruction final {
    A840Cat2Opcode opcode{A840Cat2Opcode::add_u};
    std::uint8_t destination{0U};
    std::uint8_t source0{0U};
    std::uint8_t source1{0U};
    bool source0_last_use{false};
    bool source1_last_use{false};
    bool sync{false};
};

struct A840MachineInstruction final {
    A840Cat2Opcode opcode{A840Cat2Opcode::add_u};
    ir::ValueId result{ir::kInvalidValue};
    ir::ValueId source0{ir::kInvalidValue};
    ir::ValueId source1{ir::kInvalidValue};
    std::size_t source_instruction_index{0U};
};

struct A840MachineProgram final {
    std::string name;
    std::vector<ir::ValueId> parameter_values;
    std::vector<A840MachineInstruction> instructions;
    ir::ValueId return_value{ir::kInvalidValue};
};

struct A840BackendDiagnostic final {
    std::size_t instruction_index{0U};
    std::string message;
};

struct A840MachineLoweringResult final {
    bool success{false};
    A840MachineProgram program;
    std::vector<A840BackendDiagnostic> diagnostics;
};

struct A840RegisterAssignment final {
    ir::ValueId value{ir::kInvalidValue};
    std::uint8_t physical_register{0U};
};

struct A840ScalarCompileOptions final {
    // The target must be an identified Adreno 840 device. The budget counts
    // scalar 32-bit GPR components, is capped before the shared/special register
    // region, and is not inferred from reg_size_vec4.
    std::uint32_t chip_id{platform::kAdreno840ChipId};
    std::uint32_t physical_gpr_count{0U};
};

struct A840ScalarCompileResult final {
    bool success{false};
    // This is a candidate ALU body, not a complete shader or a loadable binary.
    bool candidate_only{true};
    bool complete_shader{false};
    bool device_executable{false};
    std::string function_name;
    std::size_t source_ir_instruction_count{0U};
    std::size_t optimized_ir_instruction_count{0U};
    std::vector<std::uint64_t> instruction_words;
    std::vector<A840RegisterAssignment> assignments;
    // Input slots in the original IR function-parameter order; not a shader ABI.
    std::vector<std::uint8_t> parameter_registers;
    std::uint8_t return_register{0U};
    std::uint32_t peak_live_gprs{0U};
    std::vector<A840BackendDiagnostic> diagnostics;
};

// Encodes and decodes only the exact full-precision GPR-only Cat2 subset
// represented above. Other categories, modifiers and source forms fail closed.
[[nodiscard]] std::optional<std::uint64_t> encode_a840_cat2(
    const A840Cat2Instruction& instruction) noexcept;
[[nodiscard]] std::optional<A840DecodedCat2Instruction> decode_a840_cat2(
    std::uint64_t word) noexcept;

// Lowers a verified straight-line scalar IR function to virtual Cat2 machine IR.
// Control flow, constants, memory operations and unsupported opcodes are rejected.
[[nodiscard]] A840MachineLoweringResult lower_a840_machine_ir(
    const ir::Function& function);

// Assigns GPRs with a conservative linear-scan allocator and emits 64-bit
// candidate words. No register spilling or shader ABI/prolog/epilog is emitted.
[[nodiscard]] A840ScalarCompileResult compile_a840_scalar_alu_candidate(
    const ir::Function& function,
    const A840ScalarCompileOptions& options);

} // namespace rift::backend
