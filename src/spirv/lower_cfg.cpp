#include "rift/spirv/lower_cfg.hpp"

namespace rift::spirv {

CfgLoweringResult lower_scalar_cfg_function(
    std::span<const std::uint32_t>, std::string_view) {
    return {};
}

} // namespace rift::spirv
