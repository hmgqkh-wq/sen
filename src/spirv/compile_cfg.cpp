#include "rift/spirv/compile_cfg.hpp"

#include "rift/ir/cfg.hpp"
#include "rift/spirv/emit_cfg.hpp"
#include "rift/spirv/lower_cfg.hpp"

#include <string>
#include <utility>
#include <vector>

namespace rift::spirv {
namespace {

struct GraphSize final {
    std::size_t blocks{0U};
    std::size_t instructions{0U};
    std::size_t phis{0U};
};

GraphSize measure_graph(const ir::GraphFunction& function) {
    GraphSize size;
    size.blocks = function.blocks.size();
    for (const ir::BasicBlock& block : function.blocks) {
        size.instructions += block.instructions.size();
        size.phis += block.phis.size();
    }
    return size;
}

void add_lowering_diagnostics(CfgCompileResult& result,
                              const std::string& stage,
                              const std::vector<LoweringDiagnostic>& diagnostics) {
    for (const LoweringDiagnostic& diagnostic : diagnostics) {
        result.diagnostics.push_back(
            stage + " at instruction " +
            std::to_string(diagnostic.instruction_index) + ": " +
            diagnostic.message);
    }
}

void add_cfg_diagnostics(CfgCompileResult& result,
                         const std::string& stage,
                         const std::vector<ir::CfgDiagnostic>& diagnostics) {
    for (const ir::CfgDiagnostic& diagnostic : diagnostics) {
        result.diagnostics.push_back(
            stage + " in block " + std::to_string(diagnostic.block_id) +
            " at instruction " + std::to_string(diagnostic.instruction_index) +
            ": " + diagnostic.message);
    }
}

} // namespace

CfgCompileResult compile_scalar_cfg_module(
    const std::span<const std::uint32_t> words,
    const std::string_view function_name) {
    CfgCompileResult result;

    CfgLoweringResult lowered =
        lower_scalar_cfg_function(words, function_name);
    if (!lowered.success) {
        add_lowering_diagnostics(
            result, "SPIR-V lowering failed", lowered.diagnostics);
        if (result.diagnostics.empty()) {
            result.diagnostics.emplace_back(
                "SPIR-V lowering failed without a diagnostic");
        }
        return result;
    }

    const GraphSize input_size = measure_graph(lowered.function);
    result.stats.input_blocks = input_size.blocks;
    result.stats.input_instructions = input_size.instructions;
    result.stats.input_phis = input_size.phis;

    ir::CfgOptimizationStats optimization_stats;
    std::vector<ir::CfgDiagnostic> optimization_diagnostics;
    if (!ir::optimize_cfg(
            lowered.function, optimization_stats, optimization_diagnostics)) {
        add_cfg_diagnostics(
            result, "CFG optimization failed", optimization_diagnostics);
        if (result.diagnostics.empty()) {
            result.diagnostics.emplace_back(
                "CFG optimization failed without a diagnostic");
        }
        return result;
    }
    result.stats.optimization = optimization_stats;

    const std::vector<ir::CfgDiagnostic> optimized_verification =
        ir::verify_cfg(lowered.function);
    if (!optimized_verification.empty()) {
        add_cfg_diagnostics(
            result, "optimized CFG verification failed",
            optimized_verification);
        return result;
    }

    const GraphSize optimized_size = measure_graph(lowered.function);
    result.stats.optimized_blocks = optimized_size.blocks;
    result.stats.optimized_instructions = optimized_size.instructions;
    result.stats.optimized_phis = optimized_size.phis;

    CfgEmissionResult emitted = emit_cfg_module(lowered.function);
    if (!emitted.success || emitted.words.empty()) {
        for (const std::string& diagnostic : emitted.diagnostics) {
            result.diagnostics.push_back(
                "SPIR-V emission failed: " + diagnostic);
        }
        if (result.diagnostics.empty()) {
            result.diagnostics.emplace_back(
                "SPIR-V emission failed without a diagnostic");
        }
        return result;
    }

    // Re-import after emission. The emitter validates the binary module;
    // this extra pass verifies that RIFT can recover the same graph shape and
    // scalar subset from the generated module.
    CfgLoweringResult round_trip =
        lower_scalar_cfg_function(emitted.words, function_name);
    if (!round_trip.success) {
        add_lowering_diagnostics(
            result, "SPIR-V round-trip lowering failed",
            round_trip.diagnostics);
        if (result.diagnostics.empty()) {
            result.diagnostics.emplace_back(
                "SPIR-V round-trip lowering failed without a diagnostic");
        }
        return result;
    }

    const std::vector<ir::CfgDiagnostic> round_trip_verification =
        ir::verify_cfg(round_trip.function);
    if (!round_trip_verification.empty()) {
        add_cfg_diagnostics(
            result, "SPIR-V round-trip CFG verification failed",
            round_trip_verification);
        return result;
    }

    const GraphSize round_trip_size = measure_graph(round_trip.function);
    if (round_trip_size.blocks != optimized_size.blocks ||
        round_trip_size.instructions != optimized_size.instructions ||
        round_trip_size.phis != optimized_size.phis ||
        round_trip.function.parameters != lowered.function.parameters ||
        round_trip.function.returns_void != lowered.function.returns_void ||
        (!lowered.function.returns_void &&
         round_trip.function.return_type != lowered.function.return_type)) {
        result.diagnostics.emplace_back(
            "SPIR-V round-trip changed the verified GraphFunction shape");
        return result;
    }

    result.stats.emitted_words = emitted.words.size();
    result.words = std::move(emitted.words);
    result.success = true;
    return result;
}

} // namespace rift::spirv
