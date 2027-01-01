#include "rift/spirv/module.hpp"
#include "rift/spirv/lower.hpp"
#include "rift/spirv/lower_cfg.hpp"
#include "rift/spirv/emit_cfg.hpp"
#include "rift/spirv/compile_cfg.hpp"
#include "rift/spirv/optimizer.hpp"
#include "rift/ir/cfg_passes.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

// The committed corpus includes valid integer and binary32 Vulkan compute
// modules. Mutations reach validation and both RIFT lowering paths.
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
        const auto optimized = rift::spirv::fold_integer_constants(words);
        if (words[0U] == 0x07230203U && !optimized.success) {
            std::fprintf(stderr, "RIFT SPIR-V optimizer rejected a valid native-endian module\n");
            for (const std::string& diagnostic : optimized.diagnostics) {
                std::fprintf(stderr, "  %s\n", diagnostic.c_str());
            }
            std::abort();
        }
        static_cast<void>(rift::spirv::lower_scalar_function(words, "main"));
        static_cast<void>(rift::spirv::lower_scalar_function(words, "calc"));
        static_cast<void>(rift::spirv::lower_scalar_function(words, "float_calc"));
        const auto exercise_cfg = [&words](const std::string_view function_name) {
            auto lowered =
                rift::spirv::lower_scalar_cfg_function(words, function_name);
            if (!lowered.success) {
                return;
            }

            rift::ir::CfgOptimizationStats stats;
            std::vector<rift::ir::CfgDiagnostic> diagnostics;
            if (!rift::ir::optimize_cfg(
                    lowered.function, stats, diagnostics)) {
                std::fprintf(stderr, "optimize_cfg rejected function '%.*s' with %zu diagnostic(s):\n",
                             static_cast<int>(function_name.size()),
                             function_name.data(), diagnostics.size());
                for (const rift::ir::CfgDiagnostic& diagnostic : diagnostics) {
                    std::fprintf(stderr, "  block=%u instruction=%zu: %s\n",
                                 diagnostic.block_id, diagnostic.instruction_index,
                                 diagnostic.message.c_str());
                }
                std::abort();
            }
            if (!diagnostics.empty()) {
                std::fprintf(stderr, "optimize_cfg returned diagnostics for '%.*s'\n",
                             static_cast<int>(function_name.size()),
                             function_name.data());
                std::abort();
            }

            const auto emitted = rift::spirv::emit_cfg_module(lowered.function);
            if (!emitted.success || emitted.words.empty()) {
                std::fprintf(stderr, "emit_cfg_module failed for '%.*s':\n",
                             static_cast<int>(function_name.size()),
                             function_name.data());
                for (const std::string& diagnostic : emitted.diagnostics) {
                    std::fprintf(stderr, "  %s\n", diagnostic.c_str());
                }
                std::abort();
            }
            const auto round_tripped =
                rift::spirv::lower_scalar_cfg_function(emitted.words, function_name);
            if (!round_tripped.success ||
                !rift::ir::verify_cfg(round_tripped.function).empty()) {
                std::fprintf(stderr, "SPIR-V CFG round-trip failed for '%.*s'\n",
                             static_cast<int>(function_name.size()),
                             function_name.data());
                std::abort();
            }
        };
        exercise_cfg("choose");
        exercise_cfg("loop");
        exercise_cfg("float_calc");
        exercise_cfg("switch_calc");
        static_cast<void>(
            rift::spirv::compile_scalar_cfg_module(words, "choose"));
        static_cast<void>(
            rift::spirv::compile_scalar_cfg_module(words, "loop"));
        static_cast<void>(
            rift::spirv::compile_scalar_cfg_module(words, "float_calc"));
        static_cast<void>(
            rift::spirv::compile_scalar_cfg_module(words, "switch_calc"));
    }
    return 0;
}
