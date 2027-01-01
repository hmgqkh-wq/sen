#include "rift/ir/ir.hpp"
namespace rift::ir {
const char* opcode_name(Opcode op) noexcept {
 switch(op) {
 case Opcode::parameter_u32:return "parameter_u32";
 case Opcode::parameter_bool:return "parameter_bool";
 case Opcode::constant_u32:return "constant_u32";
 case Opcode::constant_bool:return "constant_bool";
 case Opcode::add_u32:return "add_u32";
 case Opcode::subtract_u32:return "subtract_u32";
 case Opcode::multiply_u32:return "multiply_u32";
 case Opcode::xor_u32:return "xor_u32";
 case Opcode::and_u32:return "and_u32";
 case Opcode::or_u32:return "or_u32";
 case Opcode::dot_u8x4_unsigned:return "dot_u8x4_unsigned";
 case Opcode::dot_u8x4_unsigned_scalar:return "dot_u8x4_unsigned_scalar";
 case Opcode::equal_u32:return "equal_u32";
 case Opcode::unsigned_less_than_u32:return "unsigned_less_than_u32";
 case Opcode::logical_not:return "logical_not";
 case Opcode::logical_and:return "logical_and";
 case Opcode::logical_or:return "logical_or";
 case Opcode::select_u32:return "select_u32";
 case Opcode::parameter_f32:return "parameter_f32";
 case Opcode::constant_f32:return "constant_f32";
 case Opcode::add_f32:return "add_f32";
 case Opcode::subtract_f32:return "subtract_f32";
 case Opcode::multiply_f32:return "multiply_f32";
 case Opcode::negate_f32:return "negate_f32";
 }
 return "unknown";
}
const char* type_name(ValueType t) noexcept {
 switch(t){case ValueType::u32:return "u32";case ValueType::boolean:return "bool";case ValueType::f32:return "f32";}
 return "unknown";
}
} // namespace rift::ir
