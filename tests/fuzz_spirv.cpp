#include "rift/spirv/module.hpp"
#include "rift/spirv/lower.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

// The committed corpus contains a valid Vulkan compute module and a named
// unsigned-scalar helper. Mutations reach validation and RIFT lowering.
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                      const std::size_t size) {
    constexpr std::size_t kMaxInputBytes = 64U * 1024U;
    if (data == nullptr || size > kMaxInputBytes) {
        return 0;
    }

    const std::size_t word_count = (size + 3U) / 4U;
    std::vector<std::uint32_t> words(word_count, 0U);
    for (std::size_t byte_index = 0U; byte_index < size; ++byte_index) {
        const std::size_t word_index = byte_index / 4U;
        const unsigned int shift =
            static_cast<unsigned int>((byte_index % 4U) * 8U);
        words[word_index] |=
            static_cast<std::uint32_t>(data[byte_index]) << shift;
    }

    const rift::spirv::ModuleReport report =
        rift::spirv::validate_module(words);
    if (report.valid) {
        static_cast<void>(rift::spirv::lower_scalar_function(words, "main"));
        static_cast<void>(rift::spirv::lower_scalar_function(words, "calc"));
    }
    return 0;
}
