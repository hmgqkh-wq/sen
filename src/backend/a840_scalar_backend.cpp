#include "rift/backend/a840_scalar_backend.hpp"

#include "rift/ir/passes.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace rift::backend {
namespace {

constexpr std::uint64_t kCat2Category =
    static_cast<std::uint64_t>(0b010U) << 61U;
constexpr std::uint64_t kFullPrecision = std::uint64_t{1U} << 52U;
constexpr std::uint64_t kOpcodeShift = 53U;
constexpr std::uint64_t kDestinationShift = 32U;
constexpr std::uint64_t kSource1Shift = 16U;

constexpr std::uint64_t kSource0ReservedMask =
    std::uint64_t{0xFB00U};          // GPR multisrc reserved bits; LAST at bit 10 is allowed
constexpr std::uint64_t kSource1ReservedMask =
    std::uint64_t{0xFB00U} << 16U;
constexpr std::uint64_t kSource0RegisterMode =
    std::uint64_t{1U} << 43U;        // SRC1_R
constexpr std::uint64_t kSource1RegisterMode =
    std::uint64_t{1U} << 51U;        // SRC2_R
constexpr std::uint64_t kSource0LastUse =
    std::uint64_t{1U} << 10U;        // multisrc-gpr.LAST
constexpr std::uint64_t kSource1LastUse =
    std::uint64_t{1U} << 26U;        // multisrc-gpr.LAST in SRC2
constexpr std::uint64_t kCat2Sync =
    std::uint64_t{1U} << 44U;        // SS: synchronize shared-register dependencies
constexpr std::uint32_t kMaxAllocatableGprComponents = 192U;
constexpr std::uint64_t kInstructionControlMask =
    (std::uint64_t{0x3U} << 40U) |  // repeat
    (std::uint64_t{1U} << 42U) |    // saturation
    (std::uint64_t{1U} << 45U) |    // UL
    (std::uint64_t{1U} << 46U) |    // destination conversion
    (std::uint64_t{1U} << 47U) |    // EI
    (std::uint64_t{0x7U} << 48U) |  // condition
    (std::uint64_t{0x3U} << 59U);   // JP / SY

bool valid_opcode(const A840Cat2Opcode opcode) noexcept {
    switch (opcode) {
    case A840Cat2Opcode::add_f:
    case A840Cat2Opcode::multiply_f:
    case A840Cat2Opcode::add_u:
    case A840Cat2Opcode::subtract_u:
    case A840Cat2Opcode::and_b:
    case A840Cat2Opcode::or_b:
    case A840Cat2Opcode::xor_b:
        return true;
    }
    return false;
}

void add_diagnostic(A840MachineLoweringResult& result,
                    const std::size_t instruction_index,
                    std::string message) {
    result.diagnostics.push_back(
        {instruction_index, std::move(message)});
}

void add_diagnostic(A840ScalarCompileResult& result,
                    const std::size_t instruction_index,
                    std::string message) {
    result.diagnostics.push_back(
        {instruction_index, std::move(message)});
}

bool map_opcode(const ir::Opcode source, A840Cat2Opcode& destination) noexcept {
    switch (source) {
    case ir::Opcode::add_u32:
        destination = A840Cat2Opcode::add_u;
        return true;
    case ir::Opcode::subtract_u32:
        destination = A840Cat2Opcode::subtract_u;
        return true;
    case ir::Opcode::xor_u32:
        destination = A840Cat2Opcode::xor_b;
        return true;
    case ir::Opcode::and_u32:
        destination = A840Cat2Opcode::and_b;
        return true;
    case ir::Opcode::or_u32:
        destination = A840Cat2Opcode::or_b;
        return true;
    case ir::Opcode::add_f32:
        destination = A840Cat2Opcode::add_f;
        return true;
    case ir::Opcode::multiply_f32:
        destination = A840Cat2Opcode::multiply_f;
        return true;
    case ir::Opcode::parameter_u32:
    case ir::Opcode::parameter_bool:
    case ir::Opcode::constant_u32:
    case ir::Opcode::constant_bool:
    case ir::Opcode::multiply_u32:
    case ir::Opcode::dot_u8x4_unsigned:
    case ir::Opcode::dot_u8x4_unsigned_scalar:
    case ir::Opcode::equal_u32:
    case ir::Opcode::unsigned_less_than_u32:
    case ir::Opcode::logical_not:
    case ir::Opcode::logical_and:
    case ir::Opcode::logical_or:
    case ir::Opcode::select_u32:
    case ir::Opcode::parameter_f32:
    case ir::Opcode::constant_f32:
    case ir::Opcode::subtract_f32:
    case ir::Opcode::negate_f32:
        return false;
    }
    return false;
}

struct LiveInterval final {
    ir::ValueId value{ir::kInvalidValue};
    std::size_t start{0U};
    std::size_t end{0U};
};

struct ActiveInterval final {
    std::size_t end{0U};
    std::uint8_t physical_register{0U};
};

const A840RegisterAssignment* find_assignment(
    const std::vector<A840RegisterAssignment>& assignments,
    const ir::ValueId value) noexcept {
    const auto found = std::find_if(
        assignments.begin(), assignments.end(),
        [value](const A840RegisterAssignment& item) {
            return item.value == value;
        });
    return found == assignments.end() ? nullptr : &*found;
}

} // namespace

