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

// Strict validator for the one safe bring-up stream supported by the probe:
// exactly CP_NOP + CP_MEM_WRITE + CP_WAIT_MEM_WRITES, with the write target
// contained in the caller-provided KGSL allocation.
[[nodiscard]] bool validate_adreno_type7_cp_nop_mem_write_smoke_stream(
    std::span<const std::uint32_t> stream,
    std::uint64_t output_gpu_address,
    std::size_t output_size_bytes) noexcept;

// Emits CP_NOP with one ignored payload dword. The destination must contain
// two dwords. No registers, memory locations, render state, or shader state are
// modified by this packet.
[[nodiscard]] bool emit_adreno_type7_cp_nop(
    std::span<std::uint32_t> destination,
    std::size_t& written_dwords) noexcept;

// Emits CP_MEM_WRITE: a 64-bit GPU virtual address and one 32-bit value.
// The caller must pass an allocation owned by the same KGSL client/context.
[[nodiscard]] bool emit_adreno_type7_cp_mem_write(
    std::span<std::uint32_t> destination,
    std::size_t& written_dwords,
    std::uint64_t gpu_address,
    std::uint32_t value) noexcept;

// Emits CP_WAIT_MEM_WRITES with no payload, ensuring the preceding CP writes
// have completed before the KGSL timestamp/readback path advances.
[[nodiscard]] bool emit_adreno_type7_cp_wait_mem_writes(
    std::span<std::uint32_t> destination,
    std::size_t& written_dwords) noexcept;


inline constexpr std::uint32_t kAdreno840ChipId = 0x44050A31U;

// A8XX Type-4 headers carry a context-register offset and a contiguous dword
// payload. The writer below is deliberately restricted to the known SP_CS
// context-register window; it is not a general register-write facility.
[[nodiscard]] bool make_adreno_type4_header(
    std::uint32_t register_offset,
    std::uint32_t payload_dwords,
    std::uint32_t& output) noexcept;

[[nodiscard]] bool validate_adreno_type4_header(
    std::uint32_t header) noexcept;

// True only for the allow-listed A8XX compute context registers. The three
// 64-bit base registers must be written as a complete adjacent dword pair.
[[nodiscard]] bool is_adreno840_compute_context_register_write(
    std::uint32_t chip_id,
    std::uint32_t register_offset,
    std::size_t payload_dwords) noexcept;

[[nodiscard]] bool emit_adreno840_type4_compute_context_register_write(
    std::span<std::uint32_t> destination,
    std::size_t& written_dwords,
    std::uint32_t chip_id,
    std::uint32_t register_offset,
    std::span<const std::uint32_t> values) noexcept;

// Strict offline validator for Type-4 compute-context register writes only.
// This does not certify register values, shader ABI, or a runnable dispatch.
[[nodiscard]] bool validate_adreno840_type4_compute_register_stream(
    std::span<const std::uint32_t> stream,
    std::uint32_t chip_id) noexcept;

inline constexpr std::uint32_t kAdrenoCpNopOpcode = 0x10U;
inline constexpr std::uint32_t kAdrenoCpMemWriteOpcode = 0x3DU;
inline constexpr std::uint32_t kAdrenoCpWaitMemWritesOpcode = 0x12U;

} // namespace rift::platform
