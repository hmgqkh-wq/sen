#pragma once

#include "rift/ir/cfg.hpp"

#include <cstdint>
#include <vector>

namespace rift::ir {

enum class Uniformity : std::uint8_t {
    uniform,
    divergent,
    unknown
};

struct ValueUniformity final {
    ValueId value{kInvalidValue};
    Uniformity uniformity{Uniformity::unknown};
};

struct BlockUniformity final {
    BlockId block{kInvalidBlock};
    Uniformity control{Uniformity::unknown};
    Uniformity reconvergence{Uniformity::unknown};
};

struct UniformityResult final {
    bool valid{false};
    std::vector<ValueUniformity> values;
    std::vector<BlockUniformity> blocks;
    std::vector<CfgDiagnostic> diagnostics;

    [[nodiscard]] Uniformity value_of(ValueId value) const noexcept;
    [[nodiscard]] Uniformity control_of(BlockId block) const noexcept;
    [[nodiscard]] Uniformity reconvergence_of(BlockId block) const noexcept;
};

// Seeds are indexed exactly like GraphFunction::parameters. Callers must
// derive them from source semantics; unknown facts must remain unknown.
// Invalid CFGs and incorrect seed counts fail closed with diagnostics.
[[nodiscard]] UniformityResult analyze_uniformity(
    const GraphFunction& function,
    const std::vector<Uniformity>& parameter_uniformity);

} // namespace rift::ir
