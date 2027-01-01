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
