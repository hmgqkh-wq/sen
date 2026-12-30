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

CPP_PREFIX = r"""#include <algorithm>
#include <cassert>
#include <cstdint>
#define MIN2(a,b) ((a) < (b) ? (a) : (b))
#define MAX2(a,b) ((a) > (b) ? (a) : (b))
struct tu_gmem_alloc { uint32_t gmem_offset, cpp, first_subpass, last_subpass; };
"""

CPP_MAIN = r"""
int main() {
  tu_gmem_alloc slots[8]{};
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
    def test_patch_source_anchors_match_reviewed_pinned_mesa(self):
        workflow_path = ROOT / ".github/workflows/build-a840v2.yml"
        common_path = ROOT / "patches/common/apply_common.sh"
        workflow = workflow_path.read_text(encoding="utf-8")
        common = common_path.read_text(encoding="utf-8")
        self.assertIn("a840_gmem_lifetime_alias:", workflow)
        self.assertIn("A840_GMEM_LIFETIME_ALIAS", common)
        self.assertIn("optimize_a840_gmem_lifetime.py", common)

    def test_cpp_allocator_lifetime_overlap_best_fit_and_fallback(self):
        compiler = shutil.which("c++") or shutil.which("g++") or shutil.which("clang++")
        if not compiler:
            self.skipTest("no C++ compiler is available")
        code = CPP_PREFIX + MODULE.NEW_ALLOCATOR + CPP_MAIN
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
        self.assertIn("default: false", workflow)
        self.assertIn("A840_GMEM_LIFETIME_ALIAS", workflow)


if __name__ == "__main__":
    unittest.main(verbosity=2)
