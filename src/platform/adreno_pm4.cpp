#include "rift/platform/adreno_pm4.hpp"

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
