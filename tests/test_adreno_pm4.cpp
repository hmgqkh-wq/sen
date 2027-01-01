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
