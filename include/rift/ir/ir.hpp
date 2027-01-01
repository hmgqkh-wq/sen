#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
namespace rift::ir {
using ValueId=std::uint32_t;
inline constexpr ValueId kInvalidValue=UINT32_MAX;
enum class ValueType:std::uint8_t { u32, boolean, f32 };
enum class Opcode:std::uint8_t {
 parameter_u32, parameter_bool, constant_u32, constant_bool,
 add_u32, subtract_u32, multiply_u32, xor_u32, and_u32, or_u32,
 dot_u8x4_unsigned, dot_u8x4_unsigned_scalar,
 equal_u32, unsigned_less_than_u32, logical_not, logical_and, logical_or,
 select_u32,
 parameter_f32, constant_f32, add_f32, subtract_f32, multiply_f32, negate_f32
};
struct Instruction final {
 ValueId result{kInvalidValue};
 Opcode opcode{Opcode::constant_u32};
 ValueId src0{kInvalidValue};
 ValueId src1{kInvalidValue};
 std::uint32_t immediate{0U};
 ValueId src2{kInvalidValue};
 constexpr Instruction() noexcept=default;
 constexpr Instruction(ValueId r,Opcode op,ValueId a,ValueId b,std::uint32_t imm,
                       ValueId c=kInvalidValue) noexcept
  :result(r),opcode(op),src0(a),src1(b),immediate(imm),src2(c){}
};
struct Function final {
 std::string name;
 std::vector<Instruction> instructions;
 std::vector<ValueId> return_values;
 std::vector<ValueType> parameters;
 Function()=default;
 Function(std::string n,std::vector<Instruction> body,std::vector<ValueId> returns,
          std::vector<ValueType> params={})
  :name(std::move(n)),instructions(std::move(body)),return_values(std::move(returns)),
   parameters(std::move(params)){}
};
struct Diagnostic final {std::size_t instruction_index{0U};std::string message;};
[[nodiscard]] const char* opcode_name(Opcode op) noexcept;
[[nodiscard]] const char* type_name(ValueType type) noexcept;
} // namespace rift::ir
