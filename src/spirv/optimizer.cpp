#include "rift/spirv/optimizer.hpp"

#include "rift/spirv/module.hpp"
#include "limits.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace rift::spirv {
namespace {

constexpr std::uint32_t kSpirvMagic = 0x07230203U;
constexpr std::uint16_t kOpTypeInt = 21U;
constexpr std::uint16_t kOpConstant = 43U;
constexpr std::uint16_t kOpConstantNull = 46U;
constexpr std::uint16_t kOpFunction = 54U;
constexpr std::uint16_t kOpCopyObject = 83U;
constexpr std::uint16_t kOpIAdd = 128U;
constexpr std::uint16_t kOpISub = 130U;
constexpr std::uint16_t kOpIMul = 132U;
constexpr std::uint16_t kOpBitwiseOr = 197U;
constexpr std::uint16_t kOpBitwiseXor = 198U;
constexpr std::uint16_t kOpBitwiseAnd = 199U;
constexpr std::uint16_t kOpShiftRightLogical = 194U;
constexpr std::uint16_t kOpShiftLeftLogical = 196U;
constexpr std::uint16_t kOpNot = 200U;
constexpr std::uint16_t kOpDecorate = 71U;
constexpr std::uint16_t kOpGroupDecorate = 74U;
constexpr std::uint16_t kOpGroupMemberDecorate = 75U;
constexpr std::uint16_t kOpDecorateId = 332U;
constexpr std::uint32_t kMaxIdBound = 1U << 20U;

struct Instruction final {
    std::size_t offset{0U};
    std::size_t word_count{0U};
    std::uint16_t opcode{0U};
};

struct IntegerConstant final {
    std::uint32_t type_id{0U};
    std::uint32_t bits{0U};
};

struct RewrittenInstruction final {
    std::size_t offset{0U};
    std::size_t word_count{0U};
    std::uint16_t opcode{0U};
    std::vector<std::uint32_t> replacement;
};

std::uint64_t constant_key(const std::uint32_t type_id,
                           const std::uint32_t bits) noexcept {
    return (static_cast<std::uint64_t>(type_id) << 32U) |
           static_cast<std::uint64_t>(bits);
}

bool is_foldable_opcode(const std::uint16_t opcode) noexcept {
    return opcode == kOpIAdd || opcode == kOpISub ||
           opcode == kOpIMul || opcode == kOpBitwiseOr ||
           opcode == kOpBitwiseXor || opcode == kOpBitwiseAnd ||
           opcode == kOpShiftRightLogical ||
           opcode == kOpShiftLeftLogical;
}

std::uint32_t evaluate_integer_operation(
    const std::uint16_t opcode, const std::uint32_t lhs,
    const std::uint32_t rhs) noexcept {
    switch (opcode) {
    case kOpIAdd: return lhs + rhs;
    case kOpISub: return lhs - rhs;
    case kOpIMul: return lhs * rhs;
    case kOpBitwiseOr: return lhs | rhs;
    case kOpBitwiseXor: return lhs ^ rhs;
    case kOpBitwiseAnd: return lhs & rhs;
    case kOpShiftRightLogical: return lhs >> rhs;
    case kOpShiftLeftLogical: return lhs << rhs;
    default: return 0U;
    }
}

void append_validation_diagnostics(
    ModuleOptimizationResult& result,
    const ModuleReport& report,
    const char* prefix) {
    for (const Diagnostic& diagnostic : report.diagnostics) {
        result.diagnostics.push_back(
            std::string{prefix} + diagnostic.message);
    }
    if (result.diagnostics.empty()) {
        result.diagnostics.emplace_back(
            std::string{prefix} + "validation failed without a diagnostic");
    }
}

} // namespace

