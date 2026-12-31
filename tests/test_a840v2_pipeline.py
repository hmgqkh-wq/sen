from __future__ import annotations

import hashlib
import json
import re
import unittest
from pathlib import Path

from patches.a840.apply_variant import scope_a840_concurrent_binning_block

ROOT = Path(__file__).resolve().parents[1]
MANIFEST_PATH = ROOT / "patches/a840/rebased/manifest.json"


class A840v2PipelineTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.manifest = json.loads(MANIFEST_PATH.read_text())

    def test_pinned_source_hashes_are_consistent(self):
        expected_commit = "6bdce2d3e53f35b3bed209688bffe83c0757b272"
        expected_sha = "fd128d8bd7de88aca83ef914c581004f27774eba5a37cce20333f18204ca71d8"
        self.assertEqual(self.manifest["mesa_commit"], expected_commit)
        self.assertEqual(self.manifest["mesa_source_sha256"], expected_sha)
        self.assertEqual((ROOT / "MESA_SOURCE_COMMIT.txt").read_text().strip(), expected_commit)

    def test_a840_source_pin_is_independent_of_upstream_watcher_state(self):
        guarded_files = (
            ROOT / ".github/workflows/build-a840v2.yml",
            ROOT / ".github/workflows/build-a840v2-candidate-matrix.yml",
            ROOT / "build_turnip_a840.sh",
            ROOT / "patches/a840/apply_variant.py",
        )
        for path in guarded_files:
            text = path.read_text()
            self.assertNotIn("mesa_hash.txt", text, path.name)
            self.assertIn("MESA_SOURCE_COMMIT.txt", text, path.name)

        watcher = (ROOT / ".github/workflows/mesa-watcher.yml").read_text()
        self.assertIn('HASH_FILE="mesa_hash.txt"', watcher)

    def test_every_variant_patch_hash_and_size_matches_manifest(self):
        self.assertEqual(
            set(self.manifest["variants"]),
            {
                "upstream-minimal",
                "gen8-core",
                "gen8-mesh-wave32",
                "gen8-mesh-wave32-hangfixes",
                "gen8-no-vbo",
                "gen8-no-shuffle",
                "gen8-full",
                "gen8-universal-plus",
            },
        )
        for name, entry in self.manifest["variants"].items():
            patch_path = ROOT / entry["patch"]
            content = patch_path.read_bytes()
            self.assertEqual(len(content), entry["size"], name)
            self.assertEqual(hashlib.sha256(content).hexdigest(), entry["sha256"], name)
            self.assertIsInstance(entry["applied_checks"], dict)
            self.assertTrue(entry["applied_checks"]["double_threadsize_off"], name)
        self.assertEqual((ROOT / self.manifest["variants"]["upstream-minimal"]["patch"]).stat().st_size, 0)

    def test_universal_plus_patch_is_pinned_and_contains_driver_level_changes(self):
        entry = self.manifest["variants"]["gen8-universal-plus"]
        patch_path = ROOT / entry["patch"]
        self.assertEqual(patch_path.stat().st_size, entry["size"])
        self.assertEqual(hashlib.sha256(patch_path.read_bytes()).hexdigest(), entry["sha256"])
        for feature in (
            "suspended_chain_flush",
            "serialized_retained_nir",
            "cs_bo_reclaim",
            "pipeline_layout_slots",
            "a2_alpha_fixup",
            "device_local_only_memory",
            "descriptor_heap",
            "descriptor_heap_64byte_guard",
            "mesh_embedded_samplers",
            "a840_concurrent_binning_optin",
        ):
            self.assertIs(entry["applied_checks"][feature], True, feature)

    def test_a840_concurrent_binning_is_explicit_opt_in_only(self):
        patch = (ROOT / "patches/a840/rebased/gen8-universal-plus.patch").read_text()
        self.assertIn('os_get_option("TU_A840_CONCURRENT_BINNING")', patch)
        self.assertIn('strcmp(a840_concurrent_binning, "1") == 0', patch)
        self.assertIn('device->dev_id.chip_id == 0xffff44050A31', patch)
        self.assertIn('is_kgsl(instance)', patch)

    def test_a840_concurrent_binning_block_isolated_from_goto_scope(self):
        unscoped = (
            '   /*\n'
            '    * Concurrent binning remains disabled by the conservative A8xx default.\n'
            '    * On the exact Adreno 840 KGSL device, allow an explicit opt-in so it can\n'
            '    * be benchmarked without changing behavior on other GPUs or by default.\n'
            '    * Set TU_A840_CONCURRENT_BINNING=1 to enable this experimental path.\n'
            '    */\n'
            '   const char *a840_concurrent_binning = os_get_option("TU_A840_CONCURRENT_BINNING");\n'
            '   if (device->dev_id.chip_id == 0xffff44050A31 && is_kgsl(instance) &&\n'
            '       a840_concurrent_binning && strcmp(a840_concurrent_binning, "1") == 0)\n'
            '      instance->drirc.perf.allow_concurrent_binning = true;\n'
        )
        fixed = scope_a840_concurrent_binning_block(unscoped)
        self.assertIn('   {\n      /*\n', fixed)
        self.assertIn('      const char *a840_concurrent_binning =', fixed)
        self.assertIn('   }\n', fixed)
        self.assertEqual(scope_a840_concurrent_binning_block(fixed), fixed)
        with self.assertRaises(SystemExit):
            scope_a840_concurrent_binning_block("no matching block here\n")

    def test_a840_profile_rejects_double_threadsize_true(self):
        text = (ROOT / "patches/a840v2_profile.py").read_text()
        self.assertIn('supports_double_threadsize = False,', text)
        self.assertIn('supports_double_threadsize = True,', text)
        self.assertIn("unsafe supports_double_threadsize=True detected", text)

    def test_variant_applier_fails_closed_and_uses_zero_fuzz(self):
        text = (ROOT / "patches/a840/apply_variant.py").read_text()
        self.assertIn('"--fuzz=0"', text)
        self.assertIn('"--forward"', text)
        self.assertIn("patch rejects or backup files exist", text)
        self.assertIn("patch SHA-256 mismatch", text)
        self.assertIn("scope_a840_concurrent_binning_block(source)", text)
        self.assertIn('if variant == "gen8-universal-plus":', text)
        self.assertIn("feature", text)

    def test_common_and_build_dispatch_preserve_non_a840_pipeline(self):
        build = (ROOT / "build_turnip.sh").read_text()
        common = (ROOT / "patches/common/apply_common.sh").read_text()
        self.assertIn('A840V2_SAFE_PIPELINE:-0', build)
        self.assertIn("build_turnip_legacy.sh", build)
        self.assertIn('A840V2_SAFE_PIPELINE:-0', common)
        self.assertIn("apply_common_legacy.sh", common)
        self.assertTrue((ROOT / "build_turnip_legacy.sh").is_file())
        self.assertTrue((ROOT / "patches/common/apply_common_legacy.sh").is_file())

    def test_safe_build_has_no_permissive_patch_continue_or_synthetic_git_commit(self):
        text = (ROOT / "build_turnip_a840.sh").read_text()
        self.assertNotIn("git init", text)
        self.assertNotIn("|| echo", text)
        self.assertIn("MESA_GIT_SHA1_OVERRIDE", text)
        self.assertIn('ANDROID_API="${ANDROID_API:-34}"', text)
        self.assertEqual(text.count('-Dplatform-sdk-version="$ANDROID_PLATFORM_SDK"'), 1)
        self.assertIn('ANDROID_PLATFORM_SDK="${ANDROID_PLATFORM_SDK:-36}"', text)
        self.assertIn("apply_common.sh", text)
        self.assertIn('"$NDK_BIN/ld.lld"', text)

    def test_workflow_reconstructs_split_source_and_verifies_ndk(self):
        text = (ROOT / ".github/workflows/build-a840v2.yml").read_text()
        self.assertIn("workflow_dispatch:", text)
        self.assertIn("python3 rebuild_mesa_source.py", text)
        self.assertIn("sha256sum --check", text)
        self.assertIn("sha1sum --check", text)
        self.assertIn("A840_VARIANT", text)
        self.assertIn("actions/upload-artifact@v4", text)
        self.assertIn("  push:\n    branches:\n      - A8xx", text)
        self.assertIn("github.event_name == 'push' && 'gen8-universal-plus' || inputs.variant", text)
        self.assertIn("github.event_name == 'push' && 'true' || inputs.a840_gmem_maximize", text)
        self.assertIn("Snapshot patched A840 source for reproducible review", text)

    def test_all_build_scripts_have_shebangs_and_shell_mode(self):
        for name in ("build_turnip.sh", "build_turnip_legacy.sh", "build_turnip_a840.sh"):
            text = (ROOT / name).read_text()
            self.assertTrue(text.startswith("#!"), name)

    def test_universal_profile_uses_pinned_static_zstd_and_shader_cache_without_lto(self):
        build = (ROOT / "build_turnip_a840.sh").read_text()
        packager = (ROOT / "scripts/package_a840_driver.py").read_text()
        self.assertIn('BUILD_PROFILE="a840-universal-zstd1.6.0-shadercache-no-lto-no-cli-no-lz4-v4"', build)
        self.assertIn('ZSTD_VERSION="1.6.0"', build)
        self.assertIn('--force-fallback-for=libzstd', build)
        self.assertIn('-Dshader-cache=enabled', build)
        self.assertIn('-Dshader-cache-default=true', build)
        self.assertIn('-Db_lto=false', build)
        self.assertNotIn('-Db_lto=true', build)
        self.assertNotIn('-Db_lto_mode=thin', build)
        self.assertNotIn('-flto=thin', build)
        self.assertIn("if grep -q -- '-flto' \"$BUILD_DIR/build.ninja\";", build)
        self.assertIn('-Dzstd=enabled', build)
        self.assertIn('-Dzstd:default_library=static', build)
        self.assertIn('-Dzstd:bin_programs=false', build)
        self.assertIn('-Dzstd:lz4=disabled', build)
        self.assertIn("Zstandard CLI programs were enabled", build)
        self.assertIn("Zstandard LZ4 integration is enabled", build)
        self.assertIn("-DHAVE_ZSTD", build)
        self.assertIn("-DENABLE_SHADER_CACHE", build)
        self.assertIn("libzstd.a", build)
        self.assertIn("static-aarch64-subproject", packager)
        self.assertIn("Zstandard 1.6.0", packager)
        self.assertIn('"lto_enabled": False', packager)
        self.assertIn('"lto_mode": "disabled"', packager)

    def test_cache_identity_includes_runtime_build_configuration(self):
        build = (ROOT / "build_turnip_a840.sh").read_text()
        packager = (ROOT / "scripts/package_a840_driver.py").read_text()
        self.assertIn('zstd=%s:shader-cache=enabled:static-zstd=1:lto=disabled:programs=disabled:lz4=disabled', build)
        self.assertIn('zstd={args.zstd_version}:shader-cache=enabled:static-zstd=1:lto=disabled:programs=disabled:lz4=disabled', packager)
        self.assertIn('unknown or unreviewed A840 build profile', packager)

    def test_packager_rejects_dynamic_zstd_runtime_dependency(self):
        packager = (ROOT / "scripts/package_a840_driver.py").read_text()
        self.assertIn(r"libzstd\.so", packager)
        self.assertIn("Zstandard must be statically linked", packager)



    def test_experiment_profiles_are_isolated_and_part_of_cache_identity(self):
        common = (ROOT / "patches/common/apply_common.sh").read_text()
        build = (ROOT / "build_turnip_a840.sh").read_text()
        workflow = (ROOT / ".github/workflows/build-a840v2.yml").read_text()

        for profile in ("baseline", "compute", "graphics", "full"):
            self.assertIn(profile, common)
            self.assertIn(profile, build)
            self.assertIn(profile, workflow)

        self.assertIn("A840_EXPERIMENT_PROFILE", common)
        self.assertIn('if [[ "$A840_EXPERIMENT_PROFILE" == "compute" || "$A840_EXPERIMENT_PROFILE" == "full" ]]; then', common)
        self.assertIn('if [[ "$A840_EXPERIMENT_PROFILE" == "graphics" || "$A840_EXPERIMENT_PROFILE" == "full" ]]; then', common)
        self.assertIn("experiment_profile = sys.argv[3]", build)
        self.assertIn("experiment=%s:zstd=%s", build)
        self.assertIn("A840_EXPERIMENT_PROFILE:", workflow)
        self.assertIn("inputs.a840_experiment_profile", workflow)
        self.assertIn("A840_GMEM_MAXIMIZE requires graphics or full", common)

    def test_rust_gpu_shader_lab_is_pinned_and_validator_gated(self):
        shader_dir = ROOT / "performance/a840-forge/shader-lab"
        cargo = (shader_dir / "Cargo.toml").read_text()
        source = (shader_dir / "src/lib.rs").read_text()
        workflow = (ROOT / ".github/workflows/a840-shader-lab.yml").read_text()

        self.assertIn("62401280ab4b512c734ad1aceee7553385e17418", cargo)
        self.assertIn('channel = "nightly-2026-08-15"', (shader_dir / "rust-toolchain.toml").read_text())
        for entry in ("affine_lsr_probe", "divergent_loop_probe", "memory_stride_probe", "shared_reduce_probe"):
            self.assertIn(entry, source)
        self.assertIn("spirv-val --target-env vulkan1.3", workflow)
        self.assertIn("actions/upload-artifact@v4", workflow)

    def test_paired_autotune_evaluator_requires_repeated_controlled_runs(self):
        evaluator = (ROOT / "performance/a840-forge/a840_autotune.py").read_text()
        tests = (ROOT / "tests/test_a840_autotune.py").read_text()
        self.assertIn("MIN_RUNS = 3", evaluator)
        self.assertIn("MIN_FRAMES = 60", evaluator)
        self.assertIn("upper_confidence_bound", evaluator)
        self.assertIn("launch environments differ outside --allow-env-diff", evaluator)
        self.assertIn("test_paired_evaluation_detects_repeatable_gpu_and_frame_gain", tests)



    def test_packager_records_and_validates_experiment_profile(self):
        packager = (ROOT / "scripts/package_a840_driver.py").read_text()
        build = (ROOT / "build_turnip_a840.sh").read_text()
        for profile in ("baseline", "compute", "graphics", "full"):
            self.assertIn(profile, packager)
            self.assertIn(profile, build)
        self.assertIn('--experiment-profile "$A840_EXPERIMENT_PROFILE"', build)
        self.assertIn('"experiment_profile": args.experiment_profile', packager)
        self.assertIn("experiment={args.experiment_profile}", packager)


    def test_spirv_profile_extracts_static_shader_genome_without_hardware_claims(self):
        profiler = (ROOT / "performance/a840-forge/spirv_profile.py").read_text()
        tests = (ROOT / "tests/test_a840_spirv_profile.py").read_text()
        workflow = (ROOT / ".github/workflows/a840-shader-lab.yml").read_text()
        self.assertIn("a840-spirv-genome-v1", profiler)
        self.assertIn("Static SPIR-V structure only", profiler)
        self.assertIn("spirv_profile.py", workflow)
        self.assertIn("test_extracts_entrypoint_workgroup_and_static_cost_features", tests)


    def test_android_lab_reports_driver_provenance_and_gpu_timestamps(self):
        android_root = ROOT / "performance/a840-forge/android-lab"
        native = (android_root / "app/src/main/cpp/a840_vulkan_lab.cpp").read_text()
        workflow = (ROOT / ".github/workflows/a840-shader-lab.yml").read_text()
        assets = (ROOT / "performance/a840-forge/prepare_a840_shader_assets.py").read_text()

        self.assertIn("VK_QUERY_TYPE_TIMESTAMP", native)
        self.assertIn("timestamp_compute_graphics_supported", native)
        self.assertIn("timestamp_valid_bits", native)
        self.assertIn("turnip_detected", native)
        self.assertIn("CPU reference validation failed", native)
        self.assertIn("prepare_a840_shader_assets.py", workflow)
        self.assertIn("package-android-app:", workflow)
        self.assertIn("gradle --no-daemon --stacktrace", workflow)
        self.assertIn("REQUIRED_ENTRY_POINTS", assets)


    def test_android_lab_ab_evaluator_guards_turnip_provenance(self):
        evaluator = (ROOT / "performance/a840-forge/a840_android_ab.py").read_text()
        tests = (ROOT / "tests/test_a840_android_ab.py").read_text()
        self.assertIn("validated_turnip_gpu_gain", evaluator)
        self.assertIn("system_driver_only", evaluator)
        self.assertIn("thermal states differ", evaluator)
        self.assertIn("baseline_pipeline_build_median_ms", evaluator)
        self.assertIn("candidate_host_submit_wait_median_ms", evaluator)
        self.assertIn("test_non_turnip_system_driver_is_never_attributed_to_forge", tests)

if __name__ == "__main__":
    unittest.main()
