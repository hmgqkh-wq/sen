#include "rift/spirv/module.hpp"

#include "limits.hpp"

#include <spirv-tools/libspirv.hpp>
#include <spirv/unified1/spirv.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace rift::spirv {
namespace {

struct PendingWorkgroupSize final {
    std::uint32_t function_id{0U};
    WorkgroupSizeInfo size;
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
        [&report, &pending_workgroup_sizes](
            const spv_parsed_instruction_t& instruction) {
            ++report.instruction_count;

            switch (instruction.opcode) {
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
    return report;
}

} // namespace rift::spirv
