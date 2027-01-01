#include "test_support.hpp"

#include "rift/platform/adreno_pm4.hpp"

#include <array>
#include <cstdint>
#include <limits>

RIFT_TEST(test_adreno_type7_header_encoding_and_parity) {
    using namespace rift::platform;

    std::uint32_t header = 0U;
    RIFT_CHECK(make_adreno_type7_header(kAdrenoCpNopOpcode, 1U, header));
    RIFT_CHECK(header == 0x70100001U);
    RIFT_CHECK(validate_adreno_type7_header(header));

    RIFT_CHECK(make_adreno_type7_header(0U, 0U, header));
    RIFT_CHECK(header == 0x70808000U);
    RIFT_CHECK(validate_adreno_type7_header(header));

    RIFT_CHECK(make_adreno_type7_header(
        kAdrenoCpWaitMemWritesOpcode, 0U, header));
    RIFT_CHECK(header == 0x70928000U);
    RIFT_CHECK(validate_adreno_type7_header(header));

    RIFT_CHECK(!make_adreno_type7_header(0x80U, 1U, header));
    RIFT_CHECK(header == 0U);
    RIFT_CHECK(!make_adreno_type7_header(
        0x10U, std::numeric_limits<std::uint32_t>::max(), header));
    RIFT_CHECK(header == 0U);
}

RIFT_TEST(test_adreno_type7_header_validator_rejects_bad_fields) {
    using rift::platform::validate_adreno_type7_header;

    RIFT_CHECK(!validate_adreno_type7_header(0U));
    RIFT_CHECK(!validate_adreno_type7_header(0x70108001U));
    RIFT_CHECK(!validate_adreno_type7_header(0x71100001U));
    RIFT_CHECK(!validate_adreno_type7_header(0x70104001U));
    RIFT_CHECK(!validate_adreno_type7_header(0x7F100001U));
}

RIFT_TEST(test_adreno_type7_cp_nop_emission) {
    using rift::platform::emit_adreno_type7_cp_nop;
    using rift::platform::validate_adreno_type7_header;

    std::array<std::uint32_t, 2U> packet{};
    std::size_t written = 99U;
    RIFT_CHECK(emit_adreno_type7_cp_nop(packet, written));
    RIFT_CHECK(written == 2U);
    RIFT_CHECK(packet[0] == 0x70100001U);
    RIFT_CHECK(validate_adreno_type7_header(packet[0]));
    RIFT_CHECK(packet[1] == 0U);

    std::array<std::uint32_t, 1U> too_small{};
    written = 99U;
    RIFT_CHECK(!emit_adreno_type7_cp_nop(too_small, written));
    RIFT_CHECK(written == 0U);
}


RIFT_TEST(test_adreno_type7_stream_validator_accepts_complete_packets) {
    using namespace rift::platform;

    std::uint32_t wait_for_idle = 0U;
    RIFT_CHECK(make_adreno_type7_header(0x26U, 0U, wait_for_idle));

    const std::array<std::uint32_t, 3U> stream{
        0x70100001U,
        0U,
        wait_for_idle};
    RIFT_CHECK(validate_adreno_type7_stream(stream));
}

RIFT_TEST(test_adreno_type7_stream_validator_rejects_truncation_and_bad_headers) {
    using namespace rift::platform;

    const std::array<std::uint32_t, 1U> truncated{
        0x70100001U};
    RIFT_CHECK(!validate_adreno_type7_stream(truncated));

    const std::array<std::uint32_t, 2U> bad_parity{
        0x70108001U,
        0U};
    RIFT_CHECK(!validate_adreno_type7_stream(bad_parity));

    const std::array<std::uint32_t, 2U> wrong_packet_type{
        0x40100001U,
        0U};
    RIFT_CHECK(!validate_adreno_type7_stream(wrong_packet_type));

    const std::array<std::uint32_t, 3U> trailing_garbage{
        0x70100001U,
        0U,
        0U};
    RIFT_CHECK(!validate_adreno_type7_stream(trailing_garbage));

    RIFT_CHECK(!validate_adreno_type7_stream(
        std::span<const std::uint32_t>{}));
}


