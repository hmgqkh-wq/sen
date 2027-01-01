#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace rift::platform {

class KgslDevice;
class KgslBuffer;

struct KgslIndirectBuffer final {
    const KgslBuffer* buffer{nullptr};
    std::size_t offset_bytes{0U};
    std::size_t size_bytes{0U};
};

enum class KgslSubmissionMechanism : std::uint8_t {
    none,
    submit_commands,
    gpu_command_legacy
};

enum class KgslSubmissionStatus : std::uint8_t {
    success,
    unsupported_platform,
    context_not_created,
    wrong_device,
    invalid_argument,
    unsupported_ioctl,
    timeout,
    system_error,
    context_faulted
};

struct KgslSubmissionResult final {
    KgslSubmissionStatus status{KgslSubmissionStatus::unsupported_platform};
    int system_error{0};
    std::uint32_t timestamp{0U};
    KgslSubmissionMechanism mechanism{KgslSubmissionMechanism::none};

    // The inspected SM8850 KGSL path can return EPROTO after assigning a
    // context timestamp and queuing the draw object in software dispatch.
    // The kernel retains ownership for retirement tracking, but this status
    // does not prove that the GPU command processor executed the IB.
    // True means KGSL accepted/owns the draw object (including EPROTO's
    // context-faulted path), not that the hardware executed the command stream.
    // Hardware execution is established only by workload-specific readback.
    [[nodiscard]] explicit operator bool() const noexcept {
        return status == KgslSubmissionStatus::success ||
               status == KgslSubmissionStatus::context_faulted;
    }
};

[[nodiscard]] bool valid_kgsl_command_range(
    std::size_t allocation_size,
    std::size_t offset_bytes,
    std::size_t size_bytes) noexcept;
[[nodiscard]] bool valid_kgsl_submission_counts(
    std::size_t command_buffer_count,
    std::size_t memory_object_count) noexcept;
[[nodiscard]] bool kgsl_timestamp_has_reached(
    std::uint32_t completed_timestamp,
    std::uint32_t target_timestamp) noexcept;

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
    bool no_gmem_allocation{false};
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

    // Submit already-built indirect command buffers. The implementation uses
    // KGSL_SUBMIT_COMMANDS first and falls back to KGSL_GPU_COMMAND only when
    // the preferred ioctl is absent. Every referenced allocation must be listed
    // in memory_objects. Callers must explicitly sync_to_gpu() every CPU-written
    // command/resource range before submission; submit performs no implicit
    // cache clean, because a stale CPU cache line could overwrite newer GPU
    // output. After waiting for completion, callers explicitly sync_from_gpu()
    // before CPU readback. The context retains allocation lifetimes until
    // wait_timestamp retires the returned timestamp.
    [[nodiscard]] KgslSubmissionResult submit(
        std::span<const KgslIndirectBuffer> command_buffers,
        std::span<const KgslBuffer* const> memory_objects);

    // Explicit destruction reports ioctl errors and keeps ownership on error.
    [[nodiscard]] KgslContextResult destroy() noexcept;

private:
    void release_noexcept() noexcept;

    // Bounds retained allocations when callers submit without waiting.
    static constexpr std::size_t kMaximumPendingSubmissions = 128U;

    struct PendingSubmission final {
        std::uint32_t timestamp{0U};
        std::vector<std::shared_ptr<void>> resources;
    };

    // Allocated before the KGSL context is created. If GPU retirement cannot
    // be confirmed during destruction, this pre-existing node takes ownership
    // of the fd, context ID and pending resource leases without allocating.
    struct QuarantinedContext final {
        int descriptor{-1};
        std::uint32_t context_id{0U};
        std::vector<PendingSubmission> submissions;
    };

    int descriptor_{-1};
    std::uint64_t owner_token_{0U};
    std::uint32_t id_{0U};
    std::uint32_t flags_{0U};
    std::vector<PendingSubmission> pending_submissions_;
    std::unique_ptr<QuarantinedContext> quarantine_reserve_;
};

} // namespace rift::platform
