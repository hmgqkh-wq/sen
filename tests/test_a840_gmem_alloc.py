from __future__ import annotations

import importlib.util
from pathlib import Path
import random
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
MODULE_PATH = ROOT / "performance/a840-forge/optimize_a840_gmem_alloc.py"
SPEC = importlib.util.spec_from_file_location("optimize_a840_gmem_alloc", MODULE_PATH)
assert SPEC and SPEC.loader
MODULE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(MODULE)

# Test fixture is modeled on the pinned tu_render_pass_gmem_config() layout:
# AVOID_CCU/custom-resolve selection remains ahead of this exact allocator block.
SOURCE_FIXTURE = """static void tu_render_pass_gmem_config(struct tu_render_pass *pass,
                                       const struct tu_physical_device *phys_dev,
                                       bool custom_resolve_depth_stencil)
{
   const uint32_t gmem_align = 16384;
   const uint32_t block_align_shift = 3;
   struct tu_gmem_alloc gmem_alloc[2] = {{0, 1}, {0, 4}};
   uint32_t num_gmem_alloc = 2;
   for (uint32_t layout = 0; layout < 2; layout++) {
      uint32_t cpp_total = 5;
""" + MODULE.ORIGINAL_REGION + """   }
}
"""

CPP_PREFIX = r"""#include <algorithm>
#include <cassert>
#include <cstdint>
#define MAX2(a,b) ((a) > (b) ? (a) : (b))
#define MIN2(a,b) ((a) < (b) ? (a) : (b))
enum { TU_GMEM_LAYOUT_AVOID_CCU = 1 };
struct tu_gmem_alloc { uint32_t gmem_offset; uint32_t cpp; };
struct tu_render_pass { uint32_t gmem_pixels[2]; };
struct tu_physical_device {
  struct { uint64_t chip_id; } dev_id;
  uint32_t usable_gmem_size_gmem;
  struct { uint32_t color_ccu_offset; uint32_t depth_ccu_offset; } config_gmem;
};
"""

CPP_MAIN = r"""
int main() {
  tu_render_pass pass{};
  tu_physical_device dev{};
  dev.dev_id.chip_id = 0xffff44050A31ull;
  dev.usable_gmem_size_gmem = 64 * 16384;
  dev.config_gmem.color_ccu_offset = 64 * 16384;
  dev.config_gmem.depth_ccu_offset = 64 * 16384;
  dev.config_gmem.color_ccu_offset = 48 * 16384;
  dev.config_gmem.depth_ccu_offset = 40 * 16384;
  tu_render_pass_gmem_config(&pass, &dev, false);
  assert(pass.gmem_pixels[0] == 208896u);
  assert(pass.gmem_pixels[1] == 155648u); // color CCU cap applies

  pass = {};
  tu_render_pass_gmem_config(&pass, &dev, true);
  assert(pass.gmem_pixels[1] == 131072u); // depth CCU cap also applies

  dev.dev_id.chip_id = 0xffff44050A30ull;
  pass = {};
  tu_render_pass_gmem_config(&pass, &dev, false);
  assert(pass.gmem_pixels[0] == 196608u);
  assert(pass.gmem_pixels[1] == 147456u);
  return 0;
}
"""


class A840GmemAllocationTests(unittest.TestCase):
    def test_upstream_rounding_example_is_recovered_exactly(self):
        legacy_pixels, legacy_blocks = MODULE.solve_legacy_pixels(64, 16384, [1, 4])
        exact_pixels, exact_blocks = MODULE.solve_max_min_pixels(64, 16384, [1, 4])
        self.assertEqual((legacy_pixels, legacy_blocks), (196608, [12, 52]))
        self.assertEqual((exact_pixels, exact_blocks), (208896, [13, 51]))
        self.assertAlmostEqual((exact_pixels / legacy_pixels - 1) * 100, 6.25, places=6)

    def test_solver_never_underperforms_legacy_across_randomized_inputs(self):
        rng = random.Random(840)
        for _ in range(5000):
            cpp_values = [rng.choice([1, 2, 4, 8, 16, 32, 64]) for _ in range(rng.randint(1, 7))]
            blocks = rng.randint(8, 220)
            align = rng.choice([4096, 8192, 16384, 32768, 65536])
            old_pixels, _ = MODULE.solve_legacy_pixels(blocks, align, cpp_values)
            new_pixels, new_blocks = MODULE.solve_max_min_pixels(blocks, align, cpp_values)
            self.assertGreaterEqual(new_pixels, old_pixels, (blocks, align, cpp_values))
            if new_pixels:
                self.assertLessEqual(sum(new_blocks), blocks)
                self.assertEqual(new_pixels, min(n * align // cpp for n, cpp in zip(new_blocks, cpp_values)))
                for n, cpp in zip(new_blocks, cpp_values):
                    self.assertEqual(n % max(1, cpp >> 3), 0)

    def test_patch_matches_pinned_layout_and_is_idempotent(self):
        patched = MODULE.patch_source(SOURCE_FIXTURE)
        self.assertIn(f"phys_dev->dev_id.chip_id == {MODULE.A840_CHIP_ID}", patched)
        self.assertIn(MODULE.MARKER, patched)
        self.assertIn("auto required_blocks =", patched)
        self.assertIn("auto fits =", patched)
        self.assertIn("bool layout_impossible = false;", patched)
        self.assertEqual(MODULE.patch_source(patched), patched)

    def test_patch_rejects_unreviewed_or_duplicate_source(self):
        with self.assertRaises(RuntimeError):
            MODULE.patch_source("static void tu_render_pass_gmem_config() {}\n")
        with self.assertRaises(RuntimeError):
            MODULE.patch_source(SOURCE_FIXTURE + SOURCE_FIXTURE)
        changed = SOURCE_FIXTURE.replace("layout_impossible = false", "layout_impossible = true")
        with self.assertRaises(RuntimeError):
            MODULE.patch_source(changed)

    def test_patched_cpp_compiles_and_preserves_non_a840_fallback(self):
        compiler = shutil.which("c++") or shutil.which("g++") or shutil.which("clang++")
        if not compiler:
            self.skipTest("no C++ compiler is available")
        patched_fixture = MODULE.patch_source(SOURCE_FIXTURE)
        code = CPP_PREFIX + patched_fixture + CPP_MAIN
        with tempfile.TemporaryDirectory(prefix="a840-gmem-test-") as temp_dir:
            source = Path(temp_dir) / "gmem_test.cc"
            binary = Path(temp_dir) / "gmem_test"
            source.write_text(code, encoding="utf-8")
            build = subprocess.run(
                [compiler, "-std=c++14", "-O2", "-Wall", "-Wextra", str(source), "-o", str(binary)],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(build.returncode, 0, build.stdout + build.stderr)
            run = subprocess.run([str(binary)], capture_output=True, text=True, check=False)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)

    def test_workflow_experiment_remains_opt_in(self):
        workflow = (ROOT / ".github/workflows/build-a840v2.yml").read_text(encoding="utf-8")
        common = (ROOT / "patches/common/apply_common.sh").read_text(encoding="utf-8")
        self.assertIn("a840_gmem_maximize:", workflow)
        self.assertIn("default: false", workflow)
        self.assertIn("A840_GMEM_MAXIMIZE: ${{ inputs.a840_gmem_maximize }}", workflow)
        self.assertIn('"${A840_GMEM_MAXIMIZE:-false}" == "true"', common)
        self.assertIn("optimize_a840_gmem_alloc.py", common)


if __name__ == "__main__":
    unittest.main(verbosity=2)
