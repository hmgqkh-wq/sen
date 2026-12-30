from __future__ import annotations

import importlib.util
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
MODULE_PATH = ROOT / "performance/a840-forge/apply_a840_workload_genome.py"
SPEC = importlib.util.spec_from_file_location("apply_a840_workload_genome", MODULE_PATH)
assert SPEC and SPEC.loader
MODULE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(MODULE)

SOURCE_FIXTURE = r'''struct tu_render_pass {
   uint32_t attachment_count;
   uint32_t subpass_count;
   uint32_t gmem_pixels[2];
   uint32_t gmem_bandwidth_per_pixel;
   uint32_t sysmem_bandwidth_per_pixel;
   unsigned num_views;
};
struct tu_framebuffer { uint32_t width, height, layers; };
struct tu_image { uint64_t id; };
struct tu_image_view { tu_image *image; uint32_t view_offset; };
struct tu_physical_device { struct { uint64_t chip_id; } dev_id; };
struct tu_device { tu_physical_device *physical_device; };
struct VkExtent2D { uint32_t width, height; };
struct VkRect2D { VkExtent2D extent; };
struct tu_cmd_buffer {
   tu_device *device;
   struct {
      tu_image_view **attachments;
      VkRect2D render_areas[1];
      bool per_layer_render_area;
   } state;
};
#define PACKED __attribute__((packed))
const char *os_get_option(const char *name) { return std::getenv(name); }
void mesa_logi(const char *) {}
uint64_t XXH3_64bits(const void *p, size_t n) {
   const uint8_t *b = static_cast<const uint8_t *>(p);
   uint64_t h = 1469598103934665603ull;
   for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 1099511628211ull;
   return h;
}
struct tu_autotune {
   struct rp_key {
      uint64_t hash = 0;
      rp_key(const tu_render_pass *, const tu_framebuffer *, const tu_cmd_buffer *);
   };
};
tu_autotune::rp_key::rp_key(const struct tu_render_pass *pass,
                            const struct tu_framebuffer *framebuffer,
                            const struct tu_cmd_buffer *cmd)
{
   struct PACKED packed_att_properties {
      uint64_t img_id;
      uint32_t view_offset;
      bool load;
      bool store;
      bool load_stencil;
      bool store_stencil;
   };

   auto get_hash = [&](uint32_t *data, size_t size) {
      uint32_t *ptr = data;
      *ptr++ = framebuffer->width;
      *ptr++ = framebuffer->height;
      *ptr++ = framebuffer->layers;

      for (unsigned i = 0; i < pass->attachment_count; i++) {
         assert(cmd->state.attachments[i]->image->id != 0);
         packed_att_properties props = {};
         memcpy(ptr, &props, sizeof(packed_att_properties));
         ptr += sizeof(packed_att_properties) / sizeof(uint32_t);
      }
      assert(ptr == data + size);
      return XXH3_64bits(data, size * sizeof(uint32_t));
   };

   size_t data_count = 3 + (pass->attachment_count * sizeof(packed_att_properties) / sizeof(uint32_t));
   constexpr size_t STACK_MAX_DATA_COUNT =
      3 + (5 * (sizeof(packed_att_properties) / sizeof(uint32_t))); /* in u32 units, up to 5 attachments. */
   if (data_count <= STACK_MAX_DATA_COUNT) {
      std::array<uint32_t, STACK_MAX_DATA_COUNT> arr;
      hash = get_hash(arr.data(), data_count);
   } else {
      std::vector<uint32_t> vec(data_count);
      hash = get_hash(vec.data(), vec.size());
   }
}
'''


