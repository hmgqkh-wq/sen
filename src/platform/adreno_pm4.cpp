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
