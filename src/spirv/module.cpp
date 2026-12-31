#include "rift/spirv/module.hpp"

#include <spirv-tools/libspirv.hpp>

#include <string>
#include <vector>

namespace rift::spirv {

ModuleReport validate_module(const std::span<const std::uint32_t> words) {
    ModuleReport report;
    if (words.empty()) {
        report.diagnostics.push_back(
            {2U, 0U, "SPIR-V module is empty"});
        return report;
    }

    const std::vector<std::uint32_t> binary(words.begin(), words.end());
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
        [&report](const spv_parsed_instruction_t&) {
            ++report.instruction_count;
            return SPV_SUCCESS;
        };

    report.valid = tools.Parse(binary, header_parser, instruction_parser);
    if (!report.valid && report.diagnostics.empty()) {
        report.diagnostics.push_back(
            {2U, 0U, "SPIR-V parsing failed without a diagnostic"});
    }
    return report;
}

} // namespace rift::spirv