RIFT_TEST(test_adreno_type7_cp_mem_write_packet) {
    using namespace rift::platform;

    std::array<std::uint32_t, 4U> packet{};
    std::size_t written = 99U;
    constexpr std::uint64_t address = 0x0000001212345678ULL;
    constexpr std::uint32_t value = 0xA840C0DEU;

    RIFT_CHECK(emit_adreno_type7_cp_mem_write(
        packet, written, address, value));
    RIFT_CHECK(written == 4U);
    RIFT_CHECK(packet[0] == 0x703D8003U);
    RIFT_CHECK(packet[1] == 0x12345678U);
    RIFT_CHECK(packet[2] == 0x00000012U);
    RIFT_CHECK(packet[3] == value);
    RIFT_CHECK(validate_adreno_type7_stream(packet));

    std::array<std::uint32_t, 3U> too_small{};
    written = 99U;
    RIFT_CHECK(!emit_adreno_type7_cp_mem_write(
        too_small, written, address, value));
    RIFT_CHECK(written == 0U);

    written = 99U;
    RIFT_CHECK(!emit_adreno_type7_cp_mem_write(
        packet, written, 0U, value));
    RIFT_CHECK(written == 0U);

    written = 99U;
    RIFT_CHECK(!emit_adreno_type7_cp_mem_write(
        packet, written, address + 1U, value));
    RIFT_CHECK(written == 0U);
}


RIFT_TEST(test_adreno_type7_cp_wait_mem_writes_emission) {
    using namespace rift::platform;

    std::array<std::uint32_t, 1U> packet{};
    std::size_t written = 99U;
    RIFT_CHECK(emit_adreno_type7_cp_wait_mem_writes(packet, written));
    RIFT_CHECK(written == 1U);
    RIFT_CHECK(packet[0U] == 0x70928000U);
    RIFT_CHECK(validate_adreno_type7_stream(packet));

    std::array<std::uint32_t, 0U> too_small{};
    written = 99U;
    RIFT_CHECK(!emit_adreno_type7_cp_wait_mem_writes(too_small, written));
    RIFT_CHECK(written == 0U);
}


RIFT_TEST(test_adreno_type7_cp_nop_mem_write_smoke_stream) {
    using namespace rift::platform;

    constexpr std::uint64_t output_base = 0x0000001212345600ULL;
    constexpr std::uint64_t write_address = output_base + 0x100U;
    constexpr std::size_t output_size = 0x200U;
    std::array<std::uint32_t, 7U> stream{};
    std::size_t nop_dwords = 0U;
    std::size_t write_dwords = 0U;
    std::size_t wait_dwords = 0U;

    RIFT_CHECK(emit_adreno_type7_cp_nop(
        std::span<std::uint32_t>{stream.data(), 2U}, nop_dwords));
    RIFT_CHECK(emit_adreno_type7_cp_mem_write(
        std::span<std::uint32_t>{stream.data() + 2U, 4U},
        write_dwords, write_address, 0xA840C0DEU));
    RIFT_CHECK(emit_adreno_type7_cp_wait_mem_writes(
        std::span<std::uint32_t>{stream.data() + 2U + write_dwords, 1U},
        wait_dwords));
    RIFT_CHECK(nop_dwords == 2U);
    RIFT_CHECK(write_dwords == 4U);
    RIFT_CHECK(wait_dwords == 1U);
    RIFT_CHECK(validate_adreno_type7_cp_nop_mem_write_smoke_stream(
        stream, output_base, output_size));

    // The target must fit all four bytes within the owned allocation.
    RIFT_CHECK(!validate_adreno_type7_cp_nop_mem_write_smoke_stream(
        stream, output_base, 0x100U));

    auto outside = stream;
    const std::uint64_t outside_address = output_base + output_size;
    outside[3U] = static_cast<std::uint32_t>(outside_address);
    outside[4U] = static_cast<std::uint32_t>(outside_address >> 32U);
    RIFT_CHECK(validate_adreno_type7_stream(outside));
    RIFT_CHECK(!validate_adreno_type7_cp_nop_mem_write_smoke_stream(
        outside, output_base, output_size));

    auto misaligned = stream;
    misaligned[3U] += 1U;
    RIFT_CHECK(!validate_adreno_type7_cp_nop_mem_write_smoke_stream(
        misaligned, output_base, output_size));

    auto unsupported_opcode = stream;
    std::uint32_t other_header = 0U;
    RIFT_CHECK(make_adreno_type7_header(0x26U, 3U, other_header));
    unsupported_opcode[2U] = other_header;
    RIFT_CHECK(validate_adreno_type7_stream(unsupported_opcode));
    RIFT_CHECK(!validate_adreno_type7_cp_nop_mem_write_smoke_stream(
        unsupported_opcode, output_base, output_size));

    auto unsupported_wait = stream;
    std::uint32_t other_wait_header = 0U;
    RIFT_CHECK(make_adreno_type7_header(0x26U, 0U, other_wait_header));
    unsupported_wait[6U] = other_wait_header;
    RIFT_CHECK(validate_adreno_type7_stream(unsupported_wait));
    RIFT_CHECK(!validate_adreno_type7_cp_nop_mem_write_smoke_stream(
        unsupported_wait, output_base, output_size));

    RIFT_CHECK(!validate_adreno_type7_cp_nop_mem_write_smoke_stream(
        stream, std::numeric_limits<std::uint64_t>::max() - 3U, 16U));
}


