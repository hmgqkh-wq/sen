from __future__ import annotations

import importlib.util
from pathlib import Path
import random
import unittest

ROOT = Path(__file__).resolve().parents[1]
MODULE_PATH = ROOT / "performance/a840-forge/optimize_a840_gmem_alloc.py"
SPEC = importlib.util.spec_from_file_location("optimize_a840_gmem_alloc", MODULE_PATH)
assert SPEC and SPEC.loader
MODULE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(MODULE)

SOURCE_FIXTURE = """void example() {
      uint32_t gmem_blocks = gmem_size / gmem_align;
      uint32_t offset = 0, pixels = ~0u, i;
      for (i = 0; i < num_gmem_alloc; i++) {
         struct tu_gmem_alloc *alloc = &gmem_alloc[i];

         uint32_t align = MAX2(1, alloc->cpp >> block_align_shift);
         uint32_t nblocks = MAX2((gmem_blocks * alloc->cpp / cpp_total) & ~(align - 1), align);

         if (nblocks > gmem_blocks) {
            /* gmem layout impossible */
            pass->gmem_pixels[layout] = 0;
            continue;
         }

         gmem_blocks -= nblocks;
         cpp_total -= alloc->cpp;
         alloc->gmem_offset = offset;
         offset += nblocks * gmem_align;
         pixels = MIN2(pixels, nblocks * gmem_align / alloc->cpp);
      }

      pass->gmem_pixels[layout] = pixels;
}
"""


class A840GmemAllocationTests(unittest.TestCase):
    def test_upstream_rounding_example_improves_tile_pixel_capacity(self):
        legacy_pixels, legacy_blocks = MODULE.solve_legacy_pixels(64, 16384, [1, 4])
        exact_pixels, exact_blocks = MODULE.solve_max_min_pixels(64, 16384, [1, 4])
        self.assertEqual((legacy_pixels, legacy_blocks), (196608, [12, 52]))
        self.assertEqual((exact_pixels, exact_blocks), (208896, [13, 51]))
        self.assertAlmostEqual((exact_pixels / legacy_pixels - 1) * 100, 6.25, places=6)

    def test_exact_allocator_never_underperforms_legacy_for_test_matrix(self):
        rng = random.Random(840)
        for _ in range(3000):
            cpp_values = [rng.choice([1, 2, 4, 8, 16, 32, 64]) for _ in range(rng.randint(1, 6))]
            blocks = rng.randint(8, 180)
            align = rng.choice([4096, 8192, 16384, 24576, 32768])
            old_pixels, _ = MODULE.solve_legacy_pixels(blocks, align, cpp_values)
            new_pixels, new_blocks = MODULE.solve_max_min_pixels(blocks, align, cpp_values)
            self.assertGreaterEqual(new_pixels, old_pixels, (blocks, align, cpp_values))
            if new_pixels:
                self.assertLessEqual(sum(new_blocks), blocks)
                self.assertEqual(new_pixels, min(n * align // cpp for n, cpp in zip(new_blocks, cpp_values)))
                for n, cpp in zip(new_blocks, cpp_values):
                    self.assertEqual(n % max(1, cpp >> 3), 0)

    def test_source_patch_is_exact_a840_guarded_and_idempotent(self):
        patched = MODULE.patch_source(SOURCE_FIXTURE)
        self.assertIn("phys_dev->dev_id.chip_id == 0xffff44050A31", patched)
        self.assertIn(MODULE.MARKER, patched)
        self.assertIn("auto allocate_legacy =", patched)
        self.assertIn("power_of_two_alignments", patched)
        self.assertIn("pass->gmem_pixels[layout] = (uint32_t) low;", patched)
        self.assertEqual(MODULE.patch_source(patched), patched)

    def test_source_patch_fails_closed_on_unknown_or_duplicate_block(self):
        with self.assertRaises(RuntimeError):
            MODULE.patch_source("void example() {}\n")
        duplicate = SOURCE_FIXTURE + SOURCE_FIXTURE
        with self.assertRaises(RuntimeError):
            MODULE.patch_source(duplicate)

    def test_non_power_of_two_alignment_is_rejected_by_exact_model(self):
        with self.assertRaises(ValueError):
            MODULE.solve_max_min_pixels(109, 32768, [24, 24, 8, 8])

    def test_workflow_keeps_experiment_off_by_default(self):
        workflow = (ROOT / ".github/workflows/build-a840v2.yml").read_text()
        common = (ROOT / "patches/common/apply_common.sh").read_text()
        self.assertIn("a840_gmem_maximize:", workflow)
        self.assertIn("default: false", workflow)
        self.assertIn("A840_GMEM_MAXIMIZE: ${{ inputs.a840_gmem_maximize }}", workflow)
        self.assertIn('"${A840_GMEM_MAXIMIZE:-false}" == "true"', common)
        self.assertIn("optimize_a840_gmem_alloc.py", common)


if __name__ == "__main__":
    unittest.main()
