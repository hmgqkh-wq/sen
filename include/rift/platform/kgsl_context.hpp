#pragma once

#include <cstdint>

namespace rift::platform {

class KgslDevice;

enum class KgslContextStatus : std::uint8_t {
    success,
    unsupported_platform,
    device_not_open,
    invalid_argument,
    system_error,
    timeout,
    not_created
};

struct KgslContextResult final {
    KgslContextStatus status{KgslContextStatus::unsupported_platform};
    int system_error{0};

    [[nodiscard]] explicit operator bool() const noexcept {
        return status == KgslContextStatus::success;
    }
};

struct KgslContextOptions final {
    bool vulkan_context{true};
    bool preamble{true};
    bool no_gmem_allocation{true};
};

// Returns only the known KGSL context flags used by the validated probe.
// No arbitrary raw flags are accepted from callers.
[[nodiscard]] std::uint32_t kgsl_context_flags(
    const KgslContextOptions& options) noexcept;

class KgslContext final {
public:
    KgslContext() noexcept = default;
    ~KgslContext();

    KgslContext(const KgslContext&) = delete;
    KgslContext& operator=(const KgslContext&) = delete;
    KgslContext(KgslContext&& other) noexcept;
    KgslContext& operator=(KgslContext&& other) noexcept;

    [[nodiscard]] KgslContextResult create(
        KgslDevice& device,
        const KgslContextOptions& options = {}) noexcept;

    [[nodiscard]] bool valid() const noexcept;
    [[nodiscard]] std::uint32_t id() const noexcept;
    [[nodiscard]] std::uint32_t flags() const noexcept;

    // Waits for a timestamp already returned by the same KGSL context.
    // The timeout is bounded to avoid accidental unbounded blocking.
    [[nodiscard]] KgslContextResult wait_timestamp(
        std::uint32_t timestamp,
        std::uint32_t timeout_ms) noexcept;

    // Explicit destruction reports ioctl errors and keeps ownership on error.
    [[nodiscard]] KgslContextResult destroy() noexcept;

private:
    void release_noexcept() noexcept;

    int descriptor_{-1};
    std::uint32_t id_{0U};
    std::uint32_t flags_{0U};
};

} // namespace rift::platform