std::optional<std::uint64_t> encode_a840_cat2(
    const A840Cat2Instruction& instruction) noexcept {
    if (!valid_opcode(instruction.opcode)) {
        return std::nullopt;
    }

    // A GPR multisrc sets SRC1_R/SRC2_R and stores the register component in
    // bits 0..7 of each 16-bit operand. LAST is the only supported source hint;
    // all modifier, constant, relative and half-source encodings remain absent.
    std::uint64_t word = kCat2Category | kFullPrecision |
        kSource0RegisterMode | kSource1RegisterMode;
    word |= static_cast<std::uint64_t>(instruction.destination)
            << kDestinationShift;
    word |= static_cast<std::uint64_t>(instruction.source0);
    word |= static_cast<std::uint64_t>(instruction.source1)
            << kSource1Shift;
    if (instruction.source0_last_use) word |= kSource0LastUse;
    if (instruction.source1_last_use) word |= kSource1LastUse;
    if (instruction.sync) word |= kCat2Sync;
    word |= static_cast<std::uint64_t>(instruction.opcode)
            << kOpcodeShift;
    return word;
}

std::optional<A840DecodedCat2Instruction> decode_a840_cat2(
    const std::uint64_t word) noexcept {
    if (((word >> 61U) & 0x7U) != 0b010U ||
        (word & (kSource0ReservedMask | kSource1ReservedMask |
                 kInstructionControlMask)) != 0U ||
        (word & kFullPrecision) == 0U ||
        (word & kSource0RegisterMode) == 0U ||
        (word & kSource1RegisterMode) == 0U) {
        return std::nullopt;
    }

    const auto opcode = static_cast<A840Cat2Opcode>(
        (word >> kOpcodeShift) & 0x3fU);
    if (!valid_opcode(opcode)) {
        return std::nullopt;
    }

    return A840DecodedCat2Instruction{
        opcode,
        static_cast<std::uint8_t>((word >> kDestinationShift) & 0xffU),
        static_cast<std::uint8_t>(word & 0xffU),
        static_cast<std::uint8_t>((word >> kSource1Shift) & 0xffU),
        (word & kSource0LastUse) != 0U,
        (word & kSource1LastUse) != 0U,
        (word & kCat2Sync) != 0U};
}

