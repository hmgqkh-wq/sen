#!/usr/bin/env python3
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
APP = ROOT / "performance/a840-forge/android-lab/app"


class A840AndroidLabLoaderTests(unittest.TestCase):

    def test_spirv_16_probes_require_vulkan_13(self):
        cpp=(APP/"src/main/cpp/a840_vulkan_lab.cpp").read_text()
        workflow=(ROOT/".github/workflows/a840-shader-lab.yml").read_text()
        self.assertIn("app.apiVersion = VK_API_VERSION_1_3;",cpp)
        self.assertIn("VK_VERSION_MINOR(ctx.properties.apiVersion) < 3",cpp)
        self.assertIn("--target spirv-unknown-vulkan1.3",workflow)
        self.assertIn("spirv-val --target-env vulkan1.3",workflow)

    def test_native_loader_is_not_linked_to_system_vulkan(self):
        cmake=(APP/"src/main/cpp/CMakeLists.txt").read_text()
        cpp=(APP/"src/main/cpp/a840_vulkan_lab.cpp").read_text()
        self.assertNotIn("find_library(VULKAN_LIB",cmake)
        self.assertNotIn("${VULKAN_LIB}",cmake)
        self.assertIn("VK_NO_PROTOTYPES",cpp)
        self.assertIn("adrenotools_open_libvulkan",cpp)
        self.assertIn("ADRENOTOOLS_DRIVER_CUSTOM",cpp)
        self.assertIn("vkGetInstanceProcAddr",cpp)
        self.assertIn("vkGetDeviceProcAddr",cpp)

    def test_turnip_is_fail_closed_and_identified(self):
        cpp=(APP/"src/main/cpp/a840_vulkan_lab.cpp").read_text()
        java=(APP/"src/main/java/org/a840forge/lab/MainActivity.java").read_text()
        self.assertIn("Benchmark aborted to prevent a false Turnip result",cpp)
        self.assertIn("ctx.turnip_detected=ctx.use_turnip",cpp)
        self.assertIn("custom_driver_sha256",cpp)
        self.assertIn("adrenotools_custom_driver",cpp)
        self.assertIn("a840-ondevice-vulkan-lab-v5",cpp)
        self.assertIn("Use imported Turnip",java)
        self.assertIn("Use Qualcomm system driver",java)

    def test_import_uses_saf_and_private_storage(self):
        java=(APP/"src/main/java/org/a840forge/lab/MainActivity.java").read_text()
        manifest=(APP/"src/main/AndroidManifest.xml").read_text()
        self.assertIn("Intent.ACTION_OPEN_DOCUMENT",java)
        self.assertIn("ZipInputStream",java)
        self.assertIn('new File(getFilesDir(),"gpu-drivers")',java)
        self.assertIn("validateAarch64Elf",java)
        self.assertIn('android:extractNativeLibs="true"',manifest)
        self.assertNotIn("READ_EXTERNAL_STORAGE",manifest)

    def test_reduced_load_diagnostic_and_crash_checkpoints(self):
        cpp=(APP/"src/main/cpp/a840_vulkan_lab.cpp").read_text()
        java=(APP/"src/main/java/org/a840forge/lab/MainActivity.java").read_text()
        self.assertIn("kElementCount = 8192",cpp)
        self.assertIn("kWarmupRuns = 2",cpp)
        self.assertIn("kMeasuredRuns = 12",cpp)
        self.assertIn('write_progress("first_dispatch_complete"',cpp)
        self.assertIn('write_progress("context_teardown"',cpp)
        self.assertIn("g_last_stage",cpp)
        self.assertIn("Last saved report / crash checkpoint",java)
        self.assertIn("ByteArrayOutputStream",java)

    def test_post_device_creation_operations_have_crash_boundaries(self):
        cpp=(APP/"src/main/cpp/a840_vulkan_lab.cpp").read_text()
        stages = (
            "get_device_queue_begin",
            "get_device_queue_ready",
            "descriptor_set_layout_create_begin",
            "descriptor_set_layout_ready",
            "pipeline_layout_create_begin",
            "pipeline_layout_ready",
            "descriptor_pool_create_begin",
            "descriptor_pool_ready",
            "command_pool_create_begin",
            "command_pool_ready",
            "device_limit_check_begin",
        )
        for stage in stages:
            with self.subTest(stage=stage):
                self.assertIn(f'write_progress("{stage}"', cpp)
        self.assertIn("record_vk_failure(#call, vk_result__)", cpp)
        self.assertIn('"vulkan_call_failed"', cpp)
        self.assertIn("persist_report(g_progress_report_path, report.str())", cpp)
        self.assertIn("std::rename(temp_path.c_str(), path.c_str())", cpp)
        self.assertIn("::fsync(fd)", cpp)

    def test_adrenotools_hook_dsos_are_packaged(self):
        cmake=(APP/"src/main/cpp/CMakeLists.txt").read_text()
        gradle=(APP/"build.gradle").read_text()
        workflow=(ROOT/".github/workflows/a840-shader-lab.yml").read_text()
        self.assertIn("A840_JNI_LIBS_DIR",cmake)
        self.assertIn("main_hook file_redirect_hook gsl_alloc_hook",cmake)
        self.assertIn("generated/jniLibs",gradle)
        self.assertIn("useLegacyPackaging = true",gradle)
        self.assertIn("8fae8ce254dfc1344527e05301e43f37dea2df80",workflow)
        self.assertIn("submodule update --init --recursive",workflow)


if __name__=="__main__":
    unittest.main()