RIFT_TEST(test_adreno_type4_header_encoding_and_parity) {
    using namespace rift::platform;

    std::uint32_t header = 0U;
    RIFT_CHECK(make_adreno_type4_header(0x0A9B0U, 1U, header));
    RIFT_CHECK(header == 0x40A9B001U);
    RIFT_CHECK(validate_adreno_type4_header(header));

    RIFT_CHECK(make_adreno_type4_header(0x0A9B4U, 2U, header));
    RIFT_CHECK(header == 0x48A9B402U);
    RIFT_CHECK(validate_adreno_type4_header(header));

    RIFT_CHECK(!make_adreno_type4_header(0x40000U, 1U, header));
    RIFT_CHECK(header == 0U);
    RIFT_CHECK(!make_adreno_type4_header(0x0A9B0U, 0U, header));
    RIFT_CHECK(header == 0U);
    RIFT_CHECK(!make_adreno_type4_header(0x0A9B0U, 128U, header));
    RIFT_CHECK(header == 0U);
}

RIFT_TEST(test_adreno_type4_header_validator_rejects_bad_fields) {
    using rift::platform::validate_adreno_type4_header;

    RIFT_CHECK(!validate_adreno_type4_header(0U));
    RIFT_CHECK(!validate_adreno_type4_header(0x40A9B081U)); // bad count parity
    RIFT_CHECK(!validate_adreno_type4_header(0x48A9B001U)); // bad register parity
    RIFT_CHECK(!validate_adreno_type4_header(0x44A9B001U)); // reserved bit
    RIFT_CHECK(!validate_adreno_type4_header(0x70A9B001U)); // Type-7 tag
}

RIFT_TEST(test_adreno840_type4_compute_register_allow_list) {
    using namespace rift::platform;

    RIFT_CHECK(is_adreno840_compute_context_register_write(
        kAdreno840ChipId, 0x0A9B0U, 1U));
    RIFT_CHECK(is_adreno840_compute_context_register_write(
        kAdreno840ChipId, 0x0A9B4U, 2U));
    RIFT_CHECK(is_adreno840_compute_context_register_write(
        kAdreno840ChipId, 0x0A9F8U, 2U));
    RIFT_CHECK(!is_adreno840_compute_context_register_write(
        kAdreno840ChipId, 0x0A9B4U, 1U));
    RIFT_CHECK(!is_adreno840_compute_context_register_write(
        kAdreno840ChipId, 0x0A9B5U, 1U));
    RIFT_CHECK(!is_adreno840_compute_context_register_write(
        kAdreno840ChipId, 0x0A900U, 1U));
    RIFT_CHECK(!is_adreno840_compute_context_register_write(
        0x44050A30U, 0x0A9B0U, 1U));
}

RIFT_TEST(test_adreno840_type4_compute_register_write_emission) {
    using namespace rift::platform;

    const std::array<std::uint32_t, 1U> value{0x12345678U};
    std::array<std::uint32_t, 2U> packet{};
    std::size_t written = 0U;
    RIFT_CHECK(emit_adreno840_type4_compute_context_register_write(
        packet, written, kAdreno840ChipId, 0x0A9B0U, value));
    RIFT_CHECK(written == 2U);
    RIFT_CHECK(packet[0U] == 0x40A9B001U);
    RIFT_CHECK(packet[1U] == 0x12345678U);
    RIFT_CHECK(validate_adreno840_type4_compute_register_stream(
        packet, kAdreno840ChipId));

    const std::array<std::uint32_t, 2U> address{
        0x89ABCDEFU, 0x00000012U};
    std::array<std::uint32_t, 3U> wide_packet{};
    RIFT_CHECK(emit_adreno840_type4_compute_context_register_write(
        wide_packet, written, kAdreno840ChipId, 0x0A9B4U, address));
    RIFT_CHECK(written == 3U);
    RIFT_CHECK(wide_packet[0U] == 0x48A9B402U);
    RIFT_CHECK(wide_packet[1U] == address[0U]);
    RIFT_CHECK(wide_packet[2U] == address[1U]);

    std::array<std::uint32_t, 1U> too_small{};
    written = 77U;
    RIFT_CHECK(!emit_adreno840_type4_compute_context_register_write(
        too_small, written, kAdreno840ChipId, 0x0A9B0U, value));
    RIFT_CHECK(written == 0U);
}

