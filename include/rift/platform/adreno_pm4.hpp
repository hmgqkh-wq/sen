#pragma once

#include <array>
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



inline constexpr std::uint32_t kAdrenoCpLoadState6FragOpcode = 0x34U;
inline constexpr std::uint32_t kAdrenoCsShaderStateBlock = 0x0DU;
inline constexpr std::uint32_t kAdrenoShaderLoadGranularityBytes = 128U;

struct Adreno840ShaderImageLoad final {
    std::uint64_t gpu_address{0U};
    std::uint32_t image_bytes{0U};
    std::uint32_t allocation_bytes{0U};
    std::uint32_t num_units{0U};
    std::uint32_t required_bytes{0U};
    std::array<std::uint32_t, 4U> packet{};
};

// Emits the narrowly supported indirect shader-image load:
// ST_SHADER + SS6_INDIRECT + SB6_CS_SHADER + DST_OFF=0.
// The shader image is counted in 128-byte instruction groups. The allocation
// must cover the final padded group and the GPU address must be dword aligned.
[[nodiscard]] bool make_adreno840_compute_shader_image_load(
    std::uint32_t chip_id,
    std::uint64_t gpu_address,
    std::uint32_t image_bytes,
    std::uint32_t allocation_bytes,
    Adreno840ShaderImageLoad& output) noexcept;

[[nodiscard]] bool validate_adreno840_compute_shader_image_load(
    const Adreno840ShaderImageLoad& load,
    std::uint32_t chip_id) noexcept;

[[nodiscard]] bool emit_adreno840_compute_shader_image_load(
    std::span<std::uint32_t> destination,
    std::size_t& written_dwords,
    std::uint32_t chip_id,
    const Adreno840ShaderImageLoad& load) noexcept;

[[nodiscard]] bool validate_adreno840_compute_shader_image_load_packet(
    std::span<const std::uint32_t> packet,
    std::uint32_t chip_id,
    std::uint64_t gpu_address,
    std::uint32_t image_bytes,
    std::uint32_t allocation_bytes) noexcept;


inline constexpr std::size_t kAdreno840UavDescriptorDwords = 16U;
inline constexpr std::size_t kAdreno840UavDescriptorBytes = 64U;
inline constexpr std::uint32_t kAdreno840MaxUavDescriptors = 127U;

struct Adreno840U32UavBuffer final {
    std::uint64_t gpu_address{0U};
    std::uint32_t size_bytes{0U};
};

struct Adreno840U32UavDescriptor final {
    std::array<std::uint32_t, kAdreno840UavDescriptorDwords> words{};
};

// Strict A8XX DESC_BUFFER view for one R32_UINT buffer. The buffer base is a
// byte address (INSTANCE_DESC_BASE_LO/HI); size is expressed in 32-bit elements.
[[nodiscard]] bool make_adreno840_u32_uav_descriptor(
    std::uint32_t chip_id,
    const Adreno840U32UavBuffer& buffer,
    Adreno840U32UavDescriptor& output) noexcept;

[[nodiscard]] bool validate_adreno840_u32_uav_descriptor(
    const Adreno840U32UavDescriptor& descriptor,
    std::uint32_t chip_id,
    const Adreno840U32UavBuffer& buffer) noexcept;

[[nodiscard]] bool emit_adreno840_u32_uav_descriptor_table(
    std::span<std::uint32_t> destination,
    std::size_t& written_dwords,
    std::uint32_t chip_id,
    std::span<const Adreno840U32UavBuffer> buffers) noexcept;

[[nodiscard]] bool validate_adreno840_u32_uav_descriptor_table(
    std::span<const std::uint32_t> table,
    std::uint32_t chip_id,
    std::span<const Adreno840U32UavBuffer> buffers) noexcept;

struct Adreno840UavTableStatePlan final {
    std::uint64_t table_gpu_address{0U};
    std::uint32_t descriptor_count{0U};
    std::uint32_t descriptor_bytes{0U};
    std::array<std::uint32_t, 15U> packet_stream{};
};

// Builds the state fragment for a 64-byte-aligned array of A8XX DESC_BUFFER
// entries: marks CS/UAV state dirty, binds SP_CS_UAV_BASE/USIZE/CONFIG, then
// loads ST_UAV from SB6_CS_SHADER. It is not a full compute dispatch.
[[nodiscard]] bool make_adreno840_uav_table_state_plan(
    std::uint32_t chip_id,
    std::uint64_t table_gpu_address,
    std::uint32_t descriptor_count,
    Adreno840UavTableStatePlan& output) noexcept;

[[nodiscard]] bool validate_adreno840_uav_table_state_plan(
    const Adreno840UavTableStatePlan& plan,
    std::uint32_t chip_id) noexcept;

