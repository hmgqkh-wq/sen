#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace rift::platform {

// Builds the conservative Type-7 packet subset used by the first direct-KGSL
// bring-up probe. This is not a shader ISA encoder or a graphics state builder.
[[nodiscard]] bool make_adreno_type7_header(
    std::uint32_t opcode,
    std::uint32_t payload_dwords,
    std::uint32_t& output) noexcept;

[[nodiscard]] bool validate_adreno_type7_header(
    std::uint32_t header) noexcept;

// Structural validator for a stream containing only Type-7 packets. It checks
// header parity and payload bounds; it does not certify opcode semantics.
[[nodiscard]] bool validate_adreno_type7_stream(
    std::span<const std::uint32_t> stream) noexcept;

// Emits CP_NOP with one ignored payload dword. The destination must contain
// two dwords. No registers, memory locations, render state, or shader state are
// modified by this packet.
[[nodiscard]] bool emit_adreno_type7_cp_nop(
    std::span<std::uint32_t> destination,
    std::size_t& written_dwords) noexcept;

inline constexpr std::uint32_t kAdrenoCpNopOpcode = 0x10U;

} // namespace rift::platform