RIFT_TEST(test_adreno840_type4_compute_register_stream_fail_closed) {
    using namespace rift::platform;

    const std::array<std::uint32_t, 4U> stream{
        0x40A9B001U, 0x11111111U,
        0x48A9B402U, 0x22222222U};
    // The second packet is truncated (two payload dwords are required).
    RIFT_CHECK(!validate_adreno840_type4_compute_register_stream(
        stream, kAdreno840ChipId));

    const std::array<std::uint32_t, 3U> good{
        0x48A9B402U, 0x22222222U, 0x33333333U};
    RIFT_CHECK(validate_adreno840_type4_compute_register_stream(
        good, kAdreno840ChipId));
    RIFT_CHECK(!validate_adreno840_type4_compute_register_stream(
        good, 0x44050A30U));

    std::uint32_t non_compute_header = 0U;
    RIFT_CHECK(make_adreno_type4_header(0x08500U, 1U, non_compute_header));
    const std::array<std::uint32_t, 2U> non_compute_register{
        non_compute_header, 0x00000001U};
    RIFT_CHECK(validate_adreno_type4_header(non_compute_header));
    RIFT_CHECK(!validate_adreno840_type4_compute_register_stream(
        non_compute_register, kAdreno840ChipId));
}


RIFT_TEST(test_adreno840_compute_geometry_plan_builds_1d_2d_and_3d) {
    using namespace rift::platform;

    Adreno840ComputeGeometryPlan plan{};
    RIFT_CHECK(make_adreno840_compute_geometry_plan(
        kAdreno840ChipId, 1U, {64U, 1U, 1U}, {32U, 1U, 1U}, plan));
    RIFT_CHECK((plan.global_size == std::array<std::uint32_t, 3U>{2048U, 1U, 1U}));
    RIFT_CHECK(plan.register_writes[0U].value == 0x000000FDU);
    RIFT_CHECK(plan.register_writes[7U].value == 0x000000FCU);
    RIFT_CHECK((plan.cp_exec_cs_payload ==
        std::array<std::uint32_t, 4U>{0U, 32U, 1U, 1U}));
    RIFT_CHECK(validate_adreno840_compute_geometry_plan(plan, kAdreno840ChipId));

    RIFT_CHECK(make_adreno840_compute_geometry_plan(
        kAdreno840ChipId, 2U, {8U, 8U, 1U}, {4U, 2U, 1U}, plan));
    RIFT_CHECK((plan.global_size == std::array<std::uint32_t, 3U>{32U, 16U, 1U}));
    RIFT_CHECK(validate_adreno840_compute_geometry_plan(plan, kAdreno840ChipId));

    RIFT_CHECK(make_adreno840_compute_geometry_plan(
        kAdreno840ChipId, 3U, {4U, 4U, 4U}, {2U, 2U, 2U}, plan));
    RIFT_CHECK((plan.global_size == std::array<std::uint32_t, 3U>{8U, 8U, 8U}));
    RIFT_CHECK(validate_adreno840_compute_geometry_plan(plan, kAdreno840ChipId));
}

RIFT_TEST(test_adreno840_compute_geometry_plan_fails_closed) {
    using namespace rift::platform;

    Adreno840ComputeGeometryPlan plan{};
    RIFT_CHECK(!make_adreno840_compute_geometry_plan(
        0x44050A30U, 1U, {64U, 1U, 1U}, {1U, 1U, 1U}, plan));
    RIFT_CHECK(!make_adreno840_compute_geometry_plan(
        kAdreno840ChipId, 0U, {64U, 1U, 1U}, {1U, 1U, 1U}, plan));
    RIFT_CHECK(!make_adreno840_compute_geometry_plan(
        kAdreno840ChipId, 4U, {64U, 1U, 1U}, {1U, 1U, 1U}, plan));
    RIFT_CHECK(!make_adreno840_compute_geometry_plan(
        kAdreno840ChipId, 1U, {1025U, 1U, 1U}, {1U, 1U, 1U}, plan));
    RIFT_CHECK(!make_adreno840_compute_geometry_plan(
        kAdreno840ChipId, 2U, {64U, 32U, 1U}, {1U, 1U, 1U}, plan));
    RIFT_CHECK(!make_adreno840_compute_geometry_plan(
        kAdreno840ChipId, 1U, {64U, 1U, 1U}, {1U, 2U, 1U}, plan));
    RIFT_CHECK(!make_adreno840_compute_geometry_plan(
        kAdreno840ChipId, 1U, {1024U, 1U, 1U},
        {UINT32_MAX, 1U, 1U}, plan));
}

