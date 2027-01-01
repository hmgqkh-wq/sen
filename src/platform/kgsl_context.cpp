#include "rift/platform/kgsl_context.hpp"

#include "rift/platform/kgsl_memory.hpp"

#include <cerrno>
#include <cstdint>
#include <utility>

#if defined(__ANDROID__)
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace rift::platform {
namespace {

constexpr std::uint32_t kKgslContextNoGmemAlloc = 0x00000002U;
constexpr std::uint32_t kKgslContextPreamble = 0x00000010U;
constexpr std::uint32_t kKgslContextTypeVk = 5U;
constexpr std::uint32_t kKgslContextTypeShift = 20U;

#if defined(__ANDROID__)

struct KgslDrawContextCreate final {
    std::uint32_t flags;
    std::uint32_t drawctxt_id;
};

struct KgslDrawContextDestroy final {
    std::uint32_t drawctxt_id;
};

struct KgslDeviceWaitTimestampContext final {
    std::uint32_t context_id;
    std::uint32_t timestamp;
    std::uint32_t timeout;
};

static_assert(sizeof(KgslDrawContextCreate) == 8U);
static_assert(sizeof(KgslDrawContextDestroy) == 4U);
static_assert(sizeof(KgslDeviceWaitTimestampContext) == 12U);

constexpr std::uint32_t kKgslMaximumWaitMs = 120000U;

constexpr unsigned long kIoctlDrawContextCreate =
    static_cast<unsigned long>(_IOWR(0x09, 0x13, KgslDrawContextCreate));
constexpr unsigned long kIoctlDrawContextDestroy =
    static_cast<unsigned long>(_IOW(0x09, 0x14, KgslDrawContextDestroy));
constexpr unsigned long kIoctlWaitTimestampContext =
    static_cast<unsigned long>(
        _IOW(0x09, 0x07, KgslDeviceWaitTimestampContext));

KgslContextResult system_error(const int error) noexcept {
    return {KgslContextStatus::system_error, error};
}

#endif

} // namespace

std::uint32_t kgsl_context_flags(
    const KgslContextOptions& options) noexcept {
    std::uint32_t flags = 0U;
    if (options.vulkan_context) {
        flags |= kKgslContextTypeVk << kKgslContextTypeShift;
    }
    if (options.preamble) {
        flags |= kKgslContextPreamble;
    }
    if (options.no_gmem_allocation) {
        flags |= kKgslContextNoGmemAlloc;
    }
    return flags;
}

KgslContext::~KgslContext() {
    release_noexcept();
}

KgslContext::KgslContext(KgslContext&& other) noexcept {
    *this = std::move(other);
}

KgslContext& KgslContext::operator=(KgslContext&& other) noexcept {
    if (this == &other) {
        return *this;
    }
    release_noexcept();
    descriptor_ = std::exchange(other.descriptor_, -1);
    id_ = std::exchange(other.id_, 0U);
    flags_ = std::exchange(other.flags_, 0U);
    return *this;
}

KgslContextResult KgslContext::create(
    KgslDevice& device,
    const KgslContextOptions& options) noexcept {
    if (valid()) {
        return {KgslContextStatus::invalid_argument, 0};
    }
#if defined(__ANDROID__)
    if (!device.is_open() || device.descriptor_ < 0) {
        return {KgslContextStatus::device_not_open, 0};
    }

    const int owned_descriptor = ::dup(device.descriptor_);
    if (owned_descriptor < 0) {
        const int error = errno;
        return system_error(error);
    }

    const std::uint32_t requested_flags = kgsl_context_flags(options);
    KgslDrawContextCreate request{requested_flags, 0U};
    if (::ioctl(owned_descriptor, kIoctlDrawContextCreate, &request) < 0) {
        const int error = errno;
        (void)::close(owned_descriptor);
        return system_error(error);
    }

    descriptor_ = owned_descriptor;
    id_ = request.drawctxt_id;
    flags_ = requested_flags;
    return {KgslContextStatus::success, 0};
#else
    (void)device;
    (void)options;
    return {KgslContextStatus::unsupported_platform, 0};
#endif
}

bool KgslContext::valid() const noexcept {
    return descriptor_ >= 0;
}

std::uint32_t KgslContext::id() const noexcept {
    return id_;
}

std::uint32_t KgslContext::flags() const noexcept {
    return flags_;
}

KgslContextResult KgslContext::wait_timestamp(
    const std::uint32_t timestamp,
    const std::uint32_t timeout_ms) noexcept {
    if (!valid()) {
        return {KgslContextStatus::not_created, 0};
    }
#if defined(__ANDROID__)
    if (timeout_ms == 0U || timeout_ms > kKgslMaximumWaitMs) {
        return {KgslContextStatus::invalid_argument, 0};
    }

    KgslDeviceWaitTimestampContext request{id_, timestamp, timeout_ms};
    if (::ioctl(descriptor_, kIoctlWaitTimestampContext, &request) < 0) {
        const int error = errno;
        if (error == ETIMEDOUT) {
            return {KgslContextStatus::timeout, error};
        }
        return system_error(error);
    }
    return {KgslContextStatus::success, 0};
#else
    (void)timestamp;
    (void)timeout_ms;
    return {KgslContextStatus::unsupported_platform, 0};
#endif
}

KgslContextResult KgslContext::destroy() noexcept {
    if (!valid()) {
        return {KgslContextStatus::not_created, 0};
    }
#if defined(__ANDROID__)
    KgslDrawContextDestroy request{id_};
    if (::ioctl(descriptor_, kIoctlDrawContextDestroy, &request) < 0) {
        const int error = errno;
        return system_error(error);
    }
    (void)::close(descriptor_);
#endif
    descriptor_ = -1;
    id_ = 0U;
    flags_ = 0U;
    return {KgslContextStatus::success, 0};
}

void KgslContext::release_noexcept() noexcept {
    if (!valid()) {
        return;
    }
#if defined(__ANDROID__)
    KgslDrawContextDestroy request{id_};
    (void)::ioctl(descriptor_, kIoctlDrawContextDestroy, &request);
    (void)::close(descriptor_);
#endif
    descriptor_ = -1;
    id_ = 0U;
    flags_ = 0U;
}

} // namespace rift::platform
