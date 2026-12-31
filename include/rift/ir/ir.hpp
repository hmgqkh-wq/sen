#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace rift::ir {

using ValueId = std::uint32_t;
inline constexpr ValueId kInvalidValue = UINT32_MAX;

enum class Opcode : std::uint8_t {
    constant_u32,
    add_u32,
    multiply_u32,
    xor_u32,
};

struct Instruction final {
    ValueId result{kInvalidValue};
    Opcode opcode{Opcode::constant_u32};
    ValueId src0{kInvalidValue};
    ValueId src1{kInvalidValue};
    std::uint32_t immediate{0};
};

struct Function final {
    std::string name;
    std::vector<Instruction> instructions;
    std::vector<ValueId> return_values;
};

struct Diagnostic final {
    std::size_t instruction_index{0};
    std::string message;
};

[[nodiscard]] const char* opcode_name(Opcode opcode) noexcept;

}  // namespace rift::ir