RIFT_TEST(test_adreno840_compute_geometry_fragment_emits_and_validates) {
    using namespace rift::platform;

    Adreno840ComputeGeometryPlan plan{};
    RIFT_CHECK(make_adreno840_compute_geometry_plan(
        kAdreno840ChipId, 1U, {64U, 1U, 1U}, {64U, 1U, 1U}, plan));

    std::array<std::uint32_t, 27U> fragment{};
    std::size_t written = 0U;
    RIFT_CHECK(emit_adreno840_compute_geometry_fragment(
        fragment, written, kAdreno840ChipId, plan));
    RIFT_CHECK(written == fragment.size());
    RIFT_CHECK(validate_adreno840_compute_geometry_fragment(
        fragment, kAdreno840ChipId));
    RIFT_CHECK(!validate_adreno840_compute_geometry_fragment(
        fragment, 0x44050A30U));

    auto wrong_group = fragment;
    wrong_group[24U] += 1U; // workgroup count X no longer matches SP_CS_KERNEL_GROUP_X.
    RIFT_CHECK(!validate_adreno840_compute_geometry_fragment(
        wrong_group, kAdreno840ChipId));

    auto missing_geometry = fragment;
    missing_geometry[0U] = 0x40A9B001U;
    missing_geometry[1U] = 0U;
    // Replace the second packet with a duplicate NDRange[0] write.
    missing_geometry[2U] = 0x40A9B001U;
    missing_geometry[3U] = 0U;
    RIFT_CHECK(!validate_adreno840_compute_geometry_fragment(
        missing_geometry, kAdreno840ChipId));
}


RIFT_TEST(test_adreno840_compute_shader_image_load_rounds_and_encodes) {
    using namespace rift::platform;

    Adreno840ShaderImageLoad load{};
    constexpr std::uint64_t address = 0x0000001212345600ULL;
    RIFT_CHECK(make_adreno840_compute_shader_image_load(
        kAdreno840ChipId, address, 129U, 256U, load));
    RIFT_CHECK(load.num_units == 2U);
    RIFT_CHECK(load.required_bytes == 256U);
    RIFT_CHECK(load.packet[0U] == 0x70348003U);
    RIFT_CHECK(load.packet[1U] == ((2U << 16U) | (0x0DU << 18U) | (2U << 22U)));
    RIFT_CHECK(load.packet[2U] == 0x12345600U);
    RIFT_CHECK(load.packet[3U] == 0x00000012U);
    RIFT_CHECK(validate_adreno840_compute_shader_image_load(
        load, kAdreno840ChipId));

    std::array<std::uint32_t, 4U> emitted{};
    std::size_t written = 0U;
    RIFT_CHECK(emit_adreno840_compute_shader_image_load(
        emitted, written, kAdreno840ChipId, load));
    RIFT_CHECK(written == 4U);
    RIFT_CHECK(emitted == load.packet);
    RIFT_CHECK(validate_adreno840_compute_shader_image_load_packet(
        emitted, kAdreno840ChipId, address, 129U, 256U));
}

