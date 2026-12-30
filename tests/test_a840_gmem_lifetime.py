from __future__ import annotations

import importlib.util
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
MODULE_PATH = ROOT / "performance/a840-forge/optimize_a840_gmem_lifetime.py"
SPEC = importlib.util.spec_from_file_location("a840_lifetime", MODULE_PATH)
assert SPEC and SPEC.loader
MODULE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(MODULE)

SOURCE_FIXTURE = (
    '#include "tu_image.h"\n'
    + MODULE.OLD_ALLOCATOR
    + """
static void
tu_render_pass_gmem_config(struct tu_render_pass *pass,
                           const struct tu_physical_device *phys_dev)
{
   STACK_ARRAY(struct tu_gmem_alloc, gmem_alloc, 2 * pass->attachment_count);
   STACK_ARRAY(struct tu_gmem_alloc *, att_gmem_alloc, 2 * pass->attachment_count);

   for (uint32_t i = 0; i < pass->attachment_count; i++) {
      struct tu_render_pass_attachment *att = &pass->attachments[i];
      if (att->gmem) {
            att_gmem_alloc[i * 2] =
               tu_gmem_alloc(gmem_alloc, &num_gmem_alloc, att->cpp,
                           att->first_subpass_idx, att->last_subpass_idx);

            if (att->format == VK_FORMAT_D32_SFLOAT_S8_UINT) {
               att_gmem_alloc[i * 2 + 1] =
                  tu_gmem_alloc(gmem_alloc, &num_gmem_alloc, att->samples,
                              att->first_subpass_idx, att->last_subpass_idx);
            }
      }
   }
   }
out:
   STACK_ARRAY_FINISH(gmem_alloc);
}
"""
)

CPP_PREFIX = r"""#include <algorithm>
#include <cassert>
#include <cstdint>
#define MIN2(a,b) ((a) < (b) ? (a) : (b))
#define MAX2(a,b) ((a) > (b) ? (a) : (b))
struct tu_gmem_alloc_slot { uint32_t gmem_offset, cpp, first_subpass, last_subpass; };
"""

CPP_MAIN = r"""
int main() {
  tu_gmem_alloc_slot slots[8]{};
  uint32_t count = 0, promotions = 0;
  auto *small = tu_gmem_alloc(slots, &count, 1, 0, 0, true, &promotions);
  auto *promoted = tu_gmem_alloc(slots, &count, 4, 2, 2, true, &promotions);
  assert(promoted == small && count == 1 && promoted->cpp == 4);
  assert(promoted->first_subpass == 0 && promoted->last_subpass == 2);
  assert(promotions == 1);

  count = promotions = 0;
  auto *live_a = tu_gmem_alloc(slots, &count, 1, 0, 2, true, &promotions);
  auto *live_b = tu_gmem_alloc(slots, &count, 4, 2, 3, true, &promotions);
  assert(live_a != live_b && count == 2 && promotions == 0);

  count = promotions = 0;
  auto *tiny = tu_gmem_alloc(slots, &count, 1, 0, 0, true, &promotions);
  auto *large = tu_gmem_alloc(slots, &count, 8, 0, 0, true, &promotions);
  auto *choice = tu_gmem_alloc(slots, &count, 4, 1, 1, true, &promotions);
  assert(choice == large && choice != tiny && promotions == 0);

  count = promotions = 0;
  auto *old_slot = tu_gmem_alloc(slots, &count, 1, 0, 0, false, &promotions);
  auto *new_slot = tu_gmem_alloc(slots, &count, 4, 2, 2, false, &promotions);
  assert(old_slot != new_slot && count == 2 && promotions == 0);
  return 0;
}
"""

class A840GmemLifetimeTests(unittest.TestCase):
    def test_patch_source_applies_all_pinned_anchors_and_is_idempotent(self):
        patched = MODULE.patch_source(SOURCE_FIXTURE)
        self.assertIn(MODULE.MARKER, patched)
        self.assertEqual(patched.count("a840_lifetime_promotion, &a840_lifetime_promotion_count"), 2)
        self.assertIn("[A840-FORGE][GMEM-LIFETIME]", patched)
        self.assertEqual(MODULE.patch_source(patched), patched)

    def test_patch_rejects_missing_or_duplicate_anchors(self):
        with self.assertRaises(RuntimeError):
            MODULE.patch_source(SOURCE_FIXTURE.replace("att->samples", "att->sample_count"))
        with self.assertRaises(RuntimeError):
            MODULE.patch_source(SOURCE_FIXTURE + SOURCE_FIXTURE)

    def test_cpp_allocator_lifetime_overlap_best_fit_and_fallback(self):
        compiler = shutil.which("c++") or shutil.which("g++") or shutil.which("clang++")
        if not compiler:
            self.skipTest("no C++ compiler is available")
        allocator_cpp = MODULE.NEW_ALLOCATOR.replace("struct tu_gmem_alloc", "struct tu_gmem_alloc_slot")
        code = CPP_PREFIX + allocator_cpp + CPP_MAIN
        with tempfile.TemporaryDirectory(prefix="a840-gmem-lifetime-") as directory:
            source = Path(directory) / "allocator.cc"
            binary = Path(directory) / "allocator"
            source.write_text(code, encoding="utf-8")
            build = subprocess.run(
                [compiler, "-std=c++14", "-O2", "-Wall", "-Wextra", str(source), "-o", str(binary)],
                capture_output=True, text=True, check=False
            )
            self.assertEqual(build.returncode, 0, build.stdout + build.stderr)
            run = subprocess.run([str(binary)], capture_output=True, text=True, check=False)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)

    def test_workflow_candidate_is_explicitly_opt_in(self):
        workflow = (ROOT / ".github/workflows/build-a840v2.yml").read_text(encoding="utf-8")
        common = (ROOT / "patches/common/apply_common.sh").read_text(encoding="utf-8")
        self.assertIn("a840_gmem_lifetime_alias:", workflow)
        self.assertIn("A840_GMEM_LIFETIME_ALIAS", common)
        self.assertIn("default: false", workflow)


if __name__ == "__main__":
    unittest.main(verbosity=2)
