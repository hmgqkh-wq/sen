#include "rift/platform/adreno_pm4.hpp"

#include <algorithm>
#include <bit>
#include <limits>

namespace rift::platform {
namespace {

constexpr std::uint32_t kType7Tag = 0x70000000U;
constexpr std::uint32_t kType7TagMask = 0xF0000000U;
constexpr std::uint32_t kType7ReservedMask = 0x0F004000U;
constexpr std::uint32_t kPayloadCountMask = 0x00003FFFU;
constexpr std::uint32_t kOpcodeMask = 0x0000007FU;
constexpr std::uint32_t kCountParityShift = 15U;
constexpr std::uint32_t kOpcodeShift = 16U;
constexpr std::uint32_t kOpcodeParityShift = 23U;

constexpr std::uint32_t odd_parity_bit(const std::uint32_t value) noexcept {
    return (std::popcount(value) & 1) == 0 ? 1U : 0U;
}

} // namespace


namespace {

constexpr std::uint32_t kType4Tag = 0x40000000U;
constexpr std::uint32_t kType4TagMask = 0xF0000000U;
constexpr std::uint32_t kType4ReservedMask = 0x04000000U;
constexpr std::uint32_t kType4RegisterMask = 0x0003FFFFU;
constexpr std::uint32_t kType4CountMask = 0x0000007FU;
constexpr std::uint32_t kType4RegisterParityShift = 27U;
constexpr std::uint32_t kType4CountParityShift = 7U;

constexpr bool is_a840_compute_single_register(
    const std::uint32_t reg) noexcept {
    switch (reg) {
        case 0x0A9B0U: // SP_CS_CNTL_0
        case 0x0A9B1U: // SP_CS_CNTL_1
        case 0x0A9B3U: // SP_CS_PROGRAM_COUNTER_OFFSET
        case 0x0A9B6U: // SP_CS_PVT_MEM_PARAM
        case 0x0A9B9U: // SP_CS_PVT_MEM_SIZE
        case 0x0A9BBU: // SP_CS_CONFIG
        case 0x0A9BCU: // SP_CS_INSTR_SIZE
        case 0x0A9BDU: // SP_CS_PVT_MEM_STACK_OFFSET
        case 0x0A9CDU: // SP_CS_CONST_CONFIG
        case 0x0A9D4U: // SP_CS_NDRANGE_0
        case 0x0A9D5U: // SP_CS_NDRANGE_1
        case 0x0A9D6U: // SP_CS_NDRANGE_2
        case 0x0A9D7U: // SP_CS_NDRANGE_3
        case 0x0A9D8U: // SP_CS_NDRANGE_4
        case 0x0A9D9U: // SP_CS_NDRANGE_5
        case 0x0A9DAU: // SP_CS_NDRANGE_6
        case 0x0A9DBU: // SP_CS_WGE_CNTL
        case 0x0A9DCU: // SP_CS_KERNEL_GROUP_X
        case 0x0A9DDU: // SP_CS_KERNEL_GROUP_Y
        case 0x0A9DEU: // SP_CS_KERNEL_GROUP_Z
        case 0x0A9DFU: // SP_CS_NDRANGE_7
        case 0x0AA00U: // SP_CS_USIZE
        case 0x0AB00U: // SP_MODE_CNTL
        case 0x0AB1FU: // SP_UPDATE_CNTL
            return true;
        default:
            return false;
    }
}

constexpr bool is_a840_compute_wide_register(
    const std::uint32_t reg) noexcept {
    return reg == 0x0A9B4U || // SP_CS_BASE
        reg == 0x0A9B7U ||    // SP_CS_PVT_MEM_BASE
        reg == 0x0A9F8U;      // SP_CS_UAV_BASE
}

} // namespace

bool make_adreno_type4_header(
    const std::uint32_t register_offset,
    const std::uint32_t payload_dwords,
    std::uint32_t& output) noexcept {
    if (register_offset > kType4RegisterMask ||
        payload_dwords == 0U ||
        payload_dwords > kType4CountMask) {
        output = 0U;
        return false;
    }

    output = kType4Tag |
        payload_dwords |
        (odd_parity_bit(payload_dwords) << kType4CountParityShift) |
        (register_offset << 8U) |
        (odd_parity_bit(register_offset) << kType4RegisterParityShift);
    return true;
}

bool validate_adreno_type4_header(
    const std::uint32_t header) noexcept {
    if ((header & kType4TagMask) != kType4Tag ||
        (header & kType4ReservedMask) != 0U) {
        return false;
    }

    const std::uint32_t register_offset =
        (header >> 8U) & kType4RegisterMask;
    const std::uint32_t payload_dwords =
        header & kType4CountMask;
    const std::uint32_t count_parity =
        (header >> kType4CountParityShift) & 1U;
    const std::uint32_t register_parity =
        (header >> kType4RegisterParityShift) & 1U;

    return payload_dwords > 0U &&
        count_parity == odd_parity_bit(payload_dwords) &&
        register_parity == odd_parity_bit(register_offset);
}

bool is_adreno840_compute_context_register_write(
    const std::uint32_t chip_id,
    const std::uint32_t register_offset,
    const std::size_t payload_dwords) noexcept {
    if (chip_id != kAdreno840ChipId) return false;
    if (is_a840_compute_wide_register(register_offset)) {
        return payload_dwords == 2U;
    }
    return payload_dwords == 1U &&
        is_a840_compute_single_register(register_offset);
}

bool emit_adreno840_type4_compute_context_register_write(
    const std::span<std::uint32_t> destination,
    std::size_t& written_dwords,
    const std::uint32_t chip_id,
    const std::uint32_t register_offset,
    const std::span<const std::uint32_t> values) noexcept {
    written_dwords = 0U;
    if (!is_adreno840_compute_context_register_write(
            chip_id, register_offset, values.size()) ||
        destination.size() < values.size() + 1U) {
        return false;
    }

    std::uint32_t header = 0U;
    if (!make_adreno_type4_header(
            register_offset, static_cast<std::uint32_t>(values.size()),
            header)) {
        return false;
    }
    if (!validate_adreno_type4_header(header)) return false;

    destination[0U] = header;
    for (std::size_t i = 0U; i < values.size(); ++i) {
        destination[i + 1U] = values[i];
    }
    written_dwords = values.size() + 1U;
    return true;
}

bool validate_adreno840_type4_compute_register_stream(
    const std::span<const std::uint32_t> stream,
    const std::uint32_t chip_id) noexcept {
    if (chip_id != kAdreno840ChipId || stream.empty()) return false;

    std::size_t cursor = 0U;
    while (cursor < stream.size()) {
        const std::uint32_t header = stream[cursor];
        if (!validate_adreno_type4_header(header)) return false;

        const std::uint32_t reg =
            (header >> 8U) & kType4RegisterMask;
        const std::size_t count =
            static_cast<std::size_t>(header & kType4CountMask);
        if (!is_adreno840_compute_context_register_write(
                chip_id, reg, count)) {
            return false;
        }
        if (count > stream.size() - cursor - 1U) return false;
        cursor += count + 1U;
    }
    return cursor == stream.size();
}


bool make_adreno_type7_header(
    const std::uint32_t opcode,
    const std::uint32_t payload_dwords,
    std::uint32_t& output) noexcept {
    if (opcode > kOpcodeMask || payload_dwords > kPayloadCountMask) {
        output = 0U;
        return false;
    }

    output = kType7Tag |
        payload_dwords |
        (odd_parity_bit(payload_dwords) << kCountParityShift) |
        (opcode << kOpcodeShift) |
        (odd_parity_bit(opcode) << kOpcodeParityShift);
    return true;
}

bool validate_adreno_type7_header(const std::uint32_t header) noexcept {
    if ((header & kType7TagMask) != kType7Tag ||
        (header & kType7ReservedMask) != 0U) {
        return false;
    }

    const std::uint32_t opcode =
        (header >> kOpcodeShift) & kOpcodeMask;
    const std::uint32_t payload_dwords =
        header & kPayloadCountMask;
    const std::uint32_t count_parity =
        (header >> kCountParityShift) & 1U;
    const std::uint32_t opcode_parity =
        (header >> kOpcodeParityShift) & 1U;

    return count_parity == odd_parity_bit(payload_dwords) &&
        opcode_parity == odd_parity_bit(opcode);
}

bool validate_adreno_type7_stream(
    const std::span<const std::uint32_t> stream) noexcept {
    if (stream.empty()) {
        return false;
    }

    std::size_t cursor = 0U;
    while (cursor < stream.size()) {
        const std::uint32_t header = stream[cursor];
        if (!validate_adreno_type7_header(header)) {
            return false;
        }

        const std::size_t payload_dwords =
            static_cast<std::size_t>(header & kPayloadCountMask);
        const std::size_t available_after_header =
            stream.size() - cursor - 1U;
        if (payload_dwords > available_after_header) {
            return false;
        }

        cursor += 1U + payload_dwords;
    }

    return cursor == stream.size();
}

bool validate_adreno_type7_cp_nop_mem_write_smoke_stream(
    const std::span<const std::uint32_t> stream,
    const std::uint64_t output_gpu_address,
    const std::size_t output_size_bytes) noexcept {
    if (stream.size() != 7U || output_gpu_address == 0U ||
        (output_gpu_address & 0x3U) != 0U ||
        output_size_bytes < sizeof(std::uint32_t) ||
        !validate_adreno_type7_stream(stream)) {
        return false;
    }

    const std::uint64_t output_size =
        static_cast<std::uint64_t>(output_size_bytes);
    if (output_size - 1U >
        std::numeric_limits<std::uint64_t>::max() - output_gpu_address) {
        return false;
    }

    const std::uint32_t nop_header = stream[0U];
    const std::uint32_t write_header = stream[2U];
    const std::uint32_t wait_header = stream[6U];
    const std::uint32_t nop_opcode =
        (nop_header >> kOpcodeShift) & kOpcodeMask;
    const std::uint32_t nop_payload =
        nop_header & kPayloadCountMask;
    const std::uint32_t write_opcode =
        (write_header >> kOpcodeShift) & kOpcodeMask;
    const std::uint32_t write_payload =
        write_header & kPayloadCountMask;
    const std::uint32_t wait_opcode =
        (wait_header >> kOpcodeShift) & kOpcodeMask;
    const std::uint32_t wait_payload =
        wait_header & kPayloadCountMask;

    if (nop_opcode != kAdrenoCpNopOpcode || nop_payload != 1U ||
        write_opcode != kAdrenoCpMemWriteOpcode || write_payload != 3U ||
        wait_opcode != kAdrenoCpWaitMemWritesOpcode || wait_payload != 0U) {
        return false;
    }

    const std::uint64_t write_address =
        static_cast<std::uint64_t>(stream[3U]) |
        (static_cast<std::uint64_t>(stream[4U]) << 32U);
    if (write_address < output_gpu_address ||
        (write_address & 0x3U) != 0U) {
        return false;
    }

    const std::uint64_t offset = write_address - output_gpu_address;
    return offset <= output_size - sizeof(std::uint32_t);
}

bool emit_adreno_type7_cp_nop(
    const std::span<std::uint32_t> destination,
    std::size_t& written_dwords) noexcept {
    written_dwords = 0U;
    if (destination.size() < 2U) {
        return false;
    }

    std::uint32_t header = 0U;
    if (!make_adreno_type7_header(kAdrenoCpNopOpcode, 1U, header)) {
        return false;
    }

    destination[0] = header;
    destination[1] = 0U;
    written_dwords = 2U;
    return true;
}

bool emit_adreno_type7_cp_mem_write(
    const std::span<std::uint32_t> destination,
    std::size_t& written_dwords,
    const std::uint64_t gpu_address,
    const std::uint32_t value) noexcept {
    written_dwords = 0U;
    if (destination.size() < 4U || gpu_address == 0U ||
        (gpu_address & 0x3U) != 0U) {
        return false;
    }

    std::uint32_t header = 0U;
    if (!make_adreno_type7_header(kAdrenoCpMemWriteOpcode, 3U, header)) {
        return false;
    }

    destination[0] = header;
    destination[1] = static_cast<std::uint32_t>(gpu_address & 0xFFFFFFFFU);
    destination[2] = static_cast<std::uint32_t>(gpu_address >> 32U);
    destination[3] = value;
    written_dwords = 4U;
    return true;
}


namespace {

constexpr std::uint32_t kA840CsNdrange0 = 0x0A9D4U;
constexpr std::uint32_t kA840CsNdrange7 = 0x0A9DFU;
constexpr std::uint32_t kA840CsKernelGroupX = 0x0A9DCU;
constexpr std::uint32_t kA840NdrangeKernelDimMask = 0x00000003U;
constexpr std::uint32_t kA840NdrangeLocalXShift = 2U;
constexpr std::uint32_t kA840NdrangeLocalYShift = 12U;
constexpr std::uint32_t kA840NdrangeLocalZShift = 22U;
constexpr std::uint32_t kA840NdrangeLocalMask = 0x3FFU;
constexpr std::size_t kA840GeometryRegisterCount = 11U;
constexpr std::size_t kA840GeometryFragmentDwords =
    kA840GeometryRegisterCount * 2U + 5U;

constexpr std::uint32_t encode_local_size_minus_one(
    const std::array<std::uint32_t, 3U>& local) noexcept {
    return ((local[0] - 1U) << kA840NdrangeLocalXShift) |
        ((local[1] - 1U) << kA840NdrangeLocalYShift) |
        ((local[2] - 1U) << kA840NdrangeLocalZShift);
}

bool same_geometry_registers(
    const std::array<Adreno840ComputeRegisterWrite, 11U>& lhs,
    const std::array<Adreno840ComputeRegisterWrite, 11U>& rhs) noexcept {
    for (std::size_t i = 0U; i < lhs.size(); ++i) {
        if (lhs[i].register_offset != rhs[i].register_offset ||
            lhs[i].value != rhs[i].value) return false;
    }
    return true;
}

} // namespace


bool make_adreno840_compute_shader_image_load(
    const std::uint32_t chip_id,
    const std::uint64_t gpu_address,
    const std::uint32_t image_bytes,
    const std::uint32_t allocation_bytes,
    Adreno840ShaderImageLoad& output) noexcept {
    output = {};
    if (chip_id != kAdreno840ChipId || gpu_address == 0U ||
        (gpu_address & 0x3U) != 0U || image_bytes == 0U) {
        return false;
    }

    const std::uint64_t units =
        (static_cast<std::uint64_t>(image_bytes) +
         (kAdrenoShaderLoadGranularityBytes - 1U)) /
        kAdrenoShaderLoadGranularityBytes;
    if (units == 0U || units > 1023U) return false;

    const std::uint64_t required =
        units * kAdrenoShaderLoadGranularityBytes;
    if (required > allocation_bytes ||
        required > std::numeric_limits<std::uint32_t>::max() ||
        required - 1U >
            std::numeric_limits<std::uint64_t>::max() - gpu_address) {
        return false;
    }

    constexpr std::uint32_t kStateTypeShader = 0U;
    constexpr std::uint32_t kStateSourceIndirect = 2U;
    constexpr std::uint32_t kDestinationOffset = 0U;
    const std::uint32_t state_word =
        kDestinationOffset |
        (kStateTypeShader << 14U) |
        (kStateSourceIndirect << 16U) |
        (kAdrenoCsShaderStateBlock << 18U) |
        (static_cast<std::uint32_t>(units) << 22U);

    std::uint32_t header = 0U;
    if (!make_adreno_type7_header(
            kAdrenoCpLoadState6FragOpcode, 3U, header)) {
        return false;
    }

    output.gpu_address = gpu_address;
    output.image_bytes = image_bytes;
    output.allocation_bytes = allocation_bytes;
    output.num_units = static_cast<std::uint32_t>(units);
    output.required_bytes = static_cast<std::uint32_t>(required);
    output.packet = {
        header,
        state_word,
        static_cast<std::uint32_t>(gpu_address & 0xFFFFFFFFU),
        static_cast<std::uint32_t>(gpu_address >> 32U)};
    return validate_adreno840_compute_shader_image_load(output, chip_id);
}

bool validate_adreno840_compute_shader_image_load(
    const Adreno840ShaderImageLoad& load,
    const std::uint32_t chip_id) noexcept {
    if (chip_id != kAdreno840ChipId || load.gpu_address == 0U ||
        (load.gpu_address & 0x3U) != 0U || load.image_bytes == 0U) {
        return false;
    }

    const std::uint64_t units =
        (static_cast<std::uint64_t>(load.image_bytes) +
         (kAdrenoShaderLoadGranularityBytes - 1U)) /
        kAdrenoShaderLoadGranularityBytes;
    if (units == 0U || units > 1023U) return false;
    const std::uint64_t required =
        units * kAdrenoShaderLoadGranularityBytes;
    if (required > load.allocation_bytes ||
        required > std::numeric_limits<std::uint32_t>::max() ||
        required - 1U >
            std::numeric_limits<std::uint64_t>::max() - load.gpu_address) {
        return false;
    }

    constexpr std::uint32_t kStateTypeShader = 0U;
    constexpr std::uint32_t kStateSourceIndirect = 2U;
    constexpr std::uint32_t kDestinationOffset = 0U;
    const std::uint32_t expected_state_word =
        kDestinationOffset |
        (kStateTypeShader << 14U) |
        (kStateSourceIndirect << 16U) |
        (kAdrenoCsShaderStateBlock << 18U) |
        (static_cast<std::uint32_t>(units) << 22U);

    std::uint32_t expected_header = 0U;
    if (!make_adreno_type7_header(
            kAdrenoCpLoadState6FragOpcode, 3U, expected_header)) {
        return false;
    }
    const std::array<std::uint32_t, 4U> expected_packet{
        expected_header,
        expected_state_word,
        static_cast<std::uint32_t>(load.gpu_address & 0xFFFFFFFFU),
        static_cast<std::uint32_t>(load.gpu_address >> 32U)};
    return load.num_units == units &&
        load.required_bytes == required &&
        load.packet == expected_packet;
}

bool emit_adreno840_compute_shader_image_load(
    const std::span<std::uint32_t> destination,
    std::size_t& written_dwords,
    const std::uint32_t chip_id,
    const Adreno840ShaderImageLoad& load) noexcept {
    written_dwords = 0U;
    if (destination.size() < load.packet.size() ||
        !validate_adreno840_compute_shader_image_load(load, chip_id)) {
        return false;
    }
    for (std::size_t i = 0U; i < load.packet.size(); ++i) {
        destination[i] = load.packet[i];
    }
    written_dwords = load.packet.size();
    return true;
}

bool validate_adreno840_compute_shader_image_load_packet(
    const std::span<const std::uint32_t> packet,
    const std::uint32_t chip_id,
    const std::uint64_t gpu_address,
    const std::uint32_t image_bytes,
    const std::uint32_t allocation_bytes) noexcept {
    if (packet.size() != 4U) return false;
    Adreno840ShaderImageLoad expected{};
    if (!make_adreno840_compute_shader_image_load(
            chip_id, gpu_address, image_bytes, allocation_bytes, expected)) {
        return false;
    }
    return std::equal(packet.begin(), packet.end(),
                      expected.packet.begin(), expected.packet.end());
}



bool make_adreno840_compute_program_image_plan(
    const std::uint32_t chip_id,
    const std::uint64_t gpu_address,
    const std::uint32_t image_bytes,
    const std::uint32_t allocation_bytes,
    Adreno840ComputeProgramImagePlan& output) noexcept {
    output = {};
    if (chip_id != kAdreno840ChipId ||
        (gpu_address & 0xFFU) != 0U) {
        return false;
    }

    Adreno840ShaderImageLoad shader_load{};
    if (!make_adreno840_compute_shader_image_load(
            chip_id, gpu_address, image_bytes, allocation_bytes, shader_load)) {
        return false;
    }

    constexpr std::uint32_t kProgramCounterOffsetRegister = 0x0A9B3U;
    constexpr std::uint32_t kShaderBaseRegister = 0x0A9B4U;
    constexpr std::uint32_t kInstructionSizeRegister = 0x0A9BCU;

    std::array<std::uint32_t, 11U> stream{};
    std::size_t cursor = 0U;
    const std::array<std::uint32_t, 1U> pc_offset{0U};
    std::size_t written = 0U;
    if (!emit_adreno840_type4_compute_context_register_write(
            std::span<std::uint32_t>{stream}.subspan(cursor), written,
            chip_id, kProgramCounterOffsetRegister, pc_offset) ||
        written != 2U) {
        return false;
    }
    cursor += written;

    const std::array<std::uint32_t, 2U> base_words{
        static_cast<std::uint32_t>(gpu_address & 0xFFFFFFFFU),
        static_cast<std::uint32_t>(gpu_address >> 32U)};
    if (!emit_adreno840_type4_compute_context_register_write(
            std::span<std::uint32_t>{stream}.subspan(cursor), written,
            chip_id, kShaderBaseRegister, base_words) ||
        written != 3U) {
        return false;
    }
    cursor += written;

    const std::array<std::uint32_t, 1U> instruction_units{
        shader_load.num_units};
    if (!emit_adreno840_type4_compute_context_register_write(
            std::span<std::uint32_t>{stream}.subspan(cursor), written,
            chip_id, kInstructionSizeRegister, instruction_units) ||
        written != 2U) {
        return false;
    }
    cursor += written;

    for (const std::uint32_t word : shader_load.packet) {
        stream[cursor++] = word;
    }
    if (cursor != stream.size()) return false;

    output.gpu_address = gpu_address;
    output.image_bytes = image_bytes;
    output.allocation_bytes = allocation_bytes;
    output.instruction_units = shader_load.num_units;
    output.packet_stream = stream;
    // Builder owns construction; the independent validator rebuilds this plan
    // and compares it, so calling the validator here would recurse indefinitely.
    return true;
}

bool validate_adreno840_compute_program_image_plan(
    const Adreno840ComputeProgramImagePlan& plan,
    const std::uint32_t chip_id) noexcept {
    Adreno840ComputeProgramImagePlan expected{};
    if (!make_adreno840_compute_program_image_plan(
            chip_id, plan.gpu_address, plan.image_bytes,
            plan.allocation_bytes, expected)) {
        return false;
    }
    return plan.instruction_units == expected.instruction_units &&
        plan.packet_stream == expected.packet_stream;
}

bool emit_adreno840_compute_program_image_plan(
    const std::span<std::uint32_t> destination,
    std::size_t& written_dwords,
    const std::uint32_t chip_id,
    const Adreno840ComputeProgramImagePlan& plan) noexcept {
    written_dwords = 0U;
    if (destination.size() < plan.packet_stream.size() ||
        !validate_adreno840_compute_program_image_plan(plan, chip_id)) {
        return false;
    }
    for (std::size_t i = 0U; i < plan.packet_stream.size(); ++i) {
        destination[i] = plan.packet_stream[i];
    }
    written_dwords = plan.packet_stream.size();
    return true;
}

bool validate_adreno840_compute_program_image_stream(
    const std::span<const std::uint32_t> stream,
    const std::uint32_t chip_id,
    const std::uint64_t gpu_address,
    const std::uint32_t image_bytes,
    const std::uint32_t allocation_bytes) noexcept {
    if (stream.size() != 11U) return false;
    Adreno840ComputeProgramImagePlan expected{};
    if (!make_adreno840_compute_program_image_plan(
            chip_id, gpu_address, image_bytes, allocation_bytes, expected)) {
        return false;
    }
    return std::equal(stream.begin(), stream.end(),
                      expected.packet_stream.begin(), expected.packet_stream.end());
}



namespace {

constexpr std::uint64_t kAdreno840GpuAddressLimit = (std::uint64_t{1U} << 49U) - 1U;
constexpr std::uint32_t kAdreno840UavBufferType = 0x4U; // A6XX_TEX_BUFFER
constexpr std::uint32_t kAdreno840R32UintFormat = 0x4BU; // FMT6_32_UINT
constexpr std::uint32_t kAdreno840SwizzleZero = 0x1U;
constexpr std::uint32_t kAdreno840SwizzleOne = 0x2U;
constexpr std::uint32_t kAdreno840SwizzleX = 0x3U;
constexpr std::uint32_t kAdreno840StructSizeTexels = 1U;

constexpr std::uint32_t kAdreno840SpUpdateCntlRegister = 0x0AB1FU;
constexpr std::uint32_t kAdreno840SpCsConfigRegister = 0x0A9BBU;
constexpr std::uint32_t kAdreno840SpCsUavBaseRegister = 0x0A9F8U;
constexpr std::uint32_t kAdreno840SpCsUsizeRegister = 0x0AA00U;
constexpr std::uint32_t kAdreno840SpUpdateCsState = 1U << 5U;
constexpr std::uint32_t kAdreno840SpUpdateCsUav = 1U << 6U;
constexpr std::uint32_t kAdreno840SpCsConfigEnabled = 1U << 8U;
constexpr std::uint32_t kAdreno840SpCsConfigNuavShift = 22U;

constexpr bool valid_adreno840_gpu_range(
    const std::uint64_t address,
    const std::uint64_t size) noexcept {
    return address != 0U && size != 0U &&
        address <= kAdreno840GpuAddressLimit &&
        size - 1U <= kAdreno840GpuAddressLimit - address;
}

} // namespace

bool make_adreno840_u32_uav_descriptor(
    const std::uint32_t chip_id,
    const Adreno840U32UavBuffer& buffer,
    Adreno840U32UavDescriptor& output) noexcept {
    output = {};
    if (chip_id != kAdreno840ChipId ||
        (buffer.gpu_address & 0x3U) != 0U ||
        buffer.size_bytes == 0U ||
        (buffer.size_bytes & 0x3U) != 0U ||
        !valid_adreno840_gpu_range(buffer.gpu_address, buffer.size_bytes)) {
        return false;
    }

    const std::uint32_t element_count = buffer.size_bytes / 4U;
    if (element_count == 0U) return false;

    output.words[0U] =
        static_cast<std::uint32_t>(buffer.gpu_address & 0xFFFFFFFFU);
    output.words[1U] =
        static_cast<std::uint32_t>((buffer.gpu_address >> 32U) & 0x1FFFFU) |
        (kAdreno840UavBufferType << 17U) |
        (kAdreno840StructSizeTexels << 20U);
    output.words[2U] = element_count;
    output.words[3U] =
        kAdreno840R32UintFormat |
        (kAdreno840SwizzleX << 10U) |
        (kAdreno840SwizzleZero << 13U) |
        (kAdreno840SwizzleZero << 16U) |
        (kAdreno840SwizzleOne << 19U);
    // DESC_BUFFER does not define the texture TILE_MODE fields; keep DW4 zero.
    output.words[4U] = 0U;
    return true;
}

bool validate_adreno840_u32_uav_descriptor(
    const Adreno840U32UavDescriptor& descriptor,
    const std::uint32_t chip_id,
    const Adreno840U32UavBuffer& buffer) noexcept {
    Adreno840U32UavDescriptor expected{};
    if (!make_adreno840_u32_uav_descriptor(chip_id, buffer, expected)) {
        return false;
    }
    return descriptor.words == expected.words;
}

bool emit_adreno840_u32_uav_descriptor_table(
    const std::span<std::uint32_t> destination,
    std::size_t& written_dwords,
    const std::uint32_t chip_id,
    const std::span<const Adreno840U32UavBuffer> buffers) noexcept {
    written_dwords = 0U;
    if (chip_id != kAdreno840ChipId || buffers.empty() ||
        buffers.size() > kAdreno840MaxUavDescriptors ||
        buffers.size() >
            std::numeric_limits<std::size_t>::max() /
                kAdreno840UavDescriptorDwords) {
        return false;
    }
    const std::size_t required_dwords =
        buffers.size() * kAdreno840UavDescriptorDwords;
    if (destination.size() < required_dwords) return false;

    // Validate every entry before modifying the caller's descriptor table.
    for (const Adreno840U32UavBuffer& buffer : buffers) {
        Adreno840U32UavDescriptor candidate{};
        if (!make_adreno840_u32_uav_descriptor(chip_id, buffer, candidate)) {
            return false;
        }
    }

    std::size_t cursor = 0U;
    for (const Adreno840U32UavBuffer& buffer : buffers) {
        Adreno840U32UavDescriptor descriptor{};
        if (!make_adreno840_u32_uav_descriptor(chip_id, buffer, descriptor)) {
            return false;
        }
        for (const std::uint32_t word : descriptor.words) {
            destination[cursor++] = word;
        }
    }
    written_dwords = cursor;
    return cursor == required_dwords;
}

bool validate_adreno840_u32_uav_descriptor_table(
    const std::span<const std::uint32_t> table,
    const std::uint32_t chip_id,
    const std::span<const Adreno840U32UavBuffer> buffers) noexcept {
    if (chip_id != kAdreno840ChipId || buffers.empty() ||
        buffers.size() > kAdreno840MaxUavDescriptors ||
        buffers.size() >
            std::numeric_limits<std::size_t>::max() /
                kAdreno840UavDescriptorDwords) {
        return false;
    }
    const std::size_t required_dwords =
        buffers.size() * kAdreno840UavDescriptorDwords;
    if (table.size() != required_dwords) return false;

    std::size_t cursor = 0U;
    for (const Adreno840U32UavBuffer& buffer : buffers) {
        Adreno840U32UavDescriptor expected{};
        if (!make_adreno840_u32_uav_descriptor(chip_id, buffer, expected)) {
            return false;
        }
        for (const std::uint32_t word : expected.words) {
            if (table[cursor++] != word) return false;
        }
    }
    return cursor == table.size();
}

bool make_adreno840_uav_table_state_plan(
    const std::uint32_t chip_id,
    const std::uint64_t table_gpu_address,
    const std::uint32_t descriptor_count,
    Adreno840UavTableStatePlan& output) noexcept {
    output = {};
    if (chip_id != kAdreno840ChipId ||
        descriptor_count == 0U ||
        descriptor_count > kAdreno840MaxUavDescriptors ||
        (table_gpu_address & 0x3FU) != 0U) {
        return false;
    }

    const std::uint64_t descriptor_bytes =
        static_cast<std::uint64_t>(descriptor_count) *
        kAdreno840UavDescriptorBytes;
    if (descriptor_bytes > std::numeric_limits<std::uint32_t>::max() ||
        !valid_adreno840_gpu_range(table_gpu_address, descriptor_bytes)) {
        return false;
    }

    std::array<std::uint32_t, 15U> stream{};
    std::size_t cursor = 0U;
    std::size_t written = 0U;

    const std::array<std::uint32_t, 1U> dirty_cs_state{
        kAdreno840SpUpdateCsState | kAdreno840SpUpdateCsUav};
    if (!emit_adreno840_type4_compute_context_register_write(
            std::span<std::uint32_t>{stream}.subspan(cursor), written,
            chip_id, kAdreno840SpUpdateCntlRegister, dirty_cs_state) ||
        written != 2U) {
        return false;
    }
    cursor += written;

    const std::array<std::uint32_t, 1U> clear_cs_state{0U};
    if (!emit_adreno840_type4_compute_context_register_write(
            std::span<std::uint32_t>{stream}.subspan(cursor), written,
            chip_id, kAdreno840SpUpdateCntlRegister, clear_cs_state) ||
        written != 2U) {
        return false;
    }
    cursor += written;

    const std::array<std::uint32_t, 2U> table_address_words{
        static_cast<std::uint32_t>(table_gpu_address & 0xFFFFFFFFU),
        static_cast<std::uint32_t>(table_gpu_address >> 32U)};
    if (!emit_adreno840_type4_compute_context_register_write(
            std::span<std::uint32_t>{stream}.subspan(cursor), written,
            chip_id, kAdreno840SpCsUavBaseRegister, table_address_words) ||
        written != 3U) {
        return false;
    }
    cursor += written;

    const std::array<std::uint32_t, 1U> uav_count{descriptor_count};
    if (!emit_adreno840_type4_compute_context_register_write(
            std::span<std::uint32_t>{stream}.subspan(cursor), written,
            chip_id, kAdreno840SpCsUsizeRegister, uav_count) ||
        written != 2U) {
        return false;
    }
    cursor += written;

    const std::uint32_t config =
        kAdreno840SpCsConfigEnabled |
        (descriptor_count << kAdreno840SpCsConfigNuavShift);
    const std::array<std::uint32_t, 1U> config_value{config};
    if (!emit_adreno840_type4_compute_context_register_write(
            std::span<std::uint32_t>{stream}.subspan(cursor), written,
            chip_id, kAdreno840SpCsConfigRegister, config_value) ||
        written != 2U) {
        return false;
    }
    cursor += written;

    std::uint32_t load_header = 0U;
    if (!make_adreno_type7_header(
            kAdrenoCpLoadState6FragOpcode, 3U, load_header)) {
        return false;
    }
    constexpr std::uint32_t kStateTypeUav = 3U;
    constexpr std::uint32_t kStateSourceIndirect = 2U;
    const std::uint32_t load_state_word =
        (kStateTypeUav << 14U) |
        (kStateSourceIndirect << 16U) |
        (kAdrenoCsShaderStateBlock << 18U) |
        (descriptor_count << 22U);
    stream[cursor++] = load_header;
    stream[cursor++] = load_state_word;
    stream[cursor++] =
        static_cast<std::uint32_t>(table_gpu_address & 0xFFFFFFFFU);
    stream[cursor++] = static_cast<std::uint32_t>(table_gpu_address >> 32U);

    if (cursor != stream.size()) return false;
    output.table_gpu_address = table_gpu_address;
    output.descriptor_count = descriptor_count;
    output.descriptor_bytes = static_cast<std::uint32_t>(descriptor_bytes);
    output.packet_stream = stream;
    return true;
}

bool validate_adreno840_uav_table_state_plan(
    const Adreno840UavTableStatePlan& plan,
    const std::uint32_t chip_id) noexcept {
    Adreno840UavTableStatePlan expected{};
    if (!make_adreno840_uav_table_state_plan(
            chip_id, plan.table_gpu_address, plan.descriptor_count, expected)) {
        return false;
    }
    return plan.descriptor_bytes == expected.descriptor_bytes &&
        plan.packet_stream == expected.packet_stream;
}

bool emit_adreno840_uav_table_state_fragment(
    const std::span<std::uint32_t> destination,
    std::size_t& written_dwords,
    const std::uint32_t chip_id,
    const Adreno840UavTableStatePlan& plan) noexcept {
    written_dwords = 0U;
    if (destination.size() < plan.packet_stream.size() ||
        !validate_adreno840_uav_table_state_plan(plan, chip_id)) {
        return false;
    }
    for (std::size_t i = 0U; i < plan.packet_stream.size(); ++i) {
        destination[i] = plan.packet_stream[i];
    }
    written_dwords = plan.packet_stream.size();
    return true;
}

bool validate_adreno840_uav_table_state_fragment(
    const std::span<const std::uint32_t> stream,
    const std::uint32_t chip_id,
    const std::uint64_t table_gpu_address,
    const std::uint32_t descriptor_count) noexcept {
    if (stream.size() != 15U) return false;
    Adreno840UavTableStatePlan expected{};
    if (!make_adreno840_uav_table_state_plan(
            chip_id, table_gpu_address, descriptor_count, expected)) {
        return false;
    }
    return std::equal(stream.begin(), stream.end(),
                      expected.packet_stream.begin(), expected.packet_stream.end());
}


bool make_adreno840_compute_geometry_plan(
    const std::uint32_t chip_id,
    const std::uint32_t dimension,
    const std::array<std::uint32_t, 3U>& local_size,
    const std::array<std::uint32_t, 3U>& workgroup_count,
    Adreno840ComputeGeometryPlan& output) noexcept {
    output = {};
    if (chip_id != kAdreno840ChipId || dimension < 1U || dimension > 3U) {
        return false;
    }

    std::uint64_t local_invocations = 1U;
    std::array<std::uint32_t, 3U> global_size{};
    for (std::size_t axis = 0U; axis < 3U; ++axis) {
        if (local_size[axis] == 0U || local_size[axis] > 1024U ||
            workgroup_count[axis] == 0U) {
            return false;
        }
        if (axis >= dimension &&
            (local_size[axis] != 1U || workgroup_count[axis] != 1U)) {
            return false;
        }
        local_invocations *= local_size[axis];
        const std::uint64_t global =
            static_cast<std::uint64_t>(local_size[axis]) *
            workgroup_count[axis];
        if (global == 0U || global > UINT32_MAX) return false;
        global_size[axis] = static_cast<std::uint32_t>(global);
    }
    if (local_invocations > 1024U) return false;

    const std::uint32_t ndrange0 =
        dimension | encode_local_size_minus_one(local_size);
    const std::uint32_t ndrange7 =
        encode_local_size_minus_one(local_size);
    const std::array<Adreno840ComputeRegisterWrite, 11U> writes{{
        {kA840CsNdrange0 + 0U, ndrange0},
        {kA840CsNdrange0 + 1U, global_size[0U]},
        {kA840CsNdrange0 + 2U, 0U},
        {kA840CsNdrange0 + 3U, global_size[1U]},
        {kA840CsNdrange0 + 4U, 0U},
        {kA840CsNdrange0 + 5U, global_size[2U]},
        {kA840CsNdrange0 + 6U, 0U},
        {kA840CsNdrange7, ndrange7},
        {kA840CsKernelGroupX + 0U, workgroup_count[0U]},
        {kA840CsKernelGroupX + 1U, workgroup_count[1U]},
        {kA840CsKernelGroupX + 2U, workgroup_count[2U]}
    }};

    for (const Adreno840ComputeRegisterWrite& write : writes) {
        if (!is_adreno840_compute_context_register_write(
                chip_id, write.register_offset, 1U)) {
            return false;
        }
    }

    output.dimension = dimension;
    output.local_size = local_size;
    output.workgroup_count = workgroup_count;
    output.global_size = global_size;
    output.register_writes = writes;
    output.cp_exec_cs_payload = {
        0U, workgroup_count[0U], workgroup_count[1U], workgroup_count[2U]};
    return true;
}

bool validate_adreno840_compute_geometry_plan(
    const Adreno840ComputeGeometryPlan& plan,
    const std::uint32_t chip_id) noexcept {
    Adreno840ComputeGeometryPlan expected{};
    if (!make_adreno840_compute_geometry_plan(
            chip_id, plan.dimension, plan.local_size,
            plan.workgroup_count, expected)) {
        return false;
    }
    return plan.global_size == expected.global_size &&
        same_geometry_registers(plan.register_writes, expected.register_writes) &&
        plan.cp_exec_cs_payload == expected.cp_exec_cs_payload;
}

bool emit_adreno840_compute_geometry_fragment(
    const std::span<std::uint32_t> destination,
    std::size_t& written_dwords,
    const std::uint32_t chip_id,
    const Adreno840ComputeGeometryPlan& plan) noexcept {
    written_dwords = 0U;
    if (!validate_adreno840_compute_geometry_plan(plan, chip_id) ||
        destination.size() < kA840GeometryFragmentDwords) {
        return false;
    }

    std::size_t cursor = 0U;
    for (const Adreno840ComputeRegisterWrite& write : plan.register_writes) {
        const std::array<std::uint32_t, 1U> value{write.value};
        std::size_t packet_dwords = 0U;
        if (!emit_adreno840_type4_compute_context_register_write(
                destination.subspan(cursor), packet_dwords,
                chip_id, write.register_offset, value) ||
            packet_dwords != 2U) {
            return false;
        }
        cursor += packet_dwords;
    }

    std::uint32_t exec_header = 0U;
    if (!make_adreno_type7_header(
            kAdrenoCpExecCsOpcode, 4U, exec_header)) {
        return false;
    }
    destination[cursor++] = exec_header;
    for (const std::uint32_t value : plan.cp_exec_cs_payload) {
        destination[cursor++] = value;
    }
    if (cursor != kA840GeometryFragmentDwords) return false;
    written_dwords = cursor;
    return true;
}

bool validate_adreno840_compute_geometry_fragment(
    const std::span<const std::uint32_t> stream,
    const std::uint32_t chip_id) noexcept {
    if (chip_id != kAdreno840ChipId ||
        stream.size() != kA840GeometryFragmentDwords) {
        return false;
    }

    std::array<Adreno840ComputeRegisterWrite, 11U> writes{};
    std::uint32_t seen = 0U;
    std::size_t cursor = 0U;
    for (std::size_t packet = 0U; packet < writes.size(); ++packet) {
        const std::uint32_t header = stream[cursor];
        if (!validate_adreno_type4_header(header) ||
            (header & kType4CountMask) != 1U) {
            return false;
        }
        const std::uint32_t reg =
            (header >> 8U) & kType4RegisterMask;
        std::size_t write_index = writes.size();
        if (reg >= kA840CsNdrange0 &&
            reg <= kA840CsNdrange0 + 6U) {
            write_index = static_cast<std::size_t>(reg - kA840CsNdrange0);
        } else if (reg == kA840CsNdrange7) {
            write_index = 7U;
        } else if (reg >= kA840CsKernelGroupX &&
                   reg <= kA840CsKernelGroupX + 2U) {
            write_index = 8U + static_cast<std::size_t>(
                reg - kA840CsKernelGroupX);
        }
        if (write_index >= writes.size() ||
            (seen & (1U << write_index)) != 0U ||
            !is_adreno840_compute_context_register_write(
                chip_id, reg, 1U)) {
            return false;
        }
        seen |= 1U << write_index;
        writes[write_index] = {reg, stream[cursor + 1U]};
        cursor += 2U;
    }
    if (seen != 0x7FFU || cursor + 5U != stream.size()) return false;

    const std::uint32_t exec_header = stream[cursor++];
    if (!validate_adreno_type7_header(exec_header) ||
        ((exec_header >> kOpcodeShift) & kOpcodeMask) !=
            kAdrenoCpExecCsOpcode ||
        (exec_header & kPayloadCountMask) != 4U) {
        return false;
    }
    std::array<std::uint32_t, 4U> payload{};
    for (std::uint32_t& word : payload) word = stream[cursor++];
    if (cursor != stream.size() || payload[0U] != 0U) return false;

    const std::uint32_t ndrange0 = writes[0U].value;
    const std::uint32_t dimension = ndrange0 & kA840NdrangeKernelDimMask;
    const std::array<std::uint32_t, 3U> local_size{
        ((ndrange0 >> kA840NdrangeLocalXShift) & kA840NdrangeLocalMask) + 1U,
        ((ndrange0 >> kA840NdrangeLocalYShift) & kA840NdrangeLocalMask) + 1U,
        ((ndrange0 >> kA840NdrangeLocalZShift) & kA840NdrangeLocalMask) + 1U};
    const std::array<std::uint32_t, 3U> groups{
        writes[8U].value, writes[9U].value, writes[10U].value};
    if (payload[1U] != groups[0U] ||
        payload[2U] != groups[1U] ||
        payload[3U] != groups[2U]) {
        return false;
    }

    Adreno840ComputeGeometryPlan expected{};
    if (!make_adreno840_compute_geometry_plan(
            chip_id, dimension, local_size, groups, expected)) {
        return false;
    }
    return same_geometry_registers(writes, expected.register_writes) &&
        payload == expected.cp_exec_cs_payload;
}


bool emit_adreno_type7_cp_wait_mem_writes(
    const std::span<std::uint32_t> destination,
    std::size_t& written_dwords) noexcept {
    written_dwords = 0U;
    if (destination.empty()) {
        return false;
    }

    std::uint32_t header = 0U;
    if (!make_adreno_type7_header(
            kAdrenoCpWaitMemWritesOpcode, 0U, header)) {
        return false;
    }

    destination[0U] = header;
    written_dwords = 1U;
    return true;
}

} // namespace rift::platform
