#include "test_support.hpp"

#include "rift/platform/kgsl_memory.hpp"

#include <cstddef>
#include <limits>

RIFT_TEST(test_kgsl_memory_range_validation) {
    using rift::platform::valid_kgsl_memory_range;

    RIFT_CHECK(!valid_kgsl_memory_range(0U, 0U, 1U));
    RIFT_CHECK(!valid_kgsl_memory_range(64U, 0U, 0U));
    RIFT_CHECK(valid_kgsl_memory_range(64U, 0U, 64U));
    RIFT_CHECK(valid_kgsl_memory_range(64U, 63U, 1U));
    RIFT_CHECK(!valid_kgsl_memory_range(64U, 63U, 2U));
    RIFT_CHECK(!valid_kgsl_memory_range(64U, 65U, 1U));
    RIFT_CHECK(!valid_kgsl_memory_range(
        64U, std::numeric_limits<std::size_t>::max(), 1U));
    RIFT_CHECK(valid_kgsl_memory_range(
        std::numeric_limits<std::size_t>::max(), 1U,
        std::numeric_limits<std::size_t>::max() - 1U));
}

RIFT_TEST(test_host_kgsl_memory_reports_unsupported) {
#if !defined(__ANDROID__)
    using namespace rift::platform;

    KgslDevice device;
    const KgslMemoryResult opened = device.open();
    RIFT_CHECK(opened.status == KgslMemoryStatus::unsupported_platform);
    RIFT_CHECK(!device.is_open());

    KgslBuffer buffer;
    RIFT_CHECK(!buffer.valid());
    RIFT_CHECK(!buffer.is_cpu_mapped());
    RIFT_CHECK(buffer.mapped_bytes().empty());
    RIFT_CHECK(buffer.sync_to_gpu(0U, 1U).status ==
               KgslMemoryStatus::invalid_argument);
    RIFT_CHECK(buffer.sync_from_gpu(0U, 1U).status ==
               KgslMemoryStatus::invalid_argument);

    const KgslMemoryResult zero_size =
        device.allocate_buffer(0U, buffer);
    RIFT_CHECK(zero_size.status == KgslMemoryStatus::invalid_argument);
#endif
}
