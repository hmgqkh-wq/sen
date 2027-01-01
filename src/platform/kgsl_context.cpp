#include "rift/platform/kgsl_context.hpp"

#include "rift/platform/kgsl_memory.hpp"

#include <cerrno>
#include <cstdint>
#include <limits>
#include <memory>
#include <new>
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
constexpr std::size_t kKgslMaximumCommandBuffers = 64U;
constexpr std::size_t kKgslMaximumMemoryObjects = 2000U;
constexpr std::size_t kKgslMaximumCommandDescriptors = 2000U;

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

struct KgslIbDesc final {
    std::uint64_t gpuaddr;
    std::uint64_t reserved;
    std::size_t sizedwords;
    std::uint32_t ctrl;
};

struct KgslSubmitCommands final {
    std::uint32_t context_id;
    std::uint32_t flags;
    std::uint64_t cmdlist;
    std::uint32_t numcmds;
    std::uint64_t synclist;
    std::uint32_t numsyncs;
    std::uint32_t timestamp;
    std::uint32_t reserved[4];
};

struct KgslGpuMemSyncCacheBulk final {
    std::uint64_t id_list;
    std::uint32_t count;
    std::uint32_t op;
    std::uint32_t reserved[2];
};

static_assert(sizeof(KgslDrawContextCreate) == 8U);
static_assert(sizeof(KgslDrawContextDestroy) == 4U);
static_assert(sizeof(KgslDeviceWaitTimestampContext) == 12U);
static_assert(sizeof(KgslCommandObject) == 32U);
static_assert(offsetof(KgslCommandObject, id) == 28U);
static_assert(sizeof(KgslGpuCommand) == 64U);
static_assert(offsetof(KgslGpuCommand, timestamp) == 60U);
static_assert(sizeof(KgslIbDesc) == 32U);
static_assert(offsetof(KgslIbDesc, sizedwords) == 16U);
static_assert(offsetof(KgslIbDesc, ctrl) == 24U);
static_assert(sizeof(KgslSubmitCommands) == 56U);
static_assert(offsetof(KgslSubmitCommands, cmdlist) == 8U);
static_assert(offsetof(KgslSubmitCommands, synclist) == 24U);
static_assert(offsetof(KgslSubmitCommands, timestamp) == 36U);
static_assert(sizeof(KgslGpuMemSyncCacheBulk) == 24U);
static_assert(offsetof(KgslGpuMemSyncCacheBulk, count) == 8U);
static_assert(offsetof(KgslGpuMemSyncCacheBulk, reserved) == 16U);
static_assert(sizeof(void*) == 8U);

constexpr std::uint32_t kKgslMaximumWaitMs = 120000U;
constexpr std::uint32_t kKgslDestructorWaitMs = 3000U;
constexpr std::uint32_t kKgslCmdlistIb = 0x00000001U;
constexpr std::uint32_t kKgslObjlistMemobj = 0x00000008U;
constexpr std::uint32_t kKgslCmdbatchMemlist = 0x00000001U;
constexpr std::uint32_t kKgslIbdescMemlist = 0x00000001U;
constexpr unsigned long kIoctlDrawContextCreate =
    static_cast<unsigned long>(_IOWR(0x09, 0x13, KgslDrawContextCreate));
constexpr unsigned long kIoctlDrawContextDestroy =
    static_cast<unsigned long>(_IOW(0x09, 0x14, KgslDrawContextDestroy));
constexpr unsigned long kIoctlWaitTimestampContext =
    static_cast<unsigned long>(
        _IOW(0x09, 0x07, KgslDeviceWaitTimestampContext));
constexpr unsigned long kIoctlSubmitCommands =
    static_cast<unsigned long>(_IOWR(0x09, 0x3D, KgslSubmitCommands));
constexpr unsigned long kIoctlGpuMemSyncCacheBulk =
    static_cast<unsigned long>(_IOWR(0x09, 0x3C, KgslGpuMemSyncCacheBulk));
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

