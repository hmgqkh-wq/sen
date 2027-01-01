#include "rift/spirv/module.hpp"
#include "rift/spirv/lower.hpp"
#include "rift/spirv/lower_cfg.hpp"
#include "rift/spirv/emit_cfg.hpp"
#include "rift/spirv/compile_cfg.hpp"
#include "rift/spirv/memory_dependencies.hpp"
#include "rift/ir/cfg_passes.hpp"
#include "rift/ir/uniformity.hpp"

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
        static_cast<void>(rift::spirv::lower_scalar_function(words, "main"));
        static_cast<void>(rift::spirv::lower_scalar_function(words, "calc"));
        static_cast<void>(rift::spirv::lower_scalar_function(words, "float_calc"));
        const auto exercise_cfg = [&words, data, size](const std::string_view function_name) {
            auto lowered =
                rift::spirv::lower_scalar_cfg_function(words, function_name);
            if (!lowered.success) {
                return;
            }

            const auto memory_plan =
                rift::spirv::analyze_memory_dependencies(lowered);
            if (!memory_plan.valid) {
                std::fprintf(stderr,
                             "memory dependence analysis rejected a successfully lowered CFG\n");
                for (const auto& diagnostic : memory_plan.diagnostics) {
                    std::fprintf(stderr, "  block=%u: %s\n",
                                 diagnostic.block, diagnostic.message.c_str());
                }
                std::abort();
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

            const auto exercise_uniformity = [&lowered](
                const std::vector<rift::ir::Uniformity>& seeds) {
                const auto analysis =
                    rift::ir::analyze_uniformity(lowered.function, seeds);
                if (!analysis.valid ||
                    analysis.blocks.size() != lowered.function.blocks.size()) {
                    std::fprintf(stderr, "uniformity analysis failed for a verified CFG\\n");
                    for (const rift::ir::CfgDiagnostic& diagnostic : analysis.diagnostics) {
                        std::fprintf(stderr, "  block=%u instruction=%zu: %s\\n",
                                     diagnostic.block_id, diagnostic.instruction_index,
                                     diagnostic.message.c_str());
                    }
                    std::abort();
                }
                std::size_t expected_values = 0U;
                for (const rift::ir::BasicBlock& block : lowered.function.blocks)
                    expected_values += block.phis.size() + block.instructions.size();
                if (analysis.values.size() != expected_values) {
                    std::fprintf(stderr, "uniformity analysis returned an incomplete value map\\n");
                    std::abort();
                }
            };
            const std::size_t parameter_count = lowered.function.parameters.size();
            exercise_uniformity(std::vector<rift::ir::Uniformity>(
                parameter_count, rift::ir::Uniformity::uniform));
            exercise_uniformity(std::vector<rift::ir::Uniformity>(
                parameter_count, rift::ir::Uniformity::divergent));
            exercise_uniformity(std::vector<rift::ir::Uniformity>(
                parameter_count, rift::ir::Uniformity::unknown));
            std::vector<rift::ir::Uniformity> mixed_seeds;
            mixed_seeds.reserve(parameter_count);
            for (std::size_t index = 0U; index < parameter_count; ++index) {
                const std::uint8_t sample = size == 0U ? 0U : data[index % size];
                switch (sample % 3U) {
                case 0U: mixed_seeds.push_back(rift::ir::Uniformity::uniform); break;
                case 1U: mixed_seeds.push_back(rift::ir::Uniformity::divergent); break;
                default: mixed_seeds.push_back(rift::ir::Uniformity::unknown); break;
                }
            }
            exercise_uniformity(mixed_seeds);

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
