#include "test_support.hpp"

#include "rift/platform/kgsl_context.hpp"
#include "rift/platform/kgsl_memory.hpp"

#include <cerrno>
#include <limits>

RIFT_TEST(test_kgsl_context_flag_composition) {
    using namespace rift::platform;

    const KgslContextOptions defaults{};
    // Production contexts allow the kernel to manage GMEM as required by
    // graphics workloads; NO_GMEM_ALLOC is opt-in for probe-only contexts.
    RIFT_CHECK(kgsl_context_flags(defaults) == 0x00500010U);

    const KgslContextOptions compute_like{
        false, false, false};
    RIFT_CHECK(kgsl_context_flags(compute_like) == 0U);

    const KgslContextOptions no_preamble{
        true, false, true};
    RIFT_CHECK(kgsl_context_flags(no_preamble) == 0x00500002U);

    const KgslContextOptions probe_only{
        true, true, true};
    RIFT_CHECK(kgsl_context_flags(probe_only) == 0x00500012U);
}

RIFT_TEST(test_host_kgsl_context_is_platform_gated) {
#if !defined(__ANDROID__)
    using namespace rift::platform;

    KgslDevice device;
    KgslContext context;
    RIFT_CHECK(context.create(device).status ==
               KgslContextStatus::unsupported_platform);
    RIFT_CHECK(!context.valid());
    RIFT_CHECK(context.id() == 0U);
    RIFT_CHECK(context.wait_timestamp(1U, 100U).status ==
               KgslContextStatus::not_created);
    RIFT_CHECK(context.destroy().status ==
               KgslContextStatus::not_created);
#endif
}


RIFT_TEST(test_kgsl_command_range_validation) {
    using rift::platform::valid_kgsl_command_range;

    RIFT_CHECK(valid_kgsl_command_range(64U, 0U, 4U));
    RIFT_CHECK(valid_kgsl_command_range(64U, 4U, 60U));
    RIFT_CHECK(!valid_kgsl_command_range(64U, 0U, 0U));
    RIFT_CHECK(!valid_kgsl_command_range(64U, 2U, 4U));
    RIFT_CHECK(!valid_kgsl_command_range(64U, 0U, 6U));
    RIFT_CHECK(!valid_kgsl_command_range(64U, 60U, 8U));
    RIFT_CHECK(!valid_kgsl_command_range(
        64U, std::numeric_limits<std::size_t>::max(), 4U));
}

RIFT_TEST(test_host_kgsl_submit_requires_a_live_context) {
#if !defined(__ANDROID__)
    using namespace rift::platform;

    KgslContext context;
    const KgslSubmissionResult result = context.submit({}, {});
    RIFT_CHECK(result.status == KgslSubmissionStatus::context_not_created);
    RIFT_CHECK(result.timestamp == 0U);
#endif
}


RIFT_TEST(test_kgsl_timestamp_sequence_comparison) {
    using rift::platform::kgsl_timestamp_has_reached;

    RIFT_CHECK(kgsl_timestamp_has_reached(7U, 7U));
    RIFT_CHECK(kgsl_timestamp_has_reached(8U, 7U));
    RIFT_CHECK(!kgsl_timestamp_has_reached(6U, 7U));
    RIFT_CHECK(kgsl_timestamp_has_reached(1U, UINT32_MAX));
    RIFT_CHECK(kgsl_timestamp_has_reached(0U, UINT32_MAX));
    RIFT_CHECK(!kgsl_timestamp_has_reached(UINT32_MAX, 1U));
    RIFT_CHECK(!kgsl_timestamp_has_reached(0x7FFFFFFFU, UINT32_MAX));
}


RIFT_TEST(test_kgsl_context_faulted_submission_remains_accepted) {
    using namespace rift::platform;

    const KgslSubmissionResult result{
        KgslSubmissionStatus::context_faulted,
        EPROTO,
        17U,
        KgslSubmissionMechanism::submit_commands};

    RIFT_CHECK(static_cast<bool>(result));
    RIFT_CHECK(result.status == KgslSubmissionStatus::context_faulted);
    RIFT_CHECK(result.system_error == EPROTO);
    RIFT_CHECK(result.timestamp == 17U);
    RIFT_CHECK(result.mechanism ==
               KgslSubmissionMechanism::submit_commands);
}

RIFT_TEST(test_kgsl_rejected_submission_is_not_accepted) {
    using namespace rift::platform;

    const KgslSubmissionResult result{
        KgslSubmissionStatus::system_error,
        EIO,
        0U,
        KgslSubmissionMechanism::submit_commands};

    RIFT_CHECK(!static_cast<bool>(result));
}


RIFT_TEST(test_kgsl_submission_descriptor_count_limits) {
    using rift::platform::valid_kgsl_submission_counts;

    RIFT_CHECK(valid_kgsl_submission_counts(1U, 0U));
    RIFT_CHECK(valid_kgsl_submission_counts(64U, 1936U));
    RIFT_CHECK(valid_kgsl_submission_counts(1U, 1999U));
    RIFT_CHECK(!valid_kgsl_submission_counts(64U, 1937U));
    RIFT_CHECK(!valid_kgsl_submission_counts(1U, 2000U));
    RIFT_CHECK(!valid_kgsl_submission_counts(65U, 0U));
    RIFT_CHECK(!valid_kgsl_submission_counts(0U, 1U));
    RIFT_CHECK(!valid_kgsl_submission_counts(
        std::numeric_limits<std::size_t>::max(), 1U));
}
