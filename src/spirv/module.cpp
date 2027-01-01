#include "rift/spirv/module.hpp"

#include "limits.hpp"

#include <spirv-tools/libspirv.hpp>
#include <spirv/unified1/spirv.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace rift::spirv {
namespace {

struct PendingWorkgroupSize final {
    std::uint32_t function_id{0U};
    WorkgroupSizeInfo size;
};

struct TypeInfo final {
    SpvOp opcode{SpvOpNop};
    std::vector<std::uint32_t> operands;
};
struct ConstantInfo final {
    std::uint32_t type_id{0U};
    std::uint32_t literal{0U};
};
struct Decorations final {
    std::uint32_t descriptor_set{UINT32_MAX};
    std::uint32_t binding{UINT32_MAX};
    bool non_readable{false};
    bool non_writable{false};
    bool block{false};
    bool buffer_block{false};
    std::uint32_t built_in{UINT32_MAX};
};
struct VariableInfo final {
    std::uint32_t variable_id{0U};
    std::uint32_t pointer_type_id{0U};
    std::uint32_t storage_class{0U};
};

bool read_operand_word(const spv_parsed_instruction_t& instruction,
                       const std::size_t operand_index,
                       std::uint32_t& value) {
    if (operand_index >= instruction.num_operands) {
        return false;
    }
    const spv_parsed_operand_t& operand = instruction.operands[operand_index];
    if (operand.num_words == 0U ||
        static_cast<std::size_t>(operand.offset) >= instruction.num_words) {
        return false;
    }
    value = instruction.words[operand.offset];
    return true;
}

bool decode_literal_string(const spv_parsed_instruction_t& instruction,
                           const std::size_t operand_index,
                           std::string& value) {
    if (operand_index >= instruction.num_operands) {
        return false;
    }
    const spv_parsed_operand_t& operand = instruction.operands[operand_index];
    if (operand.num_words == 0U ||
        static_cast<std::size_t>(operand.offset) + operand.num_words >
            instruction.num_words) {
        return false;
    }

    value.clear();
    for (std::size_t word_index = 0U; word_index < operand.num_words;
         ++word_index) {
        const std::uint32_t word =
            instruction.words[static_cast<std::size_t>(operand.offset) +
                              word_index];
        for (unsigned int byte_index = 0U; byte_index < 4U; ++byte_index) {
            const auto byte = static_cast<unsigned char>(
                (word >> (byte_index * 8U)) & 0xffU);
            if (byte == 0U) {
                return true;
            }
            value.push_back(static_cast<char>(byte));
        }
    }
    return false;
}

std::uint64_t member_decoration_key(
    const std::uint32_t type_id,
    const std::uint32_t member_index) noexcept {
    return (static_cast<std::uint64_t>(type_id) << 32U) |
           static_cast<std::uint64_t>(member_index);
}

BuiltInUniformity classify_builtin_uniformity(
    const std::uint32_t builtin) noexcept {
    switch (builtin) {
    case SpvBuiltInWorkgroupSize:
    case SpvBuiltInWorkgroupId:
    case SpvBuiltInNumWorkgroups:
    case SpvBuiltInSubgroupSize:
    case SpvBuiltInNumSubgroups:
    case SpvBuiltInSubgroupId:
    case SpvBuiltInDeviceIndex:
        return BuiltInUniformity::subgroup_uniform;
    case SpvBuiltInGlobalInvocationId:
    case SpvBuiltInLocalInvocationId:
    case SpvBuiltInLocalInvocationIndex:
    case SpvBuiltInSubgroupLocalInvocationId:
        return BuiltInUniformity::subgroup_divergent;
    default:
        return BuiltInUniformity::unknown;
    }
}

ExecutionModel to_execution_model(const std::uint32_t model) {
    switch (model) {
    case SpvExecutionModelVertex:
        return ExecutionModel::Vertex;
    case SpvExecutionModelTessellationControl:
        return ExecutionModel::TessellationControl;
    case SpvExecutionModelTessellationEvaluation:
        return ExecutionModel::TessellationEvaluation;
    case SpvExecutionModelGeometry:
        return ExecutionModel::Geometry;
    case SpvExecutionModelFragment:
        return ExecutionModel::Fragment;
    case SpvExecutionModelGLCompute:
        return ExecutionModel::GLCompute;
    case SpvExecutionModelKernel:
        return ExecutionModel::Kernel;
    default:
        return ExecutionModel::Unknown;
    }
}

} // namespace