RIFT_TEST(test_adreno840_compute_shader_image_load_fails_closed) {
    using namespace rift::platform;

    Adreno840ShaderImageLoad load{};
    constexpr std::uint64_t address = 0x0000001212345600ULL;
    RIFT_CHECK(!make_adreno840_compute_shader_image_load(
        0x44050A30U, address, 128U, 128U, load));
    RIFT_CHECK(!make_adreno840_compute_shader_image_load(
        kAdreno840ChipId, address, 0U, 128U, load));
    RIFT_CHECK(!make_adreno840_compute_shader_image_load(
        kAdreno840ChipId, address + 2U, 128U, 128U, load));
    RIFT_CHECK(!make_adreno840_compute_shader_image_load(
        kAdreno840ChipId, address, 129U, 255U, load));
    RIFT_CHECK(!make_adreno840_compute_shader_image_load(
        kAdreno840ChipId, address, 131073U, 131200U, load));
    RIFT_CHECK(!make_adreno840_compute_shader_image_load(
        kAdreno840ChipId, std::numeric_limits<std::uint64_t>::max() - 3U,
        128U, 128U, load));

    RIFT_CHECK(make_adreno840_compute_shader_image_load(
        kAdreno840ChipId, address, 130944U, 130944U, load));
    RIFT_CHECK(load.num_units == 1023U);
    RIFT_CHECK(!make_adreno840_compute_shader_image_load(
        kAdreno840ChipId, address, 131072U, 131072U, load));
}

RIFT_TEST(test_adreno840_compute_shader_image_load_packet_validation) {
    using namespace rift::platform;

    Adreno840ShaderImageLoad load{};
    constexpr std::uint64_t address = 0x0000001212345600ULL;
    RIFT_CHECK(make_adreno840_compute_shader_image_load(
        kAdreno840ChipId, address, 128U, 128U, load));

    auto wrong_state_block = load.packet;
    wrong_state_block[1U] ^= (1U << 18U);
    RIFT_CHECK(!validate_adreno840_compute_shader_image_load_packet(
        wrong_state_block, kAdreno840ChipId, address, 128U, 128U));

    auto wrong_address = load.packet;
    wrong_address[2U] += 4U;
    RIFT_CHECK(!validate_adreno840_compute_shader_image_load_packet(
        wrong_address, kAdreno840ChipId, address, 128U, 128U));

    auto wrong_header = load.packet;
    wrong_header[0U] ^= (1U << 15U);
    RIFT_CHECK(!validate_adreno840_compute_shader_image_load_packet(
        wrong_header, kAdreno840ChipId, address, 128U, 128U));

    std::array<std::uint32_t, 3U> truncated{
        load.packet[0U], load.packet[1U], load.packet[2U]};
    RIFT_CHECK(!validate_adreno840_compute_shader_image_load_packet(
        truncated, kAdreno840ChipId, address, 128U, 128U));
}


RIFT_TEST(test_adreno840_compute_program_image_plan_binds_all_code_sizes) {
    using namespace rift::platform;

    constexpr std::uint64_t address = 0x0000001212345600ULL;
    Adreno840ComputeProgramImagePlan plan{};
    RIFT_CHECK(make_adreno840_compute_program_image_plan(
        kAdreno840ChipId, address, 129U, 256U, plan));
    RIFT_CHECK(plan.instruction_units == 2U);
    RIFT_CHECK(plan.packet_stream.size() == 11U);
    RIFT_CHECK(plan.packet_stream[0U] == 0x40A9B301U);
    RIFT_CHECK(plan.packet_stream[1U] == 0U);
    RIFT_CHECK(plan.packet_stream[2U] == 0x48A9B402U);
    RIFT_CHECK(plan.packet_stream[3U] == 0x12345600U);
    RIFT_CHECK(plan.packet_stream[4U] == 0x00000012U);
    RIFT_CHECK(plan.packet_stream[5U] == 0x40A9BC01U);
    RIFT_CHECK(plan.packet_stream[6U] == 2U);
    RIFT_CHECK(plan.packet_stream[7U] == 0x70348003U);
    RIFT_CHECK(validate_adreno840_compute_program_image_plan(
        plan, kAdreno840ChipId));

    std::array<std::uint32_t, 11U> emitted{};
    std::size_t written = 0U;
    RIFT_CHECK(emit_adreno840_compute_program_image_plan(
        emitted, written, kAdreno840ChipId, plan));
    RIFT_CHECK(written == emitted.size());
    RIFT_CHECK(emitted == plan.packet_stream);
    RIFT_CHECK(validate_adreno840_compute_program_image_stream(
        emitted, kAdreno840ChipId, address, 129U, 256U));
}

