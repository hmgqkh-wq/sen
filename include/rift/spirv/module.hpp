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

enum class ExecutionModel : std::uint32_t {
    Vertex = 0U,
    TessellationControl = 1U,
    TessellationEvaluation = 2U,
    Geometry = 3U,
    Fragment = 4U,
    GLCompute = 5U,
    Kernel = 6U,
    Unknown = 0xffffffffU,
};

struct WorkgroupSizeInfo final {
    bool present{false};
    bool uses_id_operands{false};
    // Literal LocalSize operands. They remain zero for LocalSizeId.
    std::uint32_t x{0U};
    std::uint32_t y{0U};
    std::uint32_t z{0U};
    // Raw result IDs for LocalSizeId; RIFT does not resolve constants or
    // specialization constants during the reflection pass.
    std::uint32_t x_id{0U};
    std::uint32_t y_id{0U};
    std::uint32_t z_id{0U};
};

struct EntryPointInfo final {
    ExecutionModel execution_model{ExecutionModel::Unknown};
    std::uint32_t execution_model_raw{0U};
    std::uint32_t function_id{0U};
    std::string name;
    std::vector<std::uint32_t> interface_ids;
    WorkgroupSizeInfo workgroup_size;
};

enum class DescriptorKind : std::uint8_t {
    unknown = 0U,
    uniform_buffer = 1U,
    storage_buffer = 2U,
    sampler = 3U,
    sampled_image = 4U,
    storage_image = 5U,
    combined_image_sampler = 6U,
};

struct DescriptorBindingInfo final {
    std::uint32_t variable_id{0U};
    std::uint32_t type_id{0U};
    std::uint32_t descriptor_set{0U};
    std::uint32_t binding{0U};
    std::uint32_t storage_class{0U};
    DescriptorKind kind{DescriptorKind::unknown};
    std::uint32_t array_rank{0U};
    // One for a scalar descriptor. Zero means runtime-sized or unresolved.
    std::uint32_t descriptor_count{1U};
    bool runtime_sized{false};
    bool readable{true};
    bool writable{true};
};

enum class BuiltInUniformity : std::uint8_t {
    subgroup_uniform,
    subgroup_divergent,
    unknown
};

inline constexpr std::uint32_t kNoBuiltInMember = 0xffffffffU;

struct BuiltInInfo final {
    std::uint32_t variable_id{0U};
    std::uint32_t builtin_raw{0U};
    std::uint32_t storage_class{0U};
    // kNoBuiltInMember denotes OpDecorate on the OpVariable. Otherwise this
    // is the OpMemberDecorate member index in the variable's interface block.
    std::uint32_t member_index{kNoBuiltInMember};
    // Conservative classification across invocations in one subgroup.
    // Unknown built-ins must never be treated as uniform.
    BuiltInUniformity uniformity{BuiltInUniformity::unknown};
};

struct PushConstantInfo final {
    std::uint32_t variable_id{0U};
    std::uint32_t type_id{0U};
    // The base pointer is common to all invocations. Dynamic offsets and
    // values loaded through it still require separate uniformity analysis.
    bool base_pointer_subgroup_uniform{true};
};

struct ModuleReport final {
    bool valid{false};
    std::uint32_t version{0U};
    std::uint32_t id_bound{0U};
    std::size_t instruction_count{0U};
    std::vector<std::uint32_t> capabilities;
    std::vector<EntryPointInfo> entry_points;
    std::vector<DescriptorBindingInfo> descriptor_bindings;
    std::vector<PushConstantInfo> push_constants;
    std::vector<BuiltInInfo> built_ins;
    std::vector<Diagnostic> diagnostics;
};

// Validates a SPIR-V module for Vulkan 1.4 and reflects its declared
// capabilities, entry points, interface IDs, BuiltIn decorations, push
// constant base-pointer uniformity, and LocalSize execution mode.
// LocalSizeId values are preserved as IDs and are not evaluated here.
[[nodiscard]] ModuleReport validate_module(
    std::span<const std::uint32_t> words);

} // namespace rift::spirv
