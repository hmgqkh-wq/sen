from __future__ import annotations

import importlib.util
import json
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "performance/a840-forge/a840_android_ab.py"
SPEC = importlib.util.spec_from_file_location("a840_android_ab", SCRIPT)
MODULE = importlib.util.module_from_spec(SPEC)
assert SPEC and SPEC.loader
SPEC.loader.exec_module(MODULE)


def make_report(*, driver_name="Turnip", turnip=True, thermal=0, thermal_end=None, scale=1.0):
    results = []
    specs = (
        ("affine_lsr_probe", 1),
        ("divergent_loop_probe", 1),
        ("memory_stride_probe", 1),
        ("memory_stride_probe", 4),
        ("memory_stride_probe", 16),
        ("shared_reduce_probe", 1),
    )
    for shader, stride in specs:
        base = 0.20 + stride * 0.002
        input_elements = 65536 * stride if shader == "memory_stride_probe" else 65536
        output_elements = 1024 if shader == "shared_reduce_probe" else 65536
        results.append({
            "shader": shader,
            "workgroup_size": [64, 1, 1],
            "workgroups": 1024,
            "stride": stride,
            "input_elements": input_elements,
            "output_elements": output_elements,
            "input_bytes": input_elements * 4,
            "output_bytes": output_elements * 4,
            "correctness_checks": output_elements,
            "pipeline_build_ms": 1.1 * scale,
            "gpu_time_ms": {"min": base * 0.8 * scale, "p50": base * scale, "p95": base * 1.1 * scale},
            "host_submit_wait_p50_ms": base * 1.5 * scale,
            "correctness": "pass",
        })
    return {
        "schema": "a840-ondevice-vulkan-lab-v5",
        "target": {
            "expected_gpu": "Adreno 840",
            "device_name": "Adreno (TM) 840",
            "vendor_id": 20803,
            "vulkan_device_id": 1234,
            "vulkan_api": "1.4.370",
            "driver_name": driver_name,
            "driver_info": "Mesa test build",
            "driver_id": 13 if turnip else 0,
            "turnip_detected": turnip,
            "loader_source": "adrenotools_custom_driver" if turnip else "android_system_loader",
            "requested_driver": "Mesa Turnip (custom)" if turnip else "Android system driver",
            "custom_driver_sha256": ("a" * 64) if turnip else "",
        },
        "capture": {
            "warmup_runs": 5,
            "measured_runs": 40,
            "global_invocations": 65536,
            "workgroup_size": 64,
            "timestamp_valid_bits": 64,
            "timestamp_compute_graphics_supported": True,
            "timestamp_period_ns": 1.0,
            "thermal_status_start": thermal,
            "thermal_status_end": thermal if thermal_end is None else thermal_end,
        },
        "results": results,
        "interpretation": {"status": "device_measured"},
    }


