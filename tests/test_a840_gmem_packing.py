from __future__ import annotations

import importlib.util
from pathlib import Path
import random
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
MODULE_PATH = ROOT / "performance/a840-forge/apply_a840_gmem_packing.py"
SPEC = importlib.util.spec_from_file_location("apply_a840_gmem_packing", MODULE_PATH)
assert SPEC and SPEC.loader
MODULE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(MODULE)


def _greedy_pack(requests: list[tuple[int, int, int]], order: list[int]) -> int:
    slots: list[list[int]] = []
    for request_index in order:
        cpp, first, last = requests[request_index]
        selected = None
        for allocation in slots:
            slot_cpp, slot_first, slot_last = allocation
            if not (slot_first > last or slot_last < first):
                continue
            if slot_cpp == cpp:
                selected = allocation
                break
            if slot_cpp > cpp and (selected is None or selected[0] > slot_cpp):
                selected = allocation
        if selected is None:
            slots.append([cpp, first, last])
        else:
            selected[1] = min(selected[1], first)
            selected[2] = max(selected[2], last)
    return sum(slot[0] for slot in slots)


def _exact_pack_cost(requests: list[tuple[int, int, int]]) -> int:
    """Exact minimum sum(max cpp per slot) for pairwise-disjoint intervals."""
    count = len(requests)
    compatible = [0] * count
    for i, (_, first_i, last_i) in enumerate(requests):
        for j, (_, first_j, last_j) in enumerate(requests):
            if i != j and (first_i > last_j or last_i < first_j):
                compatible[i] |= 1 << j

    state_count = 1 << count
    infinity = 1 << 60
    dp = [infinity] * state_count
    dp[0] = 0
    for mask in range(1, state_count):
        first = (mask & -mask).bit_length() - 1
        possible = mask & compatible[first]
        subset = possible
        while True:
            independent = True
            bits = subset
            while bits:
                bit = bits & -bits
                index = bit.bit_length() - 1
                if (subset ^ bit) & ~compatible[index]:
                    independent = False
                    break
                bits ^= bit
            if independent:
                group = subset | (1 << first)
                group_cpp = max(requests[i][0] for i in range(count) if group & (1 << i))
                remaining = mask ^ group
                dp[mask] = min(dp[mask], group_cpp + dp[remaining])
            if subset == 0:
                break
            subset = (subset - 1) & possible
    return dp[-1]


def _brute_pack_cost(requests: list[tuple[int, int, int]]) -> int:
    """Independent exhaustive partition oracle for small randomized cases."""
    groups: list[list[int]] = []
    best = [1 << 60]

    def visit(index: int) -> None:
        if index == len(requests):
            best[0] = min(best[0], sum(max(requests[i][0] for i in group) for group in groups))
            return

        _, first, last = requests[index]
        for group in groups:
            if all(first > requests[i][2] or last < requests[i][1] for i in group):
                group.append(index)
                visit(index + 1)
                group.pop()

        groups.append([index])
        visit(index + 1)
        groups.pop()

    visit(0)
    return best[0]


def _candidate_costs(requests: list[tuple[int, int, int]]) -> tuple[int, int, int]:
    order = list(range(len(requests)))
    size_order = sorted(order, key=lambda i: (-requests[i][0], requests[i][1], requests[i][2], i))
    life_order = sorted(order, key=lambda i: (requests[i][1], -requests[i][0], requests[i][2], i))
    return tuple(_greedy_pack(requests, x) for x in (order, size_order, life_order))  # type: ignore[return-value]