RIFT_TEST(test_adreno840_compute_program_image_plan_requires_shader_base_alignment) {
    using namespace rift::platform;

    Adreno840ComputeProgramImagePlan plan{};
    constexpr std::uint64_t aligned = 0x0000001212345600ULL;
    RIFT_CHECK(!make_adreno840_compute_program_image_plan(
        0x44050A30U, aligned, 128U, 128U, plan));
    RIFT_CHECK(!make_adreno840_compute_program_image_plan(
        kAdreno840ChipId, aligned + 4U, 128U, 128U, plan));
    RIFT_CHECK(!make_adreno840_compute_program_image_plan(
        kAdreno840ChipId, aligned, 129U, 255U, plan));
    RIFT_CHECK(make_adreno840_compute_program_image_plan(
        kAdreno840ChipId, aligned, 128U, 128U, plan));
    auto corrupted = plan.packet_stream;
    corrupted[3U] += 4U;
    RIFT_CHECK(!validate_adreno840_compute_program_image_stream(
        corrupted, kAdreno840ChipId, aligned, 128U, 128U));
}


RIFT_TEST(test_adreno840_u32_uav_descriptor_encodes_a8xx_desc_buffer) {
    using namespace rift::platform;

    const Adreno840U32UavBuffer buffer{
        0x0000001212345678ULL, 1024U};
    Adreno840U32UavDescriptor descriptor{};
    RIFT_CHECK(make_adreno840_u32_uav_descriptor(
        kAdreno840ChipId, buffer, descriptor));
    RIFT_CHECK(descriptor.words[0U] == 0x12345678U);
    RIFT_CHECK(descriptor.words[1U] == 0x00180012U);
    RIFT_CHECK(descriptor.words[2U] == 256U);
    RIFT_CHECK(descriptor.words[3U] == 0x00112C4BU);
    RIFT_CHECK(descriptor.words[4U] == 0U);
    for (std::size_t i = 5U; i < descriptor.words.size(); ++i) {
        RIFT_CHECK(descriptor.words[i] == 0U);
    }
    RIFT_CHECK(validate_adreno840_u32_uav_descriptor(
        descriptor, kAdreno840ChipId, buffer));
}

RIFT_TEST(test_adreno840_u32_uav_descriptor_rejects_bad_buffer_ranges) {
    using namespace rift::platform;

    Adreno840U32UavDescriptor descriptor{};
    RIFT_CHECK(!make_adreno840_u32_uav_descriptor(
        0x44050A30U, {0x12345678ULL, 64U}, descriptor));
    RIFT_CHECK(!make_adreno840_u32_uav_descriptor(
        kAdreno840ChipId, {0U, 64U}, descriptor));
    RIFT_CHECK(!make_adreno840_u32_uav_descriptor(
        kAdreno840ChipId, {0x1234567AULL, 64U}, descriptor));
    RIFT_CHECK(!make_adreno840_u32_uav_descriptor(
        kAdreno840ChipId, {0x12345678ULL, 0U}, descriptor));
    RIFT_CHECK(!make_adreno840_u32_uav_descriptor(
        kAdreno840ChipId, {0x12345678ULL, 66U}, descriptor));
    RIFT_CHECK(!make_adreno840_u32_uav_descriptor(
        kAdreno840ChipId, {(std::uint64_t{1U} << 49U), 64U}, descriptor));
    RIFT_CHECK(!make_adreno840_u32_uav_descriptor(
        kAdreno840ChipId, {(std::uint64_t{1U} << 49U) - 3U, 8U}, descriptor));
}

RIFT_TEST(test_adreno840_u32_uav_descriptor_table_emits_atomically) {
    using namespace rift::platform;

    const std::array<Adreno840U32UavBuffer, 2U> buffers{{
        {0x0000001212345678ULL, 1024U},
        {0x0000001223456780ULL, 64U}
    }};
    std::array<std::uint32_t, 32U> table{};
    std::size_t written = 0U;
    RIFT_CHECK(emit_adreno840_u32_uav_descriptor_table(
        table, written, kAdreno840ChipId, buffers));
    RIFT_CHECK(written == table.size());
    RIFT_CHECK(table[0U] == 0x12345678U);
    RIFT_CHECK(table[2U] == 256U);
    RIFT_CHECK(table[16U] == 0x23456780U);
    RIFT_CHECK(table[18U] == 16U);
    RIFT_CHECK(validate_adreno840_u32_uav_descriptor_table(
        table, kAdreno840ChipId, buffers));

    auto damaged = table;
    damaged[19U] ^= 0x1U;
    RIFT_CHECK(!validate_adreno840_u32_uav_descriptor_table(
        damaged, kAdreno840ChipId, buffers));

    std::array<std::uint32_t, 31U> too_small{};
    too_small.fill(0xDEADBEEFU);
    written = 99U;
    RIFT_CHECK(!emit_adreno840_u32_uav_descriptor_table(
        too_small, written, kAdreno840ChipId, buffers));
    RIFT_CHECK(written == 0U);
    RIFT_CHECK(too_small[0U] == 0xDEADBEEFU);

    const std::array<Adreno840U32UavBuffer, 2U> invalid{{
        {0x12345678ULL, 64U}, {0x1234567AULL, 64U}
    }};
    table.fill(0xA5A5A5A5U);
    written = 99U;
    RIFT_CHECK(!emit_adreno840_u32_uav_descriptor_table(
        table, written, kAdreno840ChipId, invalid));
    RIFT_CHECK(written == 0U);
    RIFT_CHECK(table[0U] == 0xA5A5A5A5U);
}