class A840AndroidABTests(unittest.TestCase):
    def _write_group(self, root: Path, prefix: str, reports: list[dict]):
        paths = []
        for i, report in enumerate(reports):
            path = root / f"{prefix}-{i}.json"
            path.write_text(json.dumps(report), encoding="utf-8")
            paths.append(path)
        return paths

    def test_repeated_turnip_candidate_gain_is_validated(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            base = self._write_group(root, "base", [make_report(scale=1.0) for _ in range(3)])
            cand = self._write_group(root, "cand", [make_report(scale=0.8) for _ in range(3)])
            result = MODULE.evaluate(base, cand, candidate_id="compute-v2", workload_id="shader-lab")
            self.assertEqual(result["decision"]["status"], "validated_turnip_gpu_gain")
            self.assertTrue(result["turnip_provenance"]["candidate_may_be_attributed_to_turnip"])
            self.assertGreater(result["aggregate"]["median_of_shader_p95_speedups"], 1.2)
            metric = result["metrics_by_shader"]["affine_lsr_probe:stride=1"]
            self.assertIn("baseline_pipeline_build_median_ms", metric)
            self.assertIn("candidate_host_submit_wait_median_ms", metric)

    def test_v5_rejects_turnip_without_custom_loader_provenance(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            baseline_reports = [make_report() for _ in range(3)]
            baseline_reports[1]["target"]["loader_source"] = "android_system_loader"
            baseline = self._write_group(root, "base", baseline_reports)
            candidate = self._write_group(root, "candidate", [make_report(scale=0.9) for _ in range(3)])
            with self.assertRaisesRegex(MODULE.AndroidABError, "AdrenoTools custom loader"):
                MODULE.evaluate(baseline, candidate, candidate_id="bad-loader", workload_id="shader-lab")

    def test_v5_rejects_malformed_custom_driver_hash(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            malformed = make_report()
            malformed["target"]["custom_driver_sha256"] = "not-a-hash"
            baseline = self._write_group(root, "base", [malformed for _ in range(3)])
            candidate = self._write_group(root, "candidate", [make_report(scale=0.9) for _ in range(3)])
            with self.assertRaisesRegex(MODULE.AndroidABError, "SHA-256"):
                MODULE.evaluate(baseline, candidate, candidate_id="bad-sha", workload_id="shader-lab")

    def test_legacy_v4_reports_remain_readable(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            legacy = make_report()
            legacy["schema"] = "a840-ondevice-vulkan-lab-v4"
            for key in ("loader_source", "requested_driver", "custom_driver_sha256"):
                legacy["target"].pop(key)
            baseline = self._write_group(root, "base", [legacy for _ in range(3)])
            candidate_reports = [dict(legacy) for _ in range(3)]
            for report in candidate_reports:
                report["target"] = dict(legacy["target"])
            candidate = self._write_group(root, "candidate", candidate_reports)
            result = MODULE.evaluate(baseline, candidate, candidate_id="legacy-v4", workload_id="shader-lab")
            self.assertEqual(result["decision"]["status"], "turnip_inconclusive")
            self.assertEqual(result["schema"], "a840-android-lab-ab-v5")

    def test_non_turnip_system_driver_is_never_attributed_to_forge(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            base = self._write_group(root, "base", [make_report(driver_name="Turnip") for _ in range(3)])
            cand = self._write_group(root, "cand", [make_report(driver_name="Qualcomm", turnip=False, scale=0.5) for _ in range(3)])
            result = MODULE.evaluate(base, cand, candidate_id="system", workload_id="shader-lab")
            self.assertEqual(result["decision"]["status"], "mixed_driver_provenance")
            self.assertFalse(result["turnip_provenance"]["candidate_may_be_attributed_to_turnip"])

    def test_system_driver_only_requires_both_sides_to_be_non_turnip(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            base = self._write_group(root, "base", [
                make_report(driver_name="Qualcomm", turnip=False) for _ in range(3)
            ])
            cand = self._write_group(root, "cand", [
                make_report(driver_name="Qualcomm", turnip=False, scale=0.8) for _ in range(3)
            ])
            result = MODULE.evaluate(base, cand, candidate_id="system", workload_id="shader-lab")
            self.assertEqual(result["decision"]["status"], "system_driver_only")
            self.assertFalse(result["turnip_provenance"]["candidate_may_be_attributed_to_turnip"])

    def test_rejects_turnip_candidate_against_system_driver_baseline(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            base = self._write_group(root, "base", [
                make_report(driver_name="Qualcomm", turnip=False) for _ in range(3)
            ])
            cand = self._write_group(root, "cand", [make_report(scale=0.5) for _ in range(3)])
            result = MODULE.evaluate(base, cand, candidate_id="turnip", workload_id="shader-lab")
            self.assertEqual(result["decision"]["status"], "mixed_driver_provenance")
            self.assertFalse(result["turnip_provenance"]["candidate_may_be_attributed_to_turnip"])

    def test_rejects_driver_family_mismatch_between_turnip_builds(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            base = self._write_group(root, "base", [make_report() for _ in range(3)])
            candidate_reports = [
                make_report(driver_name="Turnip Experimental", turnip=True, scale=0.8)
                for _ in range(3)
            ]
            candidate = self._write_group(root, "candidate", candidate_reports)
            result = MODULE.evaluate(base, candidate, candidate_id="other-family", workload_id="shader-lab")
            self.assertEqual(result["decision"]["status"], "driver_family_mismatch")
            self.assertFalse(result["turnip_provenance"]["candidate_may_be_attributed_to_turnip"])

    def test_rejects_thermal_drift_during_a_capture(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            base = self._write_group(root, "base", [
                make_report(thermal_end=2) for _ in range(3)
            ])
            candidate = self._write_group(root, "candidate", [
                make_report(thermal_end=2) for _ in range(3)
            ])
            with self.assertRaisesRegex(MODULE.AndroidABError, "thermal state changed too much during capture"):
                MODULE.evaluate(base, candidate, candidate_id="thermal-drift", workload_id="shader-lab")

    def test_rejects_incorrect_output_and_thermal_mismatch(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            base_reports = [make_report() for _ in range(3)]
            bad = make_report()
            bad["results"][0]["correctness"] = "fail"
            cand_reports = [make_report(), bad, make_report()]
            base = self._write_group(root, "base", base_reports)
            cand = self._write_group(root, "cand", cand_reports)
            with self.assertRaisesRegex(MODULE.AndroidABError, "did not pass CPU correctness"):
                MODULE.evaluate(base, cand, candidate_id="bad", workload_id="shader-lab")

            cand_reports = [make_report(thermal=4) for _ in range(3)]
            cand = self._write_group(root, "hot", cand_reports)
            with self.assertRaisesRegex(MODULE.AndroidABError, "thermal states differ"):
                MODULE.evaluate(base, cand, candidate_id="hot", workload_id="shader-lab")

    def test_rejects_device_and_capture_configuration_mismatch(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            base = self._write_group(root, "base", [make_report() for _ in range(3)])
            changed = make_report()
            changed["target"]["vulkan_device_id"] = 5678
            cand = self._write_group(root, "cand", [changed for _ in range(3)])
            with self.assertRaisesRegex(MODULE.AndroidABError, "device mismatch"):
                MODULE.evaluate(base, cand, candidate_id="other-device", workload_id="shader-lab")


    def test_a840_android_ab_rejects_buffer_shape_mismatch(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            base = self._write_group(root, "base", [make_report() for _ in range(3)])
            changed = make_report()
            memory_stride_four = changed["results"][3]
            memory_stride_four["input_elements"] = 65536
            memory_stride_four["input_bytes"] = 65536 * 4
            candidate = self._write_group(root, "candidate", [changed for _ in range(3)])
            with self.assertRaisesRegex(MODULE.AndroidABError, "expected input_elements=262144"):
                MODULE.evaluate(base, candidate, candidate_id="bad-stride-buffer", workload_id="shader-lab")

    def test_rejects_missing_probe_even_when_both_groups_match(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            incomplete = make_report()
            incomplete["results"].pop()
            base = self._write_group(root, "base", [incomplete for _ in range(3)])
            candidate = self._write_group(root, "candidate", [incomplete for _ in range(3)])
            with self.assertRaisesRegex(MODULE.AndroidABError, "probe set mismatch"):
                MODULE.evaluate(base, candidate, candidate_id="missing-probe", workload_id="shader-lab")

    def test_rejects_consistently_wrong_strided_geometry(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            malformed = make_report()
            memory_stride_four = malformed["results"][3]
            memory_stride_four["input_elements"] = 65536
            memory_stride_four["input_bytes"] = 65536 * 4
            base = self._write_group(root, "base", [malformed for _ in range(3)])
            candidate = self._write_group(root, "candidate", [malformed for _ in range(3)])
            with self.assertRaisesRegex(MODULE.AndroidABError, "expected input_elements=262144"):
                MODULE.evaluate(base, candidate, candidate_id="wrong-stride-shape", workload_id="shader-lab")

    def test_android_lab_allocates_full_input_span_for_strided_reads(self):
        native = (
            ROOT / "performance/a840-forge/android-lab/app/src/main/cpp/a840_vulkan_lab.cpp"
        ).read_text(encoding="utf-8")
        self.assertIn("static_cast<uint64_t>(kElementCount) * stride", native)
        self.assertIn("if (source >= input_elements) return false;", native)
        self.assertIn("input_elements", native)
        self.assertIn("input_bytes", native)

    def test_android_ab_requires_exhaustive_output_validation(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            baseline = self._write_group(root, "base", [make_report() for _ in range(3)])
            reports = [make_report() for _ in range(3)]
            reports[0]["results"][0]["correctness_checks"] = 8
            candidate = self._write_group(root, "candidate", reports)
            with self.assertRaisesRegex(MODULE.AndroidABError, "did not validate every output element"):
                MODULE.evaluate(baseline, candidate, candidate_id="partial-check", workload_id="shader-lab")

    def test_android_lab_checks_every_output_element(self):
        native = (
            ROOT / "performance/a840-forge/android-lab/app/src/main/cpp/a840_vulkan_lab.cpp"
        ).read_text(encoding="utf-8")
        self.assertNotIn("const std::array<uint32_t, 8> sample", native)
        self.assertIn("for (uint32_t i = 0; i < kElementCount; ++i)", native)
        self.assertIn("for (uint32_t group = 0; group < groups; ++group)", native)
        self.assertIn("correctness_checks", native)

    def test_android_lab_uses_selected_dynamic_vulkan_loader(self):
        cmake_path = ROOT / "performance/a840-forge/android-lab/app/src/main/cpp/CMakeLists.txt"
        cpp_path = ROOT / "performance/a840-forge/android-lab/app/src/main/cpp/a840_vulkan_lab.cpp"
        cmake = cmake_path.read_text(encoding="utf-8")
        native = cpp_path.read_text(encoding="utf-8")
        self.assertNotIn("find_library(VULKAN_LIB vulkan REQUIRED)", cmake)
        self.assertIn("find_library(LOG_LIB log REQUIRED)", cmake)
        self.assertIn("find_library(ANDROID_LIB android REQUIRED)", cmake)
        self.assertIn(
            "target_link_libraries(a840lab PRIVATE adrenotools ${LOG_LIB} ${ANDROID_LIB} ${CMAKE_DL_LIBS})",
            cmake,
        )
        self.assertIn("VK_NO_PROTOTYPES", native)
        self.assertIn("adrenotools_open_libvulkan", native)
        self.assertIn("ADRENOTOOLS_DRIVER_CUSTOM", native)
        self.assertIn("vkGetInstanceProcAddr", native)
        self.assertIn("vkGetDeviceProcAddr", native)
        self.assertIn("A840_JNI_LIBS_DIR", cmake)
        self.assertNotIn("\\${", cmake)

    def test_shader_lab_android_sdk_setup_skips_removed_legacy_tools_package(self):
        workflow_path = ROOT / ".github/workflows/a840-shader-lab.yml"
        workflow = workflow_path.read_text(encoding="utf-8")
        self.assertIn("packages: platform-tools", workflow)
        self.assertNotIn("packages: tools platform-tools", workflow)
        self.assertIn("cargo gpu --version 2>&1 | grep -Fq '0.11.0'", workflow)
        self.assertIn("cargo install --force --git", workflow)



if __name__ == "__main__":
    unittest.main()