ModuleOptimizationResult fold_integer_constants(
    const std::span<const std::uint32_t> words) {
    ModuleOptimizationResult result;
    if (words.empty()) {
        result.diagnostics.emplace_back("SPIR-V module is empty");
        return result;
    }

    const ModuleReport input_report = validate_module(words);
    if (!input_report.valid) {
        append_validation_diagnostics(
            result, input_report, "input SPIR-V rejected: ");
        return result;
    }
    if (words[0U] != kSpirvMagic) {
        result.diagnostics.emplace_back(
            "byte-swapped SPIR-V is valid but outside this pass's native-word contract");
        return result;
    }

    std::vector<Instruction> instructions;
    instructions.reserve(input_report.instruction_count);
    for (std::size_t offset = 5U; offset < words.size();) {
        const std::uint32_t header = words[offset];
        const std::size_t word_count =
            static_cast<std::size_t>(header >> 16U);
        if (word_count == 0U || word_count > words.size() - offset) {
            result.diagnostics.emplace_back(
                "SPIR-V instruction stream has an invalid word count");
            return result;
        }
        instructions.push_back({
            offset, word_count,
            static_cast<std::uint16_t>(header & 0xffffU)});
        offset += word_count;
    }
    result.stats.input_instruction_count = instructions.size();

    std::unordered_set<std::uint32_t> scalar_i32_types;
    std::unordered_map<std::uint32_t, IntegerConstant> constants;
    std::unordered_map<std::uint64_t, std::uint32_t> constant_pool;
    std::unordered_set<std::uint32_t> decorated_ids;

    // Collect only scalar 32-bit integer types and ordinary constants.
    // Specialization constants and aggregate/vector constants are excluded.
    for (const Instruction& instruction : instructions) {
        const std::size_t offset = instruction.offset;
        const std::size_t count = instruction.word_count;
        if ((instruction.opcode == kOpDecorate ||
             instruction.opcode == kOpDecorateId) && count >= 3U) {
            decorated_ids.insert(words[offset + 1U]);
        } else if (instruction.opcode == kOpGroupDecorate && count >= 3U) {
            for (std::size_t operand = 2U; operand < count; ++operand) {
                decorated_ids.insert(words[offset + operand]);
            }
        } else if (instruction.opcode == kOpGroupMemberDecorate && count >= 4U) {
            for (std::size_t operand = 2U; operand + 1U < count; operand += 2U) {
                decorated_ids.insert(words[offset + operand]);
            }
        } else if (instruction.opcode == kOpTypeInt && count == 4U) {
            const std::uint32_t type_id = words[offset + 1U];
            const std::uint32_t width = words[offset + 2U];
            if (width == 32U) {
                scalar_i32_types.insert(type_id);
            }
        } else if (instruction.opcode == kOpConstant && count == 4U) {
            const std::uint32_t type_id = words[offset + 1U];
            const std::uint32_t constant_id = words[offset + 2U];
            const std::uint32_t bits = words[offset + 3U];
            if (scalar_i32_types.contains(type_id)) {
                constants.insert_or_assign(
                    constant_id, IntegerConstant{type_id, bits});
                constant_pool.try_emplace(
                    constant_key(type_id, bits), constant_id);
            }
        } else if (instruction.opcode == kOpConstantNull && count == 3U) {
            const std::uint32_t type_id = words[offset + 1U];
            const std::uint32_t constant_id = words[offset + 2U];
            if (scalar_i32_types.contains(type_id)) {
                constants.insert_or_assign(
                    constant_id, IntegerConstant{type_id, 0U});
                constant_pool.try_emplace(
                    constant_key(type_id, 0U), constant_id);
            }
        }
    }

    std::uint32_t next_id = words[3U];
    std::vector<std::vector<std::uint32_t>> inserted_constants;
    std::vector<RewrittenInstruction> rewritten;
    rewritten.reserve(instructions.size());

    const auto get_or_create_constant = [&](
        const std::uint32_t type_id, const std::uint32_t bits,
        std::uint32_t& constant_id) {
        const std::uint64_t key = constant_key(type_id, bits);
        const auto pooled = constant_pool.find(key);
        if (pooled != constant_pool.end()) {
            constant_id = pooled->second;
            return true;
        }
        if (next_id >= kMaxIdBound) return false;

        constant_id = next_id;
        ++next_id;
        constant_pool.emplace(key, constant_id);
        inserted_constants.push_back({
            (4U << 16U) | static_cast<std::uint32_t>(kOpConstant),
            type_id, constant_id, bits});
        return true;
    };

    for (const Instruction& instruction : instructions) {
        const std::size_t offset = instruction.offset;
        const std::size_t count = instruction.word_count;
        RewrittenInstruction output{
            offset, count, instruction.opcode, {}};

        std::uint32_t type_id = 0U;
        std::uint32_t result_id = 0U;
        std::uint32_t folded_bits = 0U;
        bool can_transform = false;

        if (is_foldable_opcode(instruction.opcode) && count == 5U) {
            type_id = words[offset + 1U];
            result_id = words[offset + 2U];
            const std::uint32_t lhs_id = words[offset + 3U];
            const std::uint32_t rhs_id = words[offset + 4U];
            const auto lhs = constants.find(lhs_id);
            const auto rhs = constants.find(rhs_id);
            const bool valid_shift =
                (instruction.opcode != kOpShiftRightLogical &&
                 instruction.opcode != kOpShiftLeftLogical) ||
                (rhs != constants.end() && rhs->second.bits < 32U);
            if (scalar_i32_types.contains(type_id) &&
                !decorated_ids.contains(result_id) &&
                lhs != constants.end() && rhs != constants.end() &&
                lhs->second.type_id == type_id &&
                rhs->second.type_id == type_id && valid_shift) {
                folded_bits = evaluate_integer_operation(
                    instruction.opcode, lhs->second.bits, rhs->second.bits);
                can_transform = true;
            }
        } else if (instruction.opcode == kOpNot && count == 4U) {
            type_id = words[offset + 1U];
            result_id = words[offset + 2U];
            const std::uint32_t operand_id = words[offset + 3U];
            const auto operand = constants.find(operand_id);
            if (scalar_i32_types.contains(type_id) &&
                !decorated_ids.contains(result_id) &&
                operand != constants.end() &&
                operand->second.type_id == type_id) {
                folded_bits = ~operand->second.bits;
                can_transform = true;
            }
        }

        if (can_transform) {
            std::uint32_t constant_id = 0U;
            if (get_or_create_constant(type_id, folded_bits, constant_id)) {
                output.replacement = {
                    (4U << 16U) |
                        static_cast<std::uint32_t>(kOpCopyObject),
                    type_id, result_id, constant_id};
                constants.insert_or_assign(
                    result_id, IntegerConstant{type_id, folded_bits});
                ++result.stats.folded_integer_operations;
            }
        }
        rewritten.push_back(std::move(output));
    }

    if (result.stats.folded_integer_operations == 0U) {
        result.words.assign(words.begin(), words.end());
        result.stats.output_instruction_count =
            result.stats.input_instruction_count;
        result.success = true;
        return result;
    }

    result.words.reserve(words.size() + inserted_constants.size() * 4U);
    result.words.insert(result.words.end(), words.begin(), words.begin() + 5);
    result.words[3U] = next_id;

    bool constants_inserted = false;
    for (const RewrittenInstruction& instruction : rewritten) {
        if (!constants_inserted && instruction.opcode == kOpFunction) {
            for (const std::vector<std::uint32_t>& constant :
                 inserted_constants) {
                result.words.insert(
                    result.words.end(), constant.begin(), constant.end());
            }
            constants_inserted = true;
        }

        if (instruction.replacement.empty()) {
            const auto begin = words.begin() +
                static_cast<std::ptrdiff_t>(instruction.offset);
            const auto end = begin +
                static_cast<std::ptrdiff_t>(instruction.word_count);
            result.words.insert(result.words.end(), begin, end);
        } else {
            result.words.insert(
                result.words.end(), instruction.replacement.begin(),
                instruction.replacement.end());
        }
    }

    if (!inserted_constants.empty() && !constants_inserted) {
        result.words.clear();
        result.diagnostics.emplace_back(
            "optimized constants could not be placed before a function");
        return result;
    }

    result.stats.inserted_integer_constants = inserted_constants.size();
    result.stats.output_instruction_count =
        instructions.size() + inserted_constants.size();

    const ModuleReport output_report = validate_module(result.words);
    if (!output_report.valid) {
        append_validation_diagnostics(
            result, output_report, "optimized SPIR-V rejected: ");
        result.words.clear();
        return result;
    }

    result.success = true;
    return result;
}

} // namespace rift::spirv
