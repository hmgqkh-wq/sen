#include "rift/platform/kgsl_context.hpp"

#include "rift/platform/kgsl_memory.hpp"

#include <cerrno>
#include <cstdint>
#include <limits>
#include <unordered_set>
#include <utility>
#include <vector>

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

struct KgslCommandObject final {
    std::uint64_t offset;
    std::uint64_t gpuaddr;
    std::uint64_t size;
    std::uint32_t flags;
    std::uint32_t id;
};

struct KgslGpuCommand final {
    std::uint64_t flags;
    std::uint64_t cmdlist;
    std::uint32_t cmdsize;
    std::uint32_t numcmds;
    std::uint64_t objlist;
    std::uint32_t objsize;
    std::uint32_t numobjs;
    std::uint64_t synclist;
    std::uint32_t syncsize;
    std::uint32_t numsyncs;
    std::uint32_t context_id;
    std::uint32_t timestamp;
};

static_assert(sizeof(KgslDrawContextCreate) == 8U);
static_assert(sizeof(KgslDrawContextDestroy) == 4U);
static_assert(sizeof(KgslDeviceWaitTimestampContext) == 12U);
static_assert(sizeof(KgslCommandObject) == 32U);
static_assert(offsetof(KgslCommandObject, id) == 28U);
static_assert(sizeof(KgslGpuCommand) == 56U);
static_assert(offsetof(KgslGpuCommand, timestamp) == 52U);
static_assert(sizeof(void*) == 8U);

constexpr std::uint32_t kKgslMaximumWaitMs = 120000U;
constexpr std::uint32_t kKgslCmdlistIb = 0x00000001U;
constexpr std::uint32_t kKgslObjlistMemobj = 0x00000008U;
constexpr std::size_t kKgslMaximumCommandBuffers = 64U;
constexpr std::size_t kKgslMaximumMemoryObjects = 4096U;

constexpr unsigned long kIoctlDrawContextCreate =
    static_cast<unsigned long>(_IOWR(0x09, 0x13, KgslDrawContextCreate));
constexpr unsigned long kIoctlDrawContextDestroy =
    static_cast<unsigned long>(_IOW(0x09, 0x14, KgslDrawContextDestroy));
constexpr unsigned long kIoctlWaitTimestampContext =
    static_cast<unsigned long>(
        _IOW(0x09, 0x07, KgslDeviceWaitTimestampContext));
constexpr unsigned long kIoctlGpuCommand =
    static_cast<unsigned long>(_IOWR(0x09, 0x4A, KgslGpuCommand));

KgslContextResult system_error(const int error) noexcept {
    return {KgslContextStatus::system_error, error};
}

#endif

} // namespace

bool valid_kgsl_command_range(
    const std::size_t allocation_size,
    const std::size_t offset_bytes,
    const std::size_t size_bytes) noexcept {
    return size_bytes != 0U && (offset_bytes & 3U) == 0U &&
           (size_bytes & 3U) == 0U &&
           offset_bytes <= allocation_size &&
           size_bytes <= allocation_size - offset_bytes;
}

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
    owner_token_ = std::exchange(other.owner_token_, 0U);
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
    owner_token_ = device.owner_token_;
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
    return descriptor_ >= 0 && owner_token_ != 0U;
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


KgslSubmissionResult KgslContext::submit(
    const std::span<const KgslIndirectBuffer> command_buffers,
    const std::span<const KgslBuffer* const> memory_objects) {
    if (!valid()) {
        return {KgslSubmissionStatus::context_not_created, 0, 0U};
    }
    if (command_buffers.empty() ||
        command_buffers.size() > kKgslMaximumCommandBuffers ||
        memory_objects.size() > kKgslMaximumMemoryObjects) {
        return {KgslSubmissionStatus::invalid_argument, 0, 0U};
    }

#if defined(__ANDROID__)
    std::vector<KgslCommandObject> command_list;
    std::vector<KgslCommandObject> object_list;
    command_list.reserve(command_buffers.size());
    object_list.reserve(memory_objects.size());
    std::unordered_set<std::uint32_t> object_ids;
    object_ids.reserve(memory_objects.size());

    for (const KgslIndirectBuffer& indirect : command_buffers) {
        const KgslBuffer* const buffer = indirect.buffer;
        if (buffer == nullptr || !buffer->valid() ||
            buffer->owner_token_ != owner_token_ ||
            !valid_kgsl_command_range(
                buffer->size(), indirect.offset_bytes, indirect.size_bytes)) {
            return {
                buffer != nullptr && buffer->owner_token_ != owner_token_
                    ? KgslSubmissionStatus::wrong_device
                    : KgslSubmissionStatus::invalid_argument,
                0,
                0U};
        }

        command_list.push_back({
            static_cast<std::uint64_t>(indirect.offset_bytes),
            buffer->gpu_address(),
            static_cast<std::uint64_t>(indirect.size_bytes),
            kKgslCmdlistIb,
            buffer->id()});
    }

    for (const KgslBuffer* const buffer : memory_objects) {
        if (buffer == nullptr || !buffer->valid() ||
            buffer->owner_token_ != owner_token_) {
            return {
                buffer != nullptr && buffer->owner_token_ != owner_token_
                    ? KgslSubmissionStatus::wrong_device
                    : KgslSubmissionStatus::invalid_argument,
                0,
                0U};
        }
        if (!object_ids.insert(buffer->id()).second) {
            return {KgslSubmissionStatus::invalid_argument, 0, 0U};
        }

        object_list.push_back({
            0U,
            buffer->gpu_address(),
            static_cast<std::uint64_t>(buffer->size()),
            kKgslObjlistMemobj,
            buffer->id()});
    }

    const auto user_pointer = [](const void* pointer) noexcept {
        return static_cast<std::uint64_t>(
            reinterpret_cast<std::uintptr_t>(pointer));
    };

    KgslGpuCommand request{};
    request.flags = 0U;
    request.cmdlist = user_pointer(command_list.data());
    request.cmdsize = static_cast<std::uint32_t>(sizeof(KgslCommandObject));
    request.numcmds = static_cast<std::uint32_t>(command_list.size());
    request.objlist = object_list.empty()
        ? 0U : user_pointer(object_list.data());
    request.objsize = static_cast<std::uint32_t>(sizeof(KgslCommandObject));
    request.numobjs = static_cast<std::uint32_t>(object_list.size());
    request.synclist = 0U;
    request.syncsize = 0U;
    request.numsyncs = 0U;
    request.context_id = id_;
    request.timestamp = 0U;

    if (::ioctl(descriptor_, kIoctlGpuCommand, &request) < 0) {
        const int error = errno;
        if (error == ENOTTY || error == ENOSYS || error == EOPNOTSUPP) {
            return {KgslSubmissionStatus::unsupported_ioctl, error, 0U};
        }
        return {KgslSubmissionStatus::system_error, error, 0U};
    }
    return {KgslSubmissionStatus::success, 0, request.timestamp};
#else
    (void)command_buffers;
    (void)memory_objects;
    return {KgslSubmissionStatus::unsupported_platform, 0, 0U};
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
    owner_token_ = 0U;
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
    owner_token_ = 0U;
    id_ = 0U;
    flags_ = 0U;
}

} // namespace rift::platform
