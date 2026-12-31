#include "rift/ir/ir.hpp"

namespace rift::ir {

const char* opcode_name(const Opcode opcode) noexcept {
    switch (opcode) {
        case Opcode::constant_u32:
            return "constant_u32";
        case Opcode::add_u32:
            return "add_u32";
        case Opcode::multiply_u32:
            return "multiply_u32";
        case Opcode::xor_u32:
            return "xor_u32";
    }
    return "unknown";
}

}  // namespace rift::ir