A840MachineLoweringResult lower_a840_machine_ir(
    const ir::Function& function) {
    A840MachineLoweringResult result;
    const std::vector<ir::Diagnostic> verification = ir::verify(function);
    if (!verification.empty()) {
        for (const ir::Diagnostic& diagnostic : verification) {
            add_diagnostic(result, diagnostic.instruction_index,
                           "source IR verification failed: " +
                               diagnostic.message);
        }
        return result;
    }
    if (function.return_values.size() != 1U) {
        add_diagnostic(result, 0U,
                       "candidate backend requires exactly one scalar return value");
        return result;
    }

    A840MachineProgram candidate;
    candidate.name = function.name;
    candidate.return_value = function.return_values.front();
    candidate.parameter_values.assign(
        function.parameters.size(), ir::kInvalidValue);
    candidate.instructions.reserve(function.instructions.size());

    for (std::size_t index = 0U; index < function.instructions.size(); ++index) {
        const ir::Instruction& instruction = function.instructions[index];
        switch (instruction.opcode) {
        case ir::Opcode::parameter_u32:
        case ir::Opcode::parameter_f32: {
            const std::size_t parameter_index =
                static_cast<std::size_t>(instruction.immediate);
            if (parameter_index >= candidate.parameter_values.size() ||
                candidate.parameter_values[parameter_index] != ir::kInvalidValue) {
                add_diagnostic(result, index,
                               "parameter index is duplicated or outside the IR signature");
                return result;
            }
            candidate.parameter_values[parameter_index] = instruction.result;
            break;
        }
        case ir::Opcode::parameter_bool:
            add_diagnostic(result, index,
                           "boolean parameters are not in the Cat2 candidate subset");
            return result;
        default: {
            A840Cat2Opcode opcode{};
            if (!map_opcode(instruction.opcode, opcode)) {
                add_diagnostic(result, index,
                               "IR opcode has no verified A840 Cat2 candidate mapping: " +
                                   std::string{ir::opcode_name(instruction.opcode)});
                return result;
            }
            candidate.instructions.push_back({
                opcode, instruction.result, instruction.src0,
                instruction.src1, index});
            break;
        }
        }
    }

    if (std::find(candidate.parameter_values.begin(),
                  candidate.parameter_values.end(),
                  ir::kInvalidValue) != candidate.parameter_values.end()) {
        add_diagnostic(result, 0U,
                       "function parameter list is not fully represented by supported machine inputs");
        return result;
    }
    result.program = std::move(candidate);
    result.success = true;
    return result;
}