class A840GmemPackingTests(unittest.TestCase):
    def test_patch_marker_matches_generated_source(self):
        self.assertIn(MODULE.MARKER, MODULE.REPLACEMENT_REQUEST_LOOP)
        self.assertEqual(MODULE.REPLACEMENT_REQUEST_LOOP.count(MODULE.MARKER), 1)

    def test_request_loop_matches_pinned_mesa_source(self):
        pinned = (ROOT / "tests/fixtures/a840_gmem_request_loop_6bdce2d3.txt").read_text(
            encoding="utf-8"
        )
        self.assertEqual(MODULE.ORIGINAL_REQUEST_LOOP, pinned)
        lifetime_loop = MODULE._with_lifetime_promotion(pinned)

        # Assert byte-for-byte compatibility with the actual lifetime patch's
        # two separate color/stencil replacements (their indentation differs).
        color_old = (
            "            att_gmem_alloc[i * 2] =\n"
            "               tu_gmem_alloc(gmem_alloc, &num_gmem_alloc, att->cpp,\n"
            "                           att->first_subpass_idx, att->last_subpass_idx);"
        )
        color_new = (
            "            att_gmem_alloc[i * 2] =\n"
            "               tu_gmem_alloc(gmem_alloc, &num_gmem_alloc, att->cpp,\n"
            "                           att->first_subpass_idx, att->last_subpass_idx,\n"
            "                           a840_lifetime_promotion, &a840_lifetime_promotion_count);"
        )
        stencil_old = (
            "               att_gmem_alloc[i * 2 + 1] =\n"
            "                  tu_gmem_alloc(gmem_alloc, &num_gmem_alloc, att->samples,\n"
            "                              att->first_subpass_idx, att->last_subpass_idx);"
        )
        stencil_new = (
            "               att_gmem_alloc[i * 2 + 1] =\n"
            "                  tu_gmem_alloc(gmem_alloc, &num_gmem_alloc, att->samples,\n"
            "                              att->first_subpass_idx, att->last_subpass_idx,\n"
            "                              a840_lifetime_promotion, &a840_lifetime_promotion_count);"
        )
        expected_lifetime_loop = pinned.replace(color_old, color_new, 1).replace(
            stencil_old, stencil_new, 1
        )
        self.assertEqual(lifetime_loop, expected_lifetime_loop)
        fixture = "/* " + MODULE.LIFETIME_MARKER + " */\n" + lifetime_loop
        patched = MODULE.patch_source(fixture)
        self.assertIn("candidate_promotion_count", patched)
        self.assertIn("a840_lifetime_promotion_count = a840_exact_promotion_count", patched)
        self.assertEqual(MODULE.patch_source(patched), patched)

    def test_patch_is_exact_idempotent_and_requires_a_gmem_candidate(self):
        fixture = "/* " + MODULE.GMEM_MARKER + " */\n" + MODULE.ORIGINAL_REQUEST_LOOP
        patched = MODULE.patch_source(fixture)
        for token in (MODULE.MARKER, "a840_try_order(true)", "a840_try_order(false)",
                      "candidate_cost < a840_best_cost", "[A840-FORGE][GMEM-PACK]",
                      "a840_exact_dp", "a840_request_count <= 12", "[A840-FORGE][GMEM-EXACT]"):
            self.assertIn(token, patched)
        self.assertEqual(MODULE.patch_source(patched), patched)
        with self.assertRaises(RuntimeError):
            MODULE.patch_source(MODULE.ORIGINAL_REQUEST_LOOP)

    def test_lifetime_promotion_signature_is_preserved(self):
        loop = MODULE._with_lifetime_promotion(MODULE.ORIGINAL_REQUEST_LOOP)
        patched = MODULE.patch_source("/* " + MODULE.LIFETIME_MARKER + " */\n" + loop)
        self.assertIn("candidate_promotion_count", patched)
        self.assertIn("a840_lifetime_promotion_count = candidate_promotion_count", patched)
        self.assertIn("a840_lifetime_promotion, &candidate_promotion_count", patched)
        self.assertEqual(MODULE.patch_source(patched), patched)

    def test_lifetime_reuse_example_reduces_reserved_cpp(self):
        original, size_first, life_first = _candidate_costs([(1, 0, 0), (4, 1, 1)])
        self.assertEqual(original, 5)
        self.assertEqual(size_first, 4)
        self.assertEqual(min(original, size_first, life_first), 4)

    def test_candidate_selection_never_costs_more_than_upstream(self):
        rng = random.Random(840)
        for _ in range(5000):
            requests = []
            for _ in range(rng.randint(2, 16)):
                first = rng.randint(0, 12)
                requests.append((rng.choice([1, 2, 4, 8, 16, 32]), first,
                                 first + rng.randint(0, 5)))
            original, size_first, life_first = _candidate_costs(requests)
            self.assertLessEqual(min(original, size_first, life_first), original)

    def test_exact_packer_finds_global_partition_missed_by_all_orders(self):
        requests = [
            (16, 1, 1),
            (16, 5, 6),
            (4, 2, 5),
            (8, 3, 4),
        ]
        self.assertEqual(min(_candidate_costs(requests)), 28)
        self.assertEqual(_exact_pack_cost(requests), 20)

    def test_exact_dynamic_program_matches_exhaustive_partitions(self):
        rng = random.Random(840)
        for _ in range(350):
            requests = []
            for _ in range(rng.randint(1, 8)):
                first = rng.randint(0, 8)
                requests.append((rng.choice([1, 2, 4, 8, 16, 32]),
                                 first, first + rng.randint(0, 4)))
            self.assertEqual(_exact_pack_cost(requests), _brute_pack_cost(requests))

    def test_generated_cpp_packer_compiles_and_selects_lower_cost_plan(self):
        compiler = shutil.which("c++") or shutil.which("g++") or shutil.which("clang++")
        if not compiler:
            self.skipTest("no C++ compiler is available")
        fixture = "/* " + MODULE.GMEM_MARKER + " */\n" + MODULE.ORIGINAL_REQUEST_LOOP
        patched_loop = MODULE.patch_source(fixture).split("\n", 1)[1]
        code = r'''#include <cstdint>
#include <cstring>
#include <cassert>
#define MAX2(a, b) ((a) > (b) ? (a) : (b))
#define MIN2(a, b) ((a) < (b) ? (a) : (b))
static void mesa_logi(const char *, ...) {}
#define STACK_ARRAY(type, name, count) type name[128]
#define STACK_ARRAY_FINISH(name) ((void)0)
#define VK_FORMAT_D32_SFLOAT_S8_UINT 100
struct tu_gmem_alloc { uint32_t gmem_offset, cpp, first_subpass, last_subpass; };
struct tu_render_pass_attachment {
  uint32_t cpp, first_subpass_idx, last_subpass_idx, format, samples; bool gmem;
};
struct tu_render_pass { uint32_t attachment_count; tu_render_pass_attachment *attachments; };
struct tu_physical_device { struct { uint64_t chip_id; } dev_id; };
static struct tu_gmem_alloc *tu_gmem_alloc(struct tu_gmem_alloc *allocs, uint32_t *count,
                                            uint32_t cpp, uint32_t first, uint32_t last) {
  struct tu_gmem_alloc *alloc = nullptr;
  for (uint32_t i = 0; i < *count; i++) {
    if (!(allocs[i].first_subpass > last || allocs[i].last_subpass < first)) continue;
    if (allocs[i].cpp == cpp) { alloc = &allocs[i]; break; }
    if (allocs[i].cpp > cpp && (!alloc || alloc->cpp > allocs[i].cpp)) alloc = &allocs[i];
  }
  if (alloc) {
    alloc->first_subpass = alloc->first_subpass < first ? alloc->first_subpass : first;
    alloc->last_subpass = alloc->last_subpass > last ? alloc->last_subpass : last;
  } else {
    alloc = &allocs[(*count)++]; alloc->cpp = cpp;
    alloc->first_subpass = first; alloc->last_subpass = last;
  }
  return alloc;
}
static uint32_t pack(tu_render_pass *pass, tu_physical_device *phys_dev) {
  STACK_ARRAY(struct tu_gmem_alloc, gmem_alloc, 2 * pass->attachment_count);
  STACK_ARRAY(struct tu_gmem_alloc *, att_gmem_alloc, 2 * pass->attachment_count);
  for (uint32_t i = 0; i < 2 * pass->attachment_count; i++) att_gmem_alloc[i] = nullptr;
  uint32_t num_gmem_alloc = 0, tile_align_w = 32, block_align_shift = 3;
''' + patched_loop + r'''
  uint32_t total_cpp = 0;
  for (uint32_t i = 0; i < num_gmem_alloc; i++) total_cpp += gmem_alloc[i].cpp;
  return total_cpp;
}
int main() {
  tu_render_pass_attachment atts[2] = {{1, 0, 0, 0, 1, true}, {4, 1, 1, 0, 1, true}};
  tu_render_pass pass{2, atts}; tu_physical_device dev{};
  dev.dev_id.chip_id = 0xffff44050A31ull; assert(pack(&pass, &dev) == 4);
  dev.dev_id.chip_id = 0xffff44050A30ull; assert(pack(&pass, &dev) == 5);

  tu_render_pass_attachment fragmented[4] = {
    {16, 1, 1, 0, 1, true},
    {16, 5, 6, 0, 1, true},
    {4, 2, 5, 0, 1, true},
    {8, 3, 4, 0, 1, true}
  };
  tu_render_pass fragmented_pass{4, fragmented};
  dev.dev_id.chip_id = 0xffff44050A31ull;
  assert(pack(&fragmented_pass, &dev) == 20);
  dev.dev_id.chip_id = 0xffff44050A30ull;
  assert(pack(&fragmented_pass, &dev) == 28);
  return 0;
}
'''
        with tempfile.TemporaryDirectory(prefix="a840-gmem-packing-") as temp_dir:
            source = Path(temp_dir) / "packing.cc"
            binary = Path(temp_dir) / "packing"
            source.write_text(code, encoding="utf-8")
            build = subprocess.run([compiler, "-std=c++14", "-O2", "-Wall", "-Wextra", str(source), "-o", str(binary)],
                                   capture_output=True, text=True, check=False)
            self.assertEqual(build.returncode, 0, build.stdout + build.stderr)
            run = subprocess.run([str(binary)], capture_output=True, text=True, check=False)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)

    def test_build_pipeline_runs_packer_after_each_opt_in_gmem_patch(self):
        common = (ROOT / "patches/common/apply_common.sh").read_text(encoding="utf-8")
        exact_pos = common.find("optimize_a840_gmem_alloc.py")
        lifetime_pos = common.find("optimize_a840_gmem_lifetime.py")
        packing_pos = common.find("apply_a840_gmem_packing.py")
        self.assertGreaterEqual(exact_pos, 0)
        self.assertGreater(lifetime_pos, exact_pos)
        self.assertGreater(packing_pos, lifetime_pos)
        self.assertIn("A840_GMEM_MAXIMIZE", common)
        self.assertIn("A840_GMEM_LIFETIME_ALIAS", common)


if __name__ == "__main__":
    unittest.main(verbosity=2)
