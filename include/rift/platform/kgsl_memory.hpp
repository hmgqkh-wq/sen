#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

namespace rift::platform {

enum class KgslMemoryUsage : std::uint8_t {
    generic,
    command
};

enum class KgslMemoryStatus : std::uint8_t {
    success,
    unsupported_platform,
    device_not_open,
    invalid_argument,
    system_error,
    mapping_error,
    cache_sync_error
};

struct KgslMemoryResult final {
    KgslMemoryStatus status{KgslMemoryStatus::unsupported_platform};
    int system_error{0};

    [[nodiscard]] explicit operator bool() const noexcept {
        return status == KgslMemoryStatus::success;
    }
};

[[nodiscard]] bool valid_kgsl_memory_range(
    std::size_t allocation_size,
    std::size_t offset,
    std::size_t length) noexcept;

// Owns one KGSL allocation. A mapped allocation exposes its CPU address and
// GPU virtual address separately. The caller must not destroy or reuse the
// object until every submitted GPU reference to it has retired.
class KgslBuffer final {
public:
    KgslBuffer() noexcept = default;
    ~KgslBuffer();

    KgslBuffer(const KgslBuffer&) = delete;
    KgslBuffer& operator=(const KgslBuffer&) = delete;
    KgslBuffer(KgslBuffer&& other) noexcept;
    KgslBuffer& operator=(KgslBuffer&& other) noexcept;

    [[nodiscard]] bool valid() const noexcept;
    [[nodiscard]] std::uint32_t id() const noexcept;
    [[nodiscard]] std::uint64_t gpu_address() const noexcept;
    [[nodiscard]] std::size_t size() const noexcept;
    [[nodiscard]] std::size_t mapping_size() const noexcept;
    [[nodiscard]] bool is_cpu_mapped() const noexcept;
    [[nodiscard]] std::span<std::byte> mapped_bytes() noexcept;
    [[nodiscard]] std::span<const std::byte> mapped_bytes() const noexcept;

    // Flushes CPU writes before GPU access. It does not submit or wait for work.
    [[nodiscard]] KgslMemoryResult sync_to_gpu(
        std::size_t offset,
        std::size_t length) const noexcept;

    // Invalidates CPU cache lines after the caller has waited for GPU completion.
    [[nodiscard]] KgslMemoryResult sync_from_gpu(
        std::size_t offset,
        std::size_t length) const noexcept;

    void reset() noexcept;

private:
    friend class KgslDevice;
    friend class KgslContext;

    std::shared_ptr<void> lifetime_;
    int descriptor_{-1};
    std::uint64_t owner_token_{0U};
    std::uint32_t id_{0U};
    std::uint64_t gpu_address_{0U};
    std::size_t size_{0U};
    std::size_t mapping_size_{0U};
    void* mapping_{nullptr};
};

class KgslContext;

class KgslDevice final {
public:
    KgslDevice() noexcept = default;
    ~KgslDevice();

    KgslDevice(const KgslDevice&) = delete;
    KgslDevice& operator=(const KgslDevice&) = delete;
    KgslDevice(KgslDevice&& other) noexcept;
    KgslDevice& operator=(KgslDevice&& other) noexcept;

    [[nodiscard]] KgslMemoryResult open(
        std::string_view path = "/dev/kgsl-3d0");
    [[nodiscard]] bool is_open() const noexcept;

    // Allocates a GPU-visible object and duplicates the device descriptor so
    // the returned buffer owns its lifetime independently of KgslDevice.
    // CPU mapping is requested by default, but the kernel may decline the
    // same-VA mapping mode; the resulting GPU address is still reported.
    [[nodiscard]] KgslMemoryResult allocate_buffer(
        std::size_t requested_size,
        KgslBuffer& output,
        bool cpu_map = true,
        KgslMemoryUsage usage = KgslMemoryUsage::generic) noexcept;

    void reset() noexcept;

private:
    friend class KgslContext;
    int descriptor_{-1};
    std::uint64_t owner_token_{0U};
};

} // namespace rift::platform