class WorkloadGenomePatchTests(unittest.TestCase):
    def test_patch_installs_a840_guard_and_nine_context_words(self):
        patched = MODULE.patch_source(SOURCE_FIXTURE)
        self.assertIn(MODULE.MARKER, patched)
        self.assertIn('os_get_option("TU_A840_WORKLOAD_GENOME")', patched)
        self.assertIn("cmd->device->physical_device->dev_id.chip_id == 0xffff44050A31", patched)
        self.assertIn("pass->sysmem_bandwidth_per_pixel", patched)
        self.assertIn("pass->gmem_bandwidth_per_pixel", patched)
        self.assertIn("pass->gmem_pixels[0]", patched)
        self.assertIn("pass->gmem_pixels[1]", patched)
        self.assertIn("A840_GENOME_WORDS = 9", patched)
        self.assertIn("[A840-FORGE] contextual RP workload genome v1 active", patched)
        self.assertIn("for (uint32_t value : a840_genome)", patched)

    def test_patch_is_idempotent(self):
        patched = MODULE.patch_source(SOURCE_FIXTURE)
        self.assertEqual(MODULE.patch_source(patched), patched)

    def test_patch_rejects_changed_or_duplicate_anchors(self):
        with self.assertRaises(RuntimeError):
            MODULE.patch_source(SOURCE_FIXTURE.replace("framebuffer->layers", "framebuffer->height"))
        with self.assertRaises(RuntimeError):
            MODULE.patch_source(SOURCE_FIXTURE + SOURCE_FIXTURE)

    def test_build_hook_calls_patch_only_for_universal_plus(self):
        common = (ROOT / "patches/common/apply_common.sh").read_text(encoding="utf-8")
        self.assertEqual(common.count("apply_a840_workload_genome.py"), 1)
        self.assertIn('if [[ "$A840_VARIANT" == "gen8-universal-plus" ]]; then', common)

    def test_other_gpu_and_default_runtime_keep_upstream_key(self):
        patched = MODULE.patch_source(SOURCE_FIXTURE)
        self.assertIn("a840_workload_genome_requested &&", patched)
        self.assertIn("cmd->device->physical_device->dev_id.chip_id == 0xffff44050A31", patched)
        self.assertIn("if (use_a840_workload_genome)", patched)

    def test_patched_cpp_compiles_and_hashes_render_area_only_on_a840(self):
        compiler = shutil.which("c++") or shutil.which("g++") or shutil.which("clang++")
        if not compiler:
            self.skipTest("no C++ compiler is available")
        preamble = """#include <array>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <vector>
"""
        main = r'''
int main(int argc, char **argv) {
   if (argc > 1)
      setenv("TU_A840_WORKLOAD_GENOME", "1", 1);
   else
      unsetenv("TU_A840_WORKLOAD_GENOME");
   tu_physical_device physical{};
   tu_device device{&physical};
   tu_cmd_buffer cmd{};
   cmd.device = &device;
   cmd.state.render_areas[0].extent = {100, 100};
   tu_render_pass pass{0, 2, {131072, 65536}, 32, 64, 1};
   tu_framebuffer fb{1920, 1080, 1};
   physical.dev_id.chip_id = 0xffff44050A31ull;
   tu_autotune::rp_key a(&pass, &fb, &cmd);
   cmd.state.render_areas[0].extent = {300, 100};
   tu_autotune::rp_key b(&pass, &fb, &cmd);
   if (argc > 1)
      assert(a.hash != b.hash);
   else
      assert(a.hash == b.hash);

   physical.dev_id.chip_id = 0xffff44050A30ull;
   cmd.state.render_areas[0].extent = {100, 100};
   tu_autotune::rp_key c(&pass, &fb, &cmd);
   cmd.state.render_areas[0].extent = {300, 100};
   tu_autotune::rp_key d(&pass, &fb, &cmd);
   assert(c.hash == d.hash);
   return 0;
}
'''
        code = preamble + MODULE.patch_source(SOURCE_FIXTURE) + main
        with tempfile.TemporaryDirectory(prefix="a840-genome-") as temp:
            source = Path(temp) / "genome.cc"
            binary = Path(temp) / "genome"
            source.write_text(code, encoding="utf-8")
            build = subprocess.run(
                [compiler, "-std=c++17", "-O2", "-Wall", "-Wextra", str(source), "-o", str(binary)],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(build.returncode, 0, build.stdout + build.stderr)
            for args in ([], ["enable"]):
                run = subprocess.run([str(binary), *args], capture_output=True, text=True, check=False)
                self.assertEqual(run.returncode, 0, run.stdout + run.stderr)


if __name__ == "__main__":
    unittest.main(verbosity=2)