bool valid_kgsl_submission_counts(
    const std::size_t command_buffer_count,
    const std::size_t memory_object_count) noexcept {
    if (command_buffer_count == 0U ||
        command_buffer_count > kKgslMaximumCommandBuffers ||
        memory_object_count > kKgslMaximumMemoryObjects ||
        command_buffer_count > kKgslMaximumCommandDescriptors) {
        return false;
    }

    // OnePlus KGSL_MAX_NUMIBS is 2000. In KGSL_SUBMIT_COMMANDS, both
    // executable IB descriptors and KGSL_IBDESC_MEMLIST entries are
    // traversed through the single cmdlist/numcmds pair.
    return memory_object_count <=
        kKgslMaximumCommandDescriptors - command_buffer_count;
}

bool kgsl_timestamp_has_reached(
    const std::uint32_t completed_timestamp,
    const std::uint32_t target_timestamp) noexcept {
    // KGSL timestamps are 32-bit sequence numbers. This modular comparison
    // remains valid while fewer than 2^31 submissions are outstanding.
    return static_cast<std::uint32_t>(
        completed_timestamp - target_timestamp) < 0x80000000U;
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
    pending_submissions_ = std::move(other.pending_submissions_);
    quarantine_reserve_ = std::move(other.quarantine_reserve_);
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

    // Reserve emergency ownership before creating the kernel context. A
    // successful context can then quarantine in-flight resources during
    // destruction without allocating while memory is exhausted.
    std::unique_ptr<QuarantinedContext> quarantine_reserve;
    try {
        quarantine_reserve = std::make_unique<QuarantinedContext>();
    } catch (const std::bad_alloc&) {
        return system_error(ENOMEM);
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
    quarantine_reserve_ = std::move(quarantine_reserve);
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
    auto pending = pending_submissions_.begin();
    while (pending != pending_submissions_.end()) {
        if (kgsl_timestamp_has_reached(timestamp, pending->timestamp)) {
            pending = pending_submissions_.erase(pending);
        } else {
            ++pending;
        }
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
    const std::span<const KgslBuffer* const> memory_objects) try {
    if (!valid()) {
        return {KgslSubmissionStatus::context_not_created, 0, 0U};
    }
    if (!valid_kgsl_submission_counts(
            command_buffers.size(), memory_objects.size())) {
        return {KgslSubmissionStatus::invalid_argument, 0, 0U};
    }

#if defined(__ANDROID__)
    // Apply bounded backpressure before retaining another batch. Waiting for
    // the oldest timestamp also retires all earlier work on this context.
    if (pending_submissions_.size() >= kMaximumPendingSubmissions) {
        const KgslContextResult retired = wait_timestamp(
            pending_submissions_.front().timestamp, kKgslMaximumWaitMs);
        if (!retired) {
            return {
                retired.status == KgslContextStatus::timeout
                    ? KgslSubmissionStatus::timeout
                    : KgslSubmissionStatus::system_error,
                retired.system_error,
                0U};
        }
    }
    const auto user_pointer = [](const void* pointer) noexcept {
        return static_cast<std::uint64_t>(
            reinterpret_cast<std::uintptr_t>(pointer));
    };

    std::vector<KgslIbDesc> ib_list;
    ib_list.reserve(command_buffers.size() + memory_objects.size());

    std::vector<std::shared_ptr<void>> retained_resources;
    std::vector<const KgslBuffer*> retained_buffers;
    std::vector<std::uint32_t> cache_sync_ids;
    retained_resources.reserve(command_buffers.size() + memory_objects.size());
    retained_buffers.reserve(command_buffers.size() + memory_objects.size());
    cache_sync_ids.reserve(command_buffers.size() + memory_objects.size());
    std::unordered_set<std::uint32_t> retained_ids;
    retained_ids.reserve(command_buffers.size() + memory_objects.size());

    const auto retain_buffer = [&retained_resources, &retained_buffers,
                                &cache_sync_ids, &retained_ids](
        const KgslBuffer& buffer) {
        if (buffer.lifetime_ == nullptr) {
            return false;
        }
        if (retained_ids.insert(buffer.id()).second) {
            retained_resources.push_back(buffer.lifetime_);
            retained_buffers.push_back(&buffer);
            cache_sync_ids.push_back(buffer.id());
        }
        return true;
    };

    for (const KgslIndirectBuffer& indirect : command_buffers) {
        const KgslBuffer* const buffer = indirect.buffer;
        if (buffer == nullptr || !buffer->valid()) {
            return {KgslSubmissionStatus::invalid_argument, 0, 0U};
        }
        if (buffer->owner_token_ != owner_token_) {
            return {KgslSubmissionStatus::wrong_device, 0, 0U};
        }
        if (!valid_kgsl_command_range(
                buffer->size(), indirect.offset_bytes, indirect.size_bytes) ||
            !retain_buffer(*buffer)) {
            return {KgslSubmissionStatus::invalid_argument, 0, 0U};
        }

        const std::uint64_t base_address = buffer->gpu_address();
        const std::uint64_t byte_offset =
            static_cast<std::uint64_t>(indirect.offset_bytes);
        if (byte_offset >
            std::numeric_limits<std::uint64_t>::max() - base_address) {
            return {KgslSubmissionStatus::invalid_argument, 0, 0U};
        }

        ib_list.push_back({
            base_address + byte_offset,
            0U,
            indirect.size_bytes / sizeof(std::uint32_t),
            0U});
    }

    std::unordered_set<std::uint32_t> object_ids;
    object_ids.reserve(memory_objects.size());
    for (const KgslBuffer* const buffer : memory_objects) {
        if (buffer == nullptr || !buffer->valid()) {
            return {KgslSubmissionStatus::invalid_argument, 0, 0U};
        }
        if (buffer->owner_token_ != owner_token_) {
            return {KgslSubmissionStatus::wrong_device, 0, 0U};
        }
        if (!valid_kgsl_memory_range(buffer->size(), 0U, buffer->size()) ||
            (buffer->size() & 3U) != 0U ||
            !object_ids.insert(buffer->id()).second ||
            !retain_buffer(*buffer)) {
            return {KgslSubmissionStatus::invalid_argument, 0, 0U};
        }

        ib_list.push_back({
            buffer->gpu_address(),
            0U,
            buffer->size() / sizeof(std::uint32_t),
            kKgslIbdescMemlist});
    }

    // Preferred modern interface. KGSL_CMDBATCH_MEMLIST tells the kernel
    // that ibdesc entries carrying KGSL_IBDESC_MEMLIST are resource objects,
    // not executable indirect buffers.
    // Publish all CPU-written command/resource buffers before submitting
    // the batch. Prefer the kernel's bulk cache sync; older kernels fall back
    // to one range sync per unique allocation ID.
    if (!cache_sync_ids.empty()) {
        KgslGpuMemSyncCacheBulk bulk_sync{};
        bulk_sync.id_list = user_pointer(cache_sync_ids.data());
        bulk_sync.count = static_cast<std::uint32_t>(cache_sync_ids.size());
        bulk_sync.op = 1U; // KGSL_GPUMEM_CACHE_CLEAN
        if (::ioctl(descriptor_, kIoctlGpuMemSyncCacheBulk, &bulk_sync) < 0) {
            const int bulk_error = errno;
            if (bulk_error != ENOTTY && bulk_error != ENOSYS &&
                bulk_error != EOPNOTSUPP) {
                return {KgslSubmissionStatus::system_error, bulk_error, 0U};
            }
            for (const KgslBuffer* const buffer : retained_buffers) {
                const KgslMemoryResult synced =
                    buffer->sync_to_gpu(0U, buffer->size());
                if (!synced) {
                    return {
                        KgslSubmissionStatus::system_error,
                        synced.system_error == 0 ? EIO : synced.system_error,
                        0U};
                }
            }
        }
    }

    KgslSubmitCommands modern{};
    modern.context_id = id_;
    modern.flags = memory_objects.empty() ? 0U : kKgslCmdbatchMemlist;
    modern.cmdlist = user_pointer(ib_list.data());
    modern.numcmds = static_cast<std::uint32_t>(ib_list.size());
    modern.synclist = 0U;
    modern.numsyncs = 0U;
    modern.timestamp = 0U;

    try {
        pending_submissions_.reserve(pending_submissions_.size() + 1U);
    } catch (const std::bad_alloc&) {
        return {KgslSubmissionStatus::system_error, ENOMEM, 0U};
    }

    const int modern_result =
        ::ioctl(descriptor_, kIoctlSubmitCommands, &modern);
    const int modern_error = modern_result < 0 ? errno : 0;
    if (modern_result == 0 || modern_error == EPROTO) {
        const bool context_faulted = modern_error == EPROTO;
        pending_submissions_.push_back({
            modern.timestamp, std::move(retained_resources)});
        return {
            context_faulted ? KgslSubmissionStatus::context_faulted
                            : KgslSubmissionStatus::success,
            modern_error,
            modern.timestamp,
            KgslSubmissionMechanism::submit_commands};
    }

    if (modern_error != ENOTTY && modern_error != ENOSYS &&
        modern_error != EOPNOTSUPP) {
        return {KgslSubmissionStatus::system_error, modern_error, 0U};
    }

    // Legacy compatibility fallback for kernel branches that expose
    // GPU_COMMAND but not SUBMIT_COMMANDS.
    std::vector<KgslCommandObject> command_list;
    std::vector<KgslCommandObject> object_list;
    command_list.reserve(command_buffers.size());
    object_list.reserve(memory_objects.size());

    for (const KgslIndirectBuffer& indirect : command_buffers) {
        const KgslBuffer* const buffer = indirect.buffer;
        command_list.push_back({
            static_cast<std::uint64_t>(indirect.offset_bytes),
            buffer->gpu_address(),
            static_cast<std::uint64_t>(indirect.size_bytes),
            kKgslCmdlistIb,
            buffer->id()});
    }

    for (const KgslBuffer* const buffer : memory_objects) {
        object_list.push_back({
            0U,
            buffer->gpu_address(),
            static_cast<std::uint64_t>(buffer->size()),
            kKgslObjlistMemobj,
            buffer->id()});
    }

    KgslGpuCommand legacy{};
    legacy.flags = 0U;
    legacy.cmdlist = user_pointer(command_list.data());
    legacy.cmdsize = static_cast<std::uint32_t>(sizeof(KgslCommandObject));
    legacy.numcmds = static_cast<std::uint32_t>(command_list.size());
    legacy.objlist = object_list.empty()
        ? 0U : user_pointer(object_list.data());
    legacy.objsize = static_cast<std::uint32_t>(sizeof(KgslCommandObject));
    legacy.numobjs = static_cast<std::uint32_t>(object_list.size());
    legacy.synclist = 0U;
    legacy.syncsize = 0U;
    legacy.numsyncs = 0U;
    legacy.context_id = id_;
    legacy.timestamp = 0U;

    const int legacy_result = ::ioctl(descriptor_, kIoctlGpuCommand, &legacy);
    const int legacy_error = legacy_result < 0 ? errno : 0;
    if (legacy_result < 0 && legacy_error != EPROTO) {
        if (legacy_error == ENOTTY || legacy_error == ENOSYS ||
            legacy_error == EOPNOTSUPP) {
            return {KgslSubmissionStatus::unsupported_ioctl, legacy_error, 0U};
        }
        return {KgslSubmissionStatus::system_error, legacy_error, 0U};
    }

    const bool context_faulted = legacy_error == EPROTO;
    pending_submissions_.push_back({
        legacy.timestamp, std::move(retained_resources)});
    return {
        context_faulted ? KgslSubmissionStatus::context_faulted
                        : KgslSubmissionStatus::success,
        legacy_error,
        legacy.timestamp,
        KgslSubmissionMechanism::gpu_command_legacy};
#else
    (void)command_buffers;
    (void)memory_objects;
    return {KgslSubmissionStatus::unsupported_platform, 0, 0U};
#endif
} catch (const std::bad_alloc&) {
    return {KgslSubmissionStatus::system_error, ENOMEM, 0U};
}

KgslContextResult KgslContext::destroy() noexcept {
    if (!valid()) {
        return {KgslContextStatus::not_created, 0};
    }
#if defined(__ANDROID__)
    if (!pending_submissions_.empty()) {
        const KgslContextResult waited = wait_timestamp(
            pending_submissions_.back().timestamp, kKgslDestructorWaitMs);
        if (!waited) {
            return waited;
        }
    }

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
    quarantine_reserve_.reset();
    return {KgslContextStatus::success, 0};
}

void KgslContext::release_noexcept() noexcept {
    if (!valid()) {
        return;
    }
#if defined(__ANDROID__)
    bool all_submissions_retired = pending_submissions_.empty();
    if (!pending_submissions_.empty()) {
        const KgslContextResult waited = wait_timestamp(
            pending_submissions_.back().timestamp, kKgslDestructorWaitMs);
        all_submissions_retired = static_cast<bool>(waited);
    }

    if (!all_submissions_retired && !pending_submissions_.empty()) {
        // A destructor cannot report a timeout. Preserve the context itself,
        // its fd, and every referenced allocation; destroying the KGSL context
        // while retirement is unknown could invalidate still-running work.
        if (quarantine_reserve_ != nullptr) {
            // This node was allocated before context creation. Moving the
            // vector transfers its backing storage without allocating here.
            quarantine_reserve_->descriptor = descriptor_;
            quarantine_reserve_->context_id = id_;
            quarantine_reserve_->submissions = std::move(pending_submissions_);

            // Deliberately process-lifetime: the OS reclaims these handles at
            // process exit, after the GPU client's address space is torn down.
            (void)quarantine_reserve_.release();
            descriptor_ = -1;
            owner_token_ = 0U;
            id_ = 0U;
            flags_ = 0U;
            return;
        }

        // Defensive fallback: all contexts created by this class carry a
        // preallocated quarantine node. Preserve ownership if that invariant
        // is ever violated rather than destroying potentially in-flight work.
        struct EmergencyQuarantine final {
            int descriptor{-1};
            std::uint32_t context_id{0U};
            std::vector<PendingSubmission> submissions;
        };
        auto* const emergency = new (std::nothrow) EmergencyQuarantine{
            descriptor_, id_, std::move(pending_submissions_)};
        if (emergency == nullptr) {
            for (PendingSubmission& submission : pending_submissions_) {
                for (std::shared_ptr<void>& resource : submission.resources) {
                    if (resource == nullptr) {
                        continue;
                    }
                    auto* const retained =
                        new (std::nothrow) std::shared_ptr<void>(
                            std::move(resource));
                    (void)retained;
                }
            }
        }
        descriptor_ = -1;
        owner_token_ = 0U;
        id_ = 0U;
        flags_ = 0U;
        return;        return;
    }

    KgslDrawContextDestroy request{id_};
    (void)::ioctl(descriptor_, kIoctlDrawContextDestroy, &request);
    (void)::close(descriptor_);
#endif
    pending_submissions_.clear();
    descriptor_ = -1;
    owner_token_ = 0U;
    id_ = 0U;
    flags_ = 0U;
}

} // namespace rift::platform
