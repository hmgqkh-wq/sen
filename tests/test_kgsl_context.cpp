#include "test_support.hpp"

#include "rift/platform/kgsl_context.hpp"
#include "rift/platform/kgsl_memory.hpp"

RIFT_TEST(test_kgsl_context_flag_composition) {
    using namespace rift::platform;

    const KgslContextOptions defaults{};
    RIFT_CHECK(kgsl_context_flags(defaults) == 0x00500012U);

    const KgslContextOptions compute_like{
        false, false, false};
    RIFT_CHECK(kgsl_context_flags(compute_like) == 0U);

    const KgslContextOptions no_preamble{
        true, false, true};
    RIFT_CHECK(kgsl_context_flags(no_preamble) == 0x00500002U);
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