[[nodiscard]] bool emit_adreno840_uav_table_state_fragment(
    std::span<std::uint32_t> destination,
    std::size_t& written_dwords,
    std::uint32_t chip_id,
    const Adreno840UavTableStatePlan& plan) noexcept;

[[nodiscard]] bool validate_adreno840_uav_table_state_fragment(
    std::span<const std::uint32_t> stream,
    std::uint32_t chip_id,
    std::uint64_t table_gpu_address,
    std::uint32_t descriptor_count) noexcept;

inline constexpr std::uint32_t kAdrenoCpExecCsOpcode = 0x33U;


struct Adreno840ComputeProgramImagePlan final {
    std::uint64_t gpu_address{0U};
    std::uint32_t image_bytes{0U};
    std::uint32_t allocation_bytes{0U};
    std::uint32_t instruction_units{0U};
    // PC offset, SP_CS_BASE (64-bit), SP_CS_INSTR_SIZE, CP_LOAD_STATE6_FRAG.
    std::array<std::uint32_t, 11U> packet_stream{};
};

// Binds one shader image consistently to the A8XX compute program base,
// instruction-size register and indirect CS_SHADER load. SP_CS_BASE requires
// 256-byte alignment; this is stricter than the 4-byte CP_LOAD_STATE6 pointer.
[[nodiscard]] bool make_adreno840_compute_program_image_plan(
    std::uint32_t chip_id,
    std::uint64_t gpu_address,
    std::uint32_t image_bytes,
    std::uint32_t allocation_bytes,
    Adreno840ComputeProgramImagePlan& output) noexcept;

[[nodiscard]] bool validate_adreno840_compute_program_image_plan(
    const Adreno840ComputeProgramImagePlan& plan,
    std::uint32_t chip_id) noexcept;

[[nodiscard]] bool emit_adreno840_compute_program_image_plan(
    std::span<std::uint32_t> destination,
    std::size_t& written_dwords,
    std::uint32_t chip_id,
    const Adreno840ComputeProgramImagePlan& plan) noexcept;

[[nodiscard]] bool validate_adreno840_compute_program_image_stream(
    std::span<const std::uint32_t> stream,
    std::uint32_t chip_id,
    std::uint64_t gpu_address,
    std::uint32_t image_bytes,
    std::uint32_t allocation_bytes) noexcept;

struct Adreno840ComputeRegisterWrite final {
    std::uint32_t register_offset{0U};
    std::uint32_t value{0U};
};

struct Adreno840ComputeGeometryPlan final {
    std::uint32_t dimension{0U};
    std::array<std::uint32_t, 3U> local_size{1U, 1U, 1U};
    std::array<std::uint32_t, 3U> workgroup_count{1U, 1U, 1U};
    std::array<std::uint32_t, 3U> global_size{1U, 1U, 1U};
    // NDRange[0..7] plus kernel-group X/Y/Z.
    std::array<Adreno840ComputeRegisterWrite, 11U> register_writes{};
    // CP_EXEC_CS payload: reserved zero followed by workgroup counts X/Y/Z.
    std::array<std::uint32_t, 4U> cp_exec_cs_payload{};
};

// Builds only the NDRange/workgroup geometry required immediately around
// CP_EXEC_CS. It does not load a shader, descriptors, UAVs, or scratch memory.
[[nodiscard]] bool make_adreno840_compute_geometry_plan(
    std::uint32_t chip_id,
    std::uint32_t dimension,
    const std::array<std::uint32_t, 3U>& local_size,
    const std::array<std::uint32_t, 3U>& workgroup_count,
    Adreno840ComputeGeometryPlan& output) noexcept;

[[nodiscard]] bool validate_adreno840_compute_geometry_plan(
    const Adreno840ComputeGeometryPlan& plan,
    std::uint32_t chip_id) noexcept;

// Emits 11 bounded Type-4 context-register writes plus CP_EXEC_CS.
// The result is a geometry-only fragment, NOT a submit-ready compute IB.
[[nodiscard]] bool emit_adreno840_compute_geometry_fragment(
    std::span<std::uint32_t> destination,
    std::size_t& written_dwords,
    std::uint32_t chip_id,
    const Adreno840ComputeGeometryPlan& plan) noexcept;

[[nodiscard]] bool validate_adreno840_compute_geometry_fragment(
    std::span<const std::uint32_t> stream,
    std::uint32_t chip_id) noexcept;

inline constexpr std::uint32_t kAdrenoCpNopOpcode = 0x10U;
inline constexpr std::uint32_t kAdrenoCpMemWriteOpcode = 0x3DU;
inline constexpr std::uint32_t kAdrenoCpWaitMemWritesOpcode = 0x12U;

} // namespace rift::platform
