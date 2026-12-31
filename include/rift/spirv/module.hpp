#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace rift::spirv {

struct Diagnostic final {
    std::uint32_t severity{0U};
    std::size_t source_offset{0U};
    std::string message;
};

struct ModuleReport final {
    bool valid{false};
    std::uint32_t version{0U};
    std::uint32_t id_bound{0U};
    std::size_t instruction_count{0U};
    std::vector<Diagnostic> diagnostics;
};

// Validates a SPIR-V module for Vulkan 1.4, then parses its header and
// instruction stream. No optimizer or lowering is run by this function.
[[nodiscard]] ModuleReport validate_module(
    std::span<const std::uint32_t> words);

} // namespace rift::spirv