A840ScalarCompileResult compile_a840_scalar_alu_candidate(
    const ir::Function& function,
    const A840ScalarCompileOptions& options) {
    A840ScalarCompileResult result;
    if (options.chip_id != platform::kAdreno840ChipId) {
        add_diagnostic(result, 0U,
                       "candidate encoder is gated to the Adreno 840 chip ID");
        return result;
    }
    if (options.physical_gpr_count == 0U ||
        options.physical_gpr_count > kMaxAllocatableGprComponents) {
        add_diagnostic(result, 0U,
                       "physical GPR component budget must be in the range [1, 192]; the shared and special region is reserved");
        return result;
    }

    // All current IR operations are pure scalar expressions. Optimize a
    // private copy so CSE, exact folding and DCE can reduce the candidate body
    // without mutating caller-owned IR.
    ir::Function optimized_function = function;
    ir::OptimizationStats optimization_stats{};
    std::vector<ir::Diagnostic> optimization_diagnostics;
    if (!ir::optimize(
            optimized_function, optimization_stats, optimization_diagnostics)) {
        for (const ir::Diagnostic& diagnostic : optimization_diagnostics) {
            add_diagnostic(result, diagnostic.instruction_index,
                           "scalar IR optimization failed: " +
                               diagnostic.message);
        }
        return result;
    }

    const A840MachineLoweringResult lowered =
        lower_a840_machine_ir(optimized_function);
    if (!lowered.success) {
        result.diagnostics = lowered.diagnostics;
        return result;
    }

    result.function_name = lowered.program.name;
    result.source_ir_instruction_count = function.instructions.size();
    result.optimized_ir_instruction_count =
        optimized_function.instructions.size();
    const std::size_t instruction_count =
        optimized_function.instructions.size();
    std::unordered_map<ir::ValueId, LiveInterval> intervals;
    intervals.reserve(optimized_function.instructions.size());

    for (std::size_t index = 0U;
         index < optimized_function.instructions.size(); ++index) {
        const ir::Instruction& instruction = optimized_function.instructions[index];
        intervals.emplace(
            instruction.result,
            LiveInterval{instruction.result, index, index});
    }

    const auto extend_live_range = [&intervals](
        const ir::ValueId value, const std::size_t position) {
        const auto found = intervals.find(value);
        if (found != intervals.end()) {
            found->second.end = std::max(found->second.end, position);
        }
    };

    for (std::size_t index = 0U;
         index < optimized_function.instructions.size(); ++index) {
        const ir::Instruction& instruction = optimized_function.instructions[index];
        extend_live_range(instruction.src0, index);
        extend_live_range(instruction.src1, index);
        extend_live_range(instruction.src2, index);
    }
    extend_live_range(lowered.program.return_value, instruction_count);

    std::vector<LiveInterval> ordered;
    ordered.reserve(intervals.size());
    for (const auto& entry : intervals) ordered.push_back(entry.second);
    std::sort(ordered.begin(), ordered.end(),
              [](const LiveInterval& lhs, const LiveInterval& rhs) {
                  if (lhs.start != rhs.start) return lhs.start < rhs.start;
                  return lhs.value < rhs.value;
              });

    std::vector<bool> used_registers(options.physical_gpr_count, false);
    std::vector<ActiveInterval> active;
    active.reserve(options.physical_gpr_count);
    result.assignments.reserve(ordered.size());

    for (const LiveInterval& interval : ordered) {
        for (std::size_t index = 0U; index < active.size();) {
            if (active[index].end < interval.start) {
                used_registers[active[index].physical_register] = false;
                active.erase(active.begin() + static_cast<std::ptrdiff_t>(index));
            } else {
                ++index;
            }
        }

        std::size_t free_register = 0U;
        while (free_register < used_registers.size() &&
               used_registers[free_register]) {
            ++free_register;
        }
        if (free_register == used_registers.size()) {
            add_diagnostic(result, interval.start,
                           "linear-scan allocation exhausted the caller-provided GPR budget; spilling is not implemented");
            result.assignments.clear();
            return result;
        }

        const auto physical_register =
            static_cast<std::uint8_t>(free_register);
        used_registers[free_register] = true;
        active.push_back({interval.end, physical_register});
        result.assignments.push_back({interval.value, physical_register});
        result.peak_live_gprs = std::max(
            result.peak_live_gprs,
            static_cast<std::uint32_t>(active.size()));
    }

    result.instruction_words.reserve(lowered.program.instructions.size());
    for (const A840MachineInstruction& machine :
         lowered.program.instructions) {
        const A840RegisterAssignment* destination =
            find_assignment(result.assignments, machine.result);
        const A840RegisterAssignment* source0 =
            find_assignment(result.assignments, machine.source0);
        const A840RegisterAssignment* source1 =
            find_assignment(result.assignments, machine.source1);
        if (destination == nullptr || source0 == nullptr || source1 == nullptr) {
            add_diagnostic(result, machine.source_instruction_index,
                           "machine instruction references a value without a physical GPR assignment");
            result.instruction_words.clear();
            result.assignments.clear();
            return result;
        }

        const auto source0_interval = intervals.find(machine.source0);
        const auto source1_interval = intervals.find(machine.source1);
        if (source0_interval == intervals.end() ||
            source1_interval == intervals.end()) {
            add_diagnostic(result, machine.source_instruction_index,
                           "source value has no verified live interval");
            result.instruction_words.clear();
            result.assignments.clear();
            return result;
        }
        const bool source0_last_use =
            source0_interval->second.end == machine.source_instruction_index;
        const bool source1_last_use =
            source1_interval->second.end == machine.source_instruction_index;
        const auto word = encode_a840_cat2({
            machine.opcode,
            destination->physical_register,
            source0->physical_register,
            source1->physical_register,
            source0_last_use,
            source1_last_use});
        if (!word.has_value()) {
            add_diagnostic(result, machine.source_instruction_index,
                           "Cat2 encoder rejected a machine instruction");
            result.instruction_words.clear();
            result.assignments.clear();
            return result;
        }
        result.instruction_words.push_back(*word);
    }

    const A840RegisterAssignment* return_value =
        find_assignment(result.assignments, lowered.program.return_value);
    if (return_value == nullptr) {
        add_diagnostic(result, instruction_count,
                       "return value has no physical GPR assignment");
        result.instruction_words.clear();
        result.assignments.clear();
        return result;
    }

    result.return_register = return_value->physical_register;
    result.parameter_registers.reserve(lowered.program.parameter_values.size());
    for (const ir::ValueId parameter : lowered.program.parameter_values) {
        const A840RegisterAssignment* assignment =
            find_assignment(result.assignments, parameter);
        if (assignment == nullptr) {
            add_diagnostic(result, 0U,
                           "function parameter has no physical GPR assignment");
            result.instruction_words.clear();
            result.assignments.clear();
            result.parameter_registers.clear();
            return result;
        }
        result.parameter_registers.push_back(assignment->physical_register);
    }

    result.success = true;
    return result;
}

} // namespace rift::backend
