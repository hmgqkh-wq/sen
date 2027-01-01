#include "rift/platform/kgsl_memory.hpp"

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <limits>
#include <memory>
#include <new>
#include <string>
#include <utility>

#if defined(__ANDROID__)
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace rift::platform {
namespace {

#if defined(__ANDROID__)

struct KgslGpuMemAllocId final {
    std::uint32_t id;
    std::uint32_t flags;
    std::size_t size;
    std::size_t mmapsize;
    unsigned long gpuaddr;
    unsigned long reserved[2];
};

struct KgslGpuMemFreeId final {
    std::uint32_t id;
    std::uint32_t reserved;
};

struct KgslGpuMemGetInfo final {
    unsigned long gpuaddr;
    std::uint32_t id;
    std::uint32_t flags;
    std::size_t size;
    std::size_t mmapsize;
    unsigned long useraddr;
    unsigned long reserved[4];
};

struct KgslGpuMemSyncCache final {
    unsigned long gpuaddr;
    std::uint32_t id;
    std::uint32_t op;
    std::size_t offset;
    std::size_t length;
};

static_assert(sizeof(void*) == 8U);
static_assert(sizeof(std::size_t) == 8U);
static_assert(sizeof(unsigned long) == 8U);
static_assert(sizeof(KgslGpuMemAllocId) == 48U);
static_assert(offsetof(KgslGpuMemAllocId, size) == 8U);
static_assert(offsetof(KgslGpuMemAllocId, gpuaddr) == 24U);
static_assert(sizeof(KgslGpuMemFreeId) == 8U);
static_assert(sizeof(KgslGpuMemGetInfo) == 72U);
static_assert(offsetof(KgslGpuMemGetInfo, size) == 16U);
static_assert(offsetof(KgslGpuMemGetInfo, useraddr) == 32U);
static_assert(offsetof(KgslGpuMemGetInfo, reserved) == 40U);
static_assert(sizeof(KgslGpuMemSyncCache) == 32U);
static_assert(offsetof(KgslGpuMemSyncCache, offset) == 16U);

constexpr std::uint32_t kKgslMemoryUseCpuMap = 0x10000000U;
constexpr std::uint32_t kKgslCacheClean = 1U << 0U;
constexpr std::uint32_t kKgslCacheInvalidate = 1U << 1U;
constexpr std::uint32_t kKgslCacheRange = 1U << 31U;

constexpr unsigned long kIoctlGpuMemAllocId =
    static_cast<unsigned long>(_IOWR(0x09, 0x34, KgslGpuMemAllocId));
constexpr unsigned long kIoctlGpuMemFreeId =
    static_cast<unsigned long>(_IOWR(0x09, 0x35, KgslGpuMemFreeId));
constexpr unsigned long kIoctlGpuMemGetInfo =
    static_cast<unsigned long>(_IOWR(0x09, 0x36, KgslGpuMemGetInfo));
constexpr unsigned long kIoctlGpuMemSyncCache =
    static_cast<unsigned long>(_IOW(0x09, 0x37, KgslGpuMemSyncCache));

std::uint64_t next_owner_token() noexcept {
    static std::atomic<std::uint64_t> next{1U};
    std::uint64_t token = next.fetch_add(1U, std::memory_order_relaxed);
    if (token == 0U) {
        token = next.fetch_add(1U, std::memory_order_relaxed);
    }
    return token;
}

void free_allocation(const int descriptor, const std::uint32_t id) noexcept {
    if (descriptor < 0 || id == 0U) {
        return;
    }
    KgslGpuMemFreeId request{id, 0U};
    (void)::ioctl(descriptor, kIoctlGpuMemFreeId, &request);
}

KgslMemoryResult make_system_error(
    const KgslMemoryStatus status,
    const int error) noexcept {
    return {status, error};
}

#endif

} // namespace

struct KgslBufferLifetime final {
    int descriptor{-1};
    std::uint32_t id{0U};
    void* mapping{nullptr};
    std::size_t mapping_size{0U};

    ~KgslBufferLifetime() noexcept {
#if defined(__ANDROID__)
        if (mapping != nullptr && mapping_size != 0U) {
            (void)::munmap(mapping, mapping_size);
        }
        if (descriptor >= 0 && id != 0U) {
            free_allocation(descriptor, id);
        }
        if (descriptor >= 0) {
            (void)::close(descriptor);
        }
#endif
    }
};

bool valid_kgsl_memory_range(
    const std::size_t allocation_size,
    const std::size_t offset,
    const std::size_t length) noexcept {
    return length != 0U && offset <= allocation_size &&
           length <= allocation_size - offset;
}

KgslBuffer::~KgslBuffer() {
    reset();
}

KgslBuffer::KgslBuffer(KgslBuffer&& other) noexcept {
    *this = std::move(other);
}

KgslBuffer& KgslBuffer::operator=(KgslBuffer&& other) noexcept {
    if (this == &other) {
        return *this;
    }
    reset();
    lifetime_ = std::move(other.lifetime_);
    descriptor_ = std::exchange(other.descriptor_, -1);
    owner_token_ = std::exchange(other.owner_token_, 0U);
    id_ = std::exchange(other.id_, 0U);
    gpu_address_ = std::exchange(other.gpu_address_, 0U);
    size_ = std::exchange(other.size_, 0U);
    mapping_size_ = std::exchange(other.mapping_size_, 0U);
    mapping_ = std::exchange(other.mapping_, nullptr);
    return *this;
}

bool KgslBuffer::valid() const noexcept {
    return lifetime_ != nullptr && descriptor_ >= 0 &&
           owner_token_ != 0U && id_ != 0U &&
           gpu_address_ != 0U && size_ != 0U;
}

std::uint32_t KgslBuffer::id() const noexcept {
    return id_;
}

std::uint64_t KgslBuffer::gpu_address() const noexcept {
    return gpu_address_;
}

std::size_t KgslBuffer::size() const noexcept {
    return size_;
}

std::size_t KgslBuffer::mapping_size() const noexcept {
    return mapping_size_;
}

bool KgslBuffer::is_cpu_mapped() const noexcept {
    return mapping_ != nullptr;
}

std::span<std::byte> KgslBuffer::mapped_bytes() noexcept {
    if (mapping_ == nullptr || size_ == 0U) {
        return {};
    }
    return {static_cast<std::byte*>(mapping_), size_};
}

std::span<const std::byte> KgslBuffer::mapped_bytes() const noexcept {
    if (mapping_ == nullptr || size_ == 0U) {
        return {};
    }
    return {static_cast<const std::byte*>(mapping_), size_};
}

KgslMemoryResult KgslBuffer::sync_to_gpu(
    const std::size_t offset,
    const std::size_t length) const noexcept {
    if (!valid() || !valid_kgsl_memory_range(size_, offset, length)) {
        return {KgslMemoryStatus::invalid_argument, 0};
    }
#if defined(__ANDROID__)
    std::atomic_thread_fence(std::memory_order_release);
    KgslGpuMemSyncCache request{
        static_cast<unsigned long>(gpu_address_),
        id_,
        kKgslCacheClean | kKgslCacheRange,
        offset,
        length};
    if (::ioctl(descriptor_, kIoctlGpuMemSyncCache, &request) < 0) {
        const int error = errno;
        return make_system_error(KgslMemoryStatus::cache_sync_error, error);
    }
    return {KgslMemoryStatus::success, 0};
#else
    return {KgslMemoryStatus::unsupported_platform, 0};
#endif
}

KgslMemoryResult KgslBuffer::sync_from_gpu(
    const std::size_t offset,
    const std::size_t length) const noexcept {
    if (!valid() || !valid_kgsl_memory_range(size_, offset, length)) {
        return {KgslMemoryStatus::invalid_argument, 0};
    }
#if defined(__ANDROID__)
    std::atomic_thread_fence(std::memory_order_acquire);
    KgslGpuMemSyncCache request{
        static_cast<unsigned long>(gpu_address_),
        id_,
        kKgslCacheInvalidate | kKgslCacheRange,
        offset,
        length};
    if (::ioctl(descriptor_, kIoctlGpuMemSyncCache, &request) < 0) {
        const int error = errno;
        return make_system_error(KgslMemoryStatus::cache_sync_error, error);
    }
    std::atomic_thread_fence(std::memory_order_acquire);
    return {KgslMemoryStatus::success, 0};
#else
    return {KgslMemoryStatus::unsupported_platform, 0};
#endif
}

void KgslBuffer::reset() noexcept {
    if (lifetime_ != nullptr) {
        lifetime_.reset();
    } else {
#if defined(__ANDROID__)
        // Failure-path cleanup before a shared lifetime lease is installed.
        if (mapping_ != nullptr && mapping_size_ != 0U) {
            (void)::munmap(mapping_, mapping_size_);
        }
        if (descriptor_ >= 0 && id_ != 0U) {
            free_allocation(descriptor_, id_);
        }
        if (descriptor_ >= 0) {
            (void)::close(descriptor_);
        }
#endif
    }
    descriptor_ = -1;
    owner_token_ = 0U;
    id_ = 0U;
    gpu_address_ = 0U;
    size_ = 0U;
    mapping_size_ = 0U;
    mapping_ = nullptr;
}

KgslDevice::~KgslDevice() {
    reset();
}

KgslDevice::KgslDevice(KgslDevice&& other) noexcept {
    *this = std::move(other);
}

KgslDevice& KgslDevice::operator=(KgslDevice&& other) noexcept {
    if (this == &other) {
        return *this;
    }
    reset();
    descriptor_ = std::exchange(other.descriptor_, -1);
    owner_token_ = std::exchange(other.owner_token_, 0U);
    return *this;
}

KgslMemoryResult KgslDevice::open(const std::string_view path) {
    if (path.empty()) {
        return {KgslMemoryStatus::invalid_argument, 0};
    }
#if defined(__ANDROID__)
    const std::string owned_path(path);
    const int opened = ::open(
        owned_path.c_str(), O_RDWR | O_CLOEXEC);
    if (opened < 0) {
        const int error = errno;
        return {KgslMemoryStatus::system_error, error};
    }
    reset();
    descriptor_ = opened;
    owner_token_ = next_owner_token();
    return {KgslMemoryStatus::success, 0};
#else
    (void)path;
    return {KgslMemoryStatus::unsupported_platform, 0};
#endif
}

bool KgslDevice::is_open() const noexcept {
    return descriptor_ >= 0 && owner_token_ != 0U;
}

KgslMemoryResult KgslDevice::allocate_buffer(
    const std::size_t requested_size,
    KgslBuffer& output,
    const bool cpu_map,
    const KgslMemoryUsage usage) noexcept {
    if (requested_size == 0U || output.valid()) {
        return {KgslMemoryStatus::invalid_argument, 0};
    }
#if defined(__ANDROID__)
    if (!is_open()) {
        return {KgslMemoryStatus::device_not_open, 0};
    }

    KgslGpuMemAllocId allocation{};
    allocation.flags = cpu_map ? kKgslMemoryUseCpuMap : 0U;
    if (usage == KgslMemoryUsage::command) {
        allocation.flags |= (16U << 8U); // KGSL_MEMTYPE_COMMAND usage hint.
    }
    allocation.size = requested_size;
    if (::ioctl(descriptor_, kIoctlGpuMemAllocId, &allocation) < 0) {
        const int error = errno;
        return {KgslMemoryStatus::system_error, error};
    }

    if (allocation.id == 0U || allocation.size < requested_size ||
        allocation.mmapsize < allocation.size || allocation.mmapsize == 0U) {
        free_allocation(descriptor_, allocation.id);
        return {KgslMemoryStatus::system_error, EPROTO};
    }

    const int owned_descriptor = ::dup(descriptor_);
    if (owned_descriptor < 0) {
        const int error = errno;
        free_allocation(descriptor_, allocation.id);
        return {KgslMemoryStatus::system_error, error};
    }

    KgslBuffer candidate;
    candidate.descriptor_ = owned_descriptor;
    candidate.owner_token_ = owner_token_;
    candidate.id_ = allocation.id;
    candidate.size_ = allocation.size;
    candidate.mapping_size_ = allocation.mmapsize;
    candidate.gpu_address_ = static_cast<std::uint64_t>(allocation.gpuaddr);

    const bool kernel_granted_cpu_map =
        cpu_map && (allocation.flags & kKgslMemoryUseCpuMap) != 0U;
    if (kernel_granted_cpu_map) {
        const long raw_page_size = ::sysconf(_SC_PAGESIZE);
        if (raw_page_size <= 0L) {
            const int error = errno == 0 ? EINVAL : errno;
            candidate.reset();
            return {KgslMemoryStatus::mapping_error, error};
        }
        const auto page_size = static_cast<std::uint64_t>(raw_page_size);
        if (page_size == 0U ||
            allocation.id >
                static_cast<std::uint64_t>(
                    std::numeric_limits<off_t>::max()) / page_size ||
            allocation.mmapsize % static_cast<std::size_t>(page_size) != 0U) {
            candidate.reset();
            return {KgslMemoryStatus::invalid_argument, EOVERFLOW};
        }

        const auto page_offset =
            static_cast<std::uint64_t>(allocation.id) * page_size;
        const off_t map_offset = static_cast<off_t>(page_offset);
        void* const mapped = ::mmap(
            nullptr,
            allocation.mmapsize,
            PROT_READ | PROT_WRITE,
            MAP_SHARED,
            candidate.descriptor_,
            map_offset);
        if (mapped == MAP_FAILED) {
            const int error = errno;
            candidate.reset();
            return {KgslMemoryStatus::mapping_error, error};
        }
        candidate.mapping_ = mapped;
    }

    // GPUMEM_GET_INFO is authoritative for the post-mmap GPU address and the
    // userspace mapping. Some older kernels do not expose this query, so only
    // unsupported-ioctl errors use the documented same-VA mapping fallback.
    KgslGpuMemGetInfo info{};
    info.id = allocation.id;
    if (::ioctl(candidate.descriptor_, kIoctlGpuMemGetInfo, &info) == 0) {
        if (info.id != allocation.id || info.gpuaddr == 0UL ||
            info.size < requested_size || info.mmapsize < info.size) {
            candidate.reset();
            return {KgslMemoryStatus::system_error, EPROTO};
        }

        if (candidate.mapping_ != nullptr && info.useraddr != 0UL &&
            info.useraddr != reinterpret_cast<unsigned long>(candidate.mapping_)) {
            candidate.reset();
            return {KgslMemoryStatus::mapping_error, EPROTO};
        }

        if (candidate.mapping_ != nullptr &&
            info.mmapsize != allocation.mmapsize) {
            candidate.reset();
            return {KgslMemoryStatus::mapping_error, EPROTO};
        }

        candidate.gpu_address_ = static_cast<std::uint64_t>(info.gpuaddr);
        candidate.size_ = info.size;
        if (candidate.mapping_ == nullptr) {
            candidate.mapping_size_ = info.mmapsize;
        }
    } else {
        const int error = errno;
        if (error != ENOTTY && error != ENOSYS && error != EOPNOTSUPP) {
            candidate.reset();
            return {KgslMemoryStatus::system_error, error};
        }

        if (candidate.gpu_address_ == 0U && candidate.mapping_ != nullptr) {
            candidate.gpu_address_ = static_cast<std::uint64_t>(
                reinterpret_cast<std::uintptr_t>(candidate.mapping_));
        }
    }

    if (candidate.gpu_address_ == 0U) {
        candidate.reset();
        return {KgslMemoryStatus::system_error, EPROTO};
    }

    try {
        auto lifetime = std::make_shared<KgslBufferLifetime>();
        lifetime->descriptor = candidate.descriptor_;
        lifetime->id = candidate.id_;
        lifetime->mapping = candidate.mapping_;
        lifetime->mapping_size = candidate.mapping_size_;
        candidate.lifetime_ = std::move(lifetime);
    } catch (const std::bad_alloc&) {
        candidate.reset();
        return {KgslMemoryStatus::system_error, ENOMEM};
    }

    output = std::move(candidate);
    return {KgslMemoryStatus::success, 0};
#else
    (void)cpu_map;
    (void)usage;
    return {KgslMemoryStatus::unsupported_platform, 0};
#endif
}

void KgslDevice::reset() noexcept {
#if defined(__ANDROID__)
    if (descriptor_ >= 0) {
        (void)::close(descriptor_);
    }
#endif
    descriptor_ = -1;
    owner_token_ = 0U;
}

} // namespace rift::platform