ModuleReport validate_module(const std::span<const std::uint32_t> words) {
    ModuleReport report;
    if (words.empty()) {
        report.diagnostics.push_back(
            {2U, 0U, "SPIR-V module is empty"});
        return report;
    }

    // Reject pathological IDs before SPIRV-Tools grows its definition table.
    // The limit allows up to one million IDs (roughly an 8 MiB pointer table
    // on a 64-bit host) and is applied equally to normal and byte-swapped input.
    const detail::HeaderInfo header = detail::inspect_header(words);
    if (header.recognized) {
        report.version = header.version;
        report.id_bound = header.id_bound;
        if (header.id_bound > detail::kMaxSpirvIdBound) {
            report.diagnostics.push_back(
                {2U, 3U, detail::kSpirvIdBoundSafetyMessage});
            return report;
        }
    }

    const std::vector<std::uint32_t> binary(words.begin(), words.end());
    std::vector<PendingWorkgroupSize> pending_workgroup_sizes;
    std::unordered_map<std::uint32_t, TypeInfo> types;
    std::unordered_map<std::uint32_t, Decorations> decorations;
    std::unordered_map<std::uint64_t, std::uint32_t> member_builtins;
    std::unordered_map<std::uint32_t, ConstantInfo> constants;
    std::vector<VariableInfo> variables;
    spvtools::SpirvTools tools(SPV_ENV_VULKAN_1_4);
    tools.SetMessageConsumer(
        [&report](const spv_message_level_t level, const char*,
                  const spv_position_t& position, const char* message) {
            report.diagnostics.push_back(
                {static_cast<std::uint32_t>(level), position.index,
                 message == nullptr ? std::string{} : std::string{message}});
        });

    if (!tools.Validate(binary)) {
        if (report.diagnostics.empty()) {
            report.diagnostics.push_back(
                {2U, 0U, "SPIR-V validation failed without a diagnostic"});
        }
        return report;
    }

    const spvtools::HeaderParser header_parser =
        [&report](const spv_endianness_t,
                  const spv_parsed_header_t& header) {
            report.version = header.version;
            report.id_bound = header.bound;
            return SPV_SUCCESS;
        };
    const spvtools::InstructionParser instruction_parser =
        [&report, &pending_workgroup_sizes, &types, &decorations,
         &member_builtins, &constants, &variables](
            const spv_parsed_instruction_t& instruction) {
            ++report.instruction_count;

            switch (instruction.opcode) {
            case SpvOpTypeInt:
            case SpvOpTypePointer:
            case SpvOpTypeStruct:
            case SpvOpTypeArray:
            case SpvOpTypeRuntimeArray:
            case SpvOpTypeImage:
            case SpvOpTypeSampler:
            case SpvOpTypeSampledImage: {
                TypeInfo type;
                type.opcode = static_cast<SpvOp>(instruction.opcode);
                type.operands.reserve(instruction.num_operands);
                for (std::size_t index = 0U;
                     index < instruction.num_operands; ++index) {
                    std::uint32_t operand = 0U;
                    if (!read_operand_word(instruction, index, operand)) {
                        report.diagnostics.push_back(
                            {2U, 0U, "Malformed SPIR-V type declaration"});
                        return SPV_ERROR_INVALID_DATA;
                    }
                    type.operands.push_back(operand);
                }
                types.insert_or_assign(instruction.result_id, std::move(type));
                break;
            }
            case SpvOpConstant: {
                std::uint32_t literal = 0U;
                if (read_operand_word(instruction, 2U, literal)) {
                    constants.insert_or_assign(
                        instruction.result_id,
                        ConstantInfo{instruction.type_id, literal});
                }
                break;
            }
            case SpvOpVariable: {
                std::uint32_t storage_class = 0U;
                if (!read_operand_word(instruction, 2U, storage_class)) {
                    report.diagnostics.push_back(
                        {2U, 0U, "Malformed OpVariable storage class"});
                    return SPV_ERROR_INVALID_DATA;
                }
                variables.push_back({instruction.result_id, instruction.type_id,
                                      storage_class});
                break;
            }
            case SpvOpDecorate: {
                std::uint32_t target = 0U;
                std::uint32_t decoration = 0U;
                if (!read_operand_word(instruction, 0U, target) ||
                    !read_operand_word(instruction, 1U, decoration)) {
                    report.diagnostics.push_back(
                        {2U, 0U, "Malformed OpDecorate"});
                    return SPV_ERROR_INVALID_DATA;
                }
                Decorations& target_decorations = decorations[target];
                std::uint32_t value = 0U;
                switch (decoration) {
                case SpvDecorationDescriptorSet:
                    if (!read_operand_word(instruction, 2U, value)) {
                        report.diagnostics.push_back(
                            {2U, 0U, "DescriptorSet decoration has no value"});
                        return SPV_ERROR_INVALID_DATA;
                    }
                    target_decorations.descriptor_set = value;
                    break;
                case SpvDecorationBinding:
                    if (!read_operand_word(instruction, 2U, value)) {
                        report.diagnostics.push_back(
                            {2U, 0U, "Binding decoration has no value"});
                        return SPV_ERROR_INVALID_DATA;
                    }
                    target_decorations.binding = value;
                    break;
                case SpvDecorationNonReadable:
                    target_decorations.non_readable = true;
                    break;
                case SpvDecorationNonWritable:
                    target_decorations.non_writable = true;
                    break;
                case SpvDecorationBlock:
                    target_decorations.block = true;
                    break;
                case SpvDecorationBufferBlock:
                    target_decorations.buffer_block = true;
                    break;
                case SpvDecorationBuiltIn:
                    if (!read_operand_word(instruction, 2U, value)) {
                        report.diagnostics.push_back(
                            {2U, 0U, "BuiltIn decoration has no value"});
                        return SPV_ERROR_INVALID_DATA;
                    }
                    target_decorations.built_in = value;
                    break;
                default:
                    break;
                }
                break;
            }
            case SpvOpMemberDecorate: {
                std::uint32_t target_type = 0U;
                std::uint32_t member_index = 0U;
                std::uint32_t decoration = 0U;
                if (!read_operand_word(instruction, 0U, target_type) ||
                    !read_operand_word(instruction, 1U, member_index) ||
                    !read_operand_word(instruction, 2U, decoration)) {
                    report.diagnostics.push_back(
                        {2U, 0U, "Malformed OpMemberDecorate"});
                    return SPV_ERROR_INVALID_DATA;
                }
                if (decoration == SpvDecorationBuiltIn) {
                    std::uint32_t builtin = 0U;
                    if (!read_operand_word(instruction, 3U, builtin)) {
                        report.diagnostics.push_back(
                            {2U, 0U, "BuiltIn member decoration has no value"});
                        return SPV_ERROR_INVALID_DATA;
                    }
                    member_builtins.insert_or_assign(
                        member_decoration_key(target_type, member_index), builtin);
                }
                break;
            }
            case SpvOpCapability: {
                std::uint32_t capability = 0U;
                if (!read_operand_word(instruction, 0U, capability)) {
                    report.diagnostics.push_back(
                        {2U, 0U, "Malformed OpCapability operand"});
                    return SPV_ERROR_INVALID_DATA;
                }
                report.capabilities.push_back(capability);
                break;
            }
            case SpvOpEntryPoint: {
                EntryPointInfo entry;
                if (!read_operand_word(instruction, 0U,
                                       entry.execution_model_raw) ||
                    !read_operand_word(instruction, 1U, entry.function_id) ||
                    !decode_literal_string(instruction, 2U, entry.name)) {
                    report.diagnostics.push_back(
                        {2U, 0U, "Malformed OpEntryPoint operands"});
                    return SPV_ERROR_INVALID_DATA;
                }
                entry.execution_model =
                    to_execution_model(entry.execution_model_raw);

                for (std::size_t operand_index = 3U;
                     operand_index < instruction.num_operands;
                     ++operand_index) {
                    std::uint32_t interface_id = 0U;
                    if (!read_operand_word(instruction, operand_index,
                                           interface_id)) {
                        report.diagnostics.push_back(
                            {2U, 0U, "Malformed OpEntryPoint interface ID"});
                        return SPV_ERROR_INVALID_DATA;
                    }
                    entry.interface_ids.push_back(interface_id);
                }
                report.entry_points.push_back(std::move(entry));
                break;
            }
            case SpvOpExecutionMode: {
                std::uint32_t function_id = 0U;
                std::uint32_t mode = 0U;
                if (!read_operand_word(instruction, 0U, function_id) ||
                    !read_operand_word(instruction, 1U, mode)) {
                    report.diagnostics.push_back(
                        {2U, 0U, "Malformed OpExecutionMode operands"});
                    return SPV_ERROR_INVALID_DATA;
                }
                if (mode == SpvExecutionModeLocalSize) {
                    PendingWorkgroupSize pending;
                    pending.function_id = function_id;
                    pending.size.present = true;
                    if (!read_operand_word(instruction, 2U, pending.size.x) ||
                        !read_operand_word(instruction, 3U, pending.size.y) ||
                        !read_operand_word(instruction, 4U, pending.size.z)) {
                        report.diagnostics.push_back(
                            {2U, 0U, "Malformed LocalSize execution mode"});
                        return SPV_ERROR_INVALID_DATA;
                    }
                    pending_workgroup_sizes.push_back(pending);
                }
                break;
            }
            case SpvOpExecutionModeId: {
                std::uint32_t function_id = 0U;
                std::uint32_t mode = 0U;
                if (!read_operand_word(instruction, 0U, function_id) ||
                    !read_operand_word(instruction, 1U, mode)) {
                    report.diagnostics.push_back(
                        {2U, 0U, "Malformed OpExecutionModeId operands"});
                    return SPV_ERROR_INVALID_DATA;
                }
                if (mode == SpvExecutionModeLocalSizeId) {
                    PendingWorkgroupSize pending;
                    pending.function_id = function_id;
                    pending.size.present = true;
                    pending.size.uses_id_operands = true;
                    if (!read_operand_word(instruction, 2U,
                                           pending.size.x_id) ||
                        !read_operand_word(instruction, 3U,
                                           pending.size.y_id) ||
                        !read_operand_word(instruction, 4U,
                                           pending.size.z_id)) {
                        report.diagnostics.push_back(
                            {2U, 0U, "Malformed LocalSizeId execution mode"});
                        return SPV_ERROR_INVALID_DATA;
                    }
                    pending_workgroup_sizes.push_back(pending);
                }
                break;
            }
            default:
                break;
            }

            return SPV_SUCCESS;
        };

    report.valid = tools.Parse(binary, header_parser, instruction_parser);
    if (!report.valid) {
        if (report.diagnostics.empty()) {
            report.diagnostics.push_back(
                {2U, 0U, "SPIR-V parsing failed without a diagnostic"});
        }
        return report;
    }

    for (const PendingWorkgroupSize& pending : pending_workgroup_sizes) {
        for (EntryPointInfo& entry : report.entry_points) {
            if (entry.function_id == pending.function_id) {
                entry.workgroup_size = pending.size;
                break;
            }
        }
    }

    // Reflect descriptor variables after the complete type/decoration tables
    // are available. Unknown layouts remain unknown; this pass does not guess
    // byte sizes or descriptor access from shader names.
    for (const VariableInfo& variable : variables) {
        const auto variable_decorations = decorations.find(variable.variable_id);
        if (variable_decorations != decorations.end() &&
            variable_decorations->second.built_in != UINT32_MAX) {
            report.built_ins.push_back({
                variable.variable_id,
                variable_decorations->second.built_in,
                variable.storage_class,
                kNoBuiltInMember,
                classify_builtin_uniformity(variable_decorations->second.built_in)});
        }

        const auto pointer_type = types.find(variable.pointer_type_id);
        if (pointer_type != types.end() &&
            pointer_type->second.opcode == SpvOpTypePointer &&
            pointer_type->second.operands.size() >= 3U &&
            pointer_type->second.operands[1U] == variable.storage_class) {
            const std::uint32_t pointee_type_id = pointer_type->second.operands[2U];
            const auto pointee = types.find(pointee_type_id);
            if (pointee != types.end() &&
                pointee->second.opcode == SpvOpTypeStruct) {
                // OpTypeStruct's first parsed operand is its result ID; each
                // subsequent operand is the type ID for one member.
                for (std::size_t operand_index = 1U;
                     operand_index < pointee->second.operands.size();
                     ++operand_index) {
                    const auto member_index = static_cast<std::uint32_t>(
                        operand_index - 1U);
                    const auto builtin = member_builtins.find(
                        member_decoration_key(pointee_type_id, member_index));
                    if (builtin != member_builtins.end()) {
                        report.built_ins.push_back({
                            variable.variable_id,
                            builtin->second,
                            variable.storage_class,
                            member_index,
                            classify_builtin_uniformity(builtin->second)});
                    }
                }
            }
        }

        if (variable.storage_class == SpvStorageClassPushConstant) {
            const auto pointer = types.find(variable.pointer_type_id);
            if (pointer != types.end() &&
                pointer->second.opcode == SpvOpTypePointer &&
                pointer->second.operands.size() >= 3U &&
                pointer->second.operands[1U] == variable.storage_class) {
                report.push_constants.push_back(
                    {variable.variable_id, pointer->second.operands[2U]});
            }
            continue;
        }

        if (variable_decorations == decorations.end() ||
            variable_decorations->second.descriptor_set == UINT32_MAX ||
            variable_decorations->second.binding == UINT32_MAX) {
            continue;
        }

        const auto pointer = types.find(variable.pointer_type_id);
        if (pointer == types.end() ||
            pointer->second.opcode != SpvOpTypePointer ||
            pointer->second.operands.size() < 3U ||
            pointer->second.operands[1U] != variable.storage_class) {
            continue;
        }

        DescriptorBindingInfo descriptor;
        descriptor.variable_id = variable.variable_id;
        descriptor.type_id = pointer->second.operands[2U];
        descriptor.descriptor_set =
            variable_decorations->second.descriptor_set;
        descriptor.binding = variable_decorations->second.binding;
        descriptor.storage_class = variable.storage_class;

        std::uint32_t base_type_id = descriptor.type_id;
        bool descriptor_count_known = true;
        while (true) {
            const auto type = types.find(base_type_id);
            if (type == types.end()) break;
            if (type->second.opcode == SpvOpTypeRuntimeArray) {
                descriptor.runtime_sized = true;
                descriptor.descriptor_count = 0U;
                ++descriptor.array_rank;
                if (type->second.operands.size() < 2U) {
                    descriptor_count_known = false;
                    break;
                }
                base_type_id = type->second.operands[1U];
                continue;
            }
            if (type->second.opcode == SpvOpTypeArray) {
                ++descriptor.array_rank;
                if (type->second.operands.size() < 3U) {
                    descriptor_count_known = false;
                    descriptor.descriptor_count = 0U;
                    break;
                }
                const auto length = constants.find(type->second.operands[2U]);
                bool valid_length = length != constants.end();
                std::uint32_t length_value = 0U;
                if (valid_length) {
                    const auto length_type = types.find(length->second.type_id);
                    valid_length =
                        length_type != types.end() &&
                        length_type->second.opcode == SpvOpTypeInt &&
                        length_type->second.operands.size() >= 2U &&
                        length_type->second.operands.size() >= 3U &&
                        length_type->second.operands[1U] == 32U &&
                        length_type->second.operands[2U] == 0U;
                    length_value = length->second.literal;
                }
                if (!valid_length || length_value == 0U ||
                    (!descriptor.runtime_sized && descriptor_count_known &&
                     descriptor.descriptor_count >
                         std::numeric_limits<std::uint32_t>::max() /
                             length_value)) {
                    descriptor_count_known = false;
                    descriptor.descriptor_count = 0U;
                } else if (descriptor_count_known &&
                           !descriptor.runtime_sized) {
                    descriptor.descriptor_count *= length_value;
                }
                base_type_id = type->second.operands[1U];
                continue;
            }
            break;
        }
        if (!descriptor_count_known) descriptor.descriptor_count = 0U;

        const auto base_type = types.find(base_type_id);
        const auto base_decorations = decorations.find(base_type_id);
        switch (variable.storage_class) {
        case SpvStorageClassStorageBuffer:
            descriptor.kind = DescriptorKind::storage_buffer;
            break;
        case SpvStorageClassUniform:
            descriptor.kind =
                base_decorations != decorations.end() &&
                        base_decorations->second.buffer_block
                    ? DescriptorKind::storage_buffer
                    : DescriptorKind::uniform_buffer;
            break;
        case SpvStorageClassUniformConstant:
            if (base_type != types.end()) {
                switch (base_type->second.opcode) {
                case SpvOpTypeSampler:
                    descriptor.kind = DescriptorKind::sampler;
                    break;
                case SpvOpTypeSampledImage:
                    descriptor.kind = DescriptorKind::combined_image_sampler;
                    break;
                case SpvOpTypeImage:
                    if (base_type->second.operands.size() >= 7U) {
                        descriptor.kind =
                            base_type->second.operands[6U] == 2U
                                ? DescriptorKind::storage_image
                                : DescriptorKind::sampled_image;
                    }
                    break;
                default:
                    break;
                }
            }
            break;
        default:
            break;
        }

        descriptor.readable = true;
        descriptor.writable =
            descriptor.kind != DescriptorKind::uniform_buffer &&
            descriptor.kind != DescriptorKind::sampler &&
            descriptor.kind != DescriptorKind::sampled_image &&
            descriptor.kind != DescriptorKind::combined_image_sampler;
        const Decorations& variable_flags = variable_decorations->second;
        if (variable_flags.non_readable ||
            (base_decorations != decorations.end() &&
             base_decorations->second.non_readable)) {
            descriptor.readable = false;
        }
        if (variable_flags.non_writable ||
            (base_decorations != decorations.end() &&
             base_decorations->second.non_writable)) {
            descriptor.writable = false;
        }
        report.descriptor_bindings.push_back(descriptor);
    }
    return report;
}

} // namespace rift::spirv