RIFT_TEST(test_adreno840_uav_table_state_fragment_encodes_all_bindings) {
    using namespace rift::platform;

    constexpr std::uint64_t table_address = 0x0000002276543200ULL;
    Adreno840UavTableStatePlan plan{};
    RIFT_CHECK(make_adreno840_uav_table_state_plan(
        kAdreno840ChipId, table_address, 2U, plan));
    RIFT_CHECK(plan.descriptor_bytes == 128U);
    RIFT_CHECK(plan.packet_stream.size() == 15U);
    RIFT_CHECK(plan.packet_stream[0U] == 0x48AB1F01U);
    RIFT_CHECK(plan.packet_stream[1U] == 0x60U);
    RIFT_CHECK(plan.packet_stream[2U] == 0x48AB1F01U);
    RIFT_CHECK(plan.packet_stream[3U] == 0U);
    RIFT_CHECK(plan.packet_stream[4U] == 0x40A9F802U);
    RIFT_CHECK(plan.packet_stream[5U] == 0x76543200U);
    RIFT_CHECK(plan.packet_stream[6U] == 0x22U);
    RIFT_CHECK(plan.packet_stream[7U] == 0x48AA0001U);
    RIFT_CHECK(plan.packet_stream[8U] == 2U);
    RIFT_CHECK(plan.packet_stream[9U] == 0x48A9BB01U);
    RIFT_CHECK(plan.packet_stream[10U] == 0x00800100U);
    RIFT_CHECK(plan.packet_stream[11U] == 0x70348003U);
    RIFT_CHECK(plan.packet_stream[12U] == 0x00B6C000U);
    RIFT_CHECK(plan.packet_stream[13U] == 0x76543200U);
    RIFT_CHECK(plan.packet_stream[14U] == 0x22U);
    RIFT_CHECK(validate_adreno840_uav_table_state_plan(
        plan, kAdreno840ChipId));

    std::array<std::uint32_t, 15U> emitted{};
    std::size_t written = 0U;
    RIFT_CHECK(emit_adreno840_uav_table_state_fragment(
        emitted, written, kAdreno840ChipId, plan));
    RIFT_CHECK(written == emitted.size());
    RIFT_CHECK(emitted == plan.packet_stream);
    RIFT_CHECK(validate_adreno840_uav_table_state_fragment(
        emitted, kAdreno840ChipId, table_address, 2U));

    auto wrong_count = emitted;
    wrong_count[8U] += 1U;
    RIFT_CHECK(!validate_adreno840_uav_table_state_fragment(
        wrong_count, kAdreno840ChipId, table_address, 2U));
}

RIFT_TEST(test_adreno840_uav_table_state_plan_fails_closed) {
    using namespace rift::platform;

    Adreno840UavTableStatePlan plan{};
    constexpr std::uint64_t aligned = 0x0000002276543200ULL;
    RIFT_CHECK(!make_adreno840_uav_table_state_plan(
        0x44050A30U, aligned, 1U, plan));
    RIFT_CHECK(!make_adreno840_uav_table_state_plan(
        kAdreno840ChipId, aligned, 0U, plan));
    RIFT_CHECK(!make_adreno840_uav_table_state_plan(
        kAdreno840ChipId, aligned, 128U, plan));
    RIFT_CHECK(!make_adreno840_uav_table_state_plan(
        kAdreno840ChipId, aligned + 4U, 1U, plan));
    RIFT_CHECK(!make_adreno840_uav_table_state_plan(
        kAdreno840ChipId, (std::uint64_t{1U} << 49U), 1U, plan));
    RIFT_CHECK(!make_adreno840_uav_table_state_plan(
        kAdreno840ChipId, (std::uint64_t{1U} << 49U) - 63U, 2U, plan));
}
