#!/usr/bin/env python3
"""Paired A/B evaluator for A840 FORGE Android Vulkan Lab JSON reports."""
from __future__ import annotations

import argparse
import json
import math
import random
import re
import statistics
import sys
from pathlib import Path
from typing import Any

SCHEMA = "a840-ondevice-vulkan-lab-v5"
LEGACY_SCHEMAS = frozenset({"a840-ondevice-vulkan-lab-v4"})
SUPPORTED_SCHEMAS = LEGACY_SCHEMAS | {SCHEMA}
OUTPUT_SCHEMA = "a840-android-lab-ab-v5"
MIN_RUNS = 3
BOOTSTRAP_SAMPLES = 10000


class AndroidABError(ValueError):
    pass


def _load(path: Path) -> dict[str, Any]:
    try:
        with path.open("r", encoding="utf-8") as stream:
            report = json.load(stream)
    except (OSError, json.JSONDecodeError) as exc:
        raise AndroidABError(f"{path}: cannot read JSON report: {exc}") from exc

    if not isinstance(report, dict) or report.get("schema") not in SUPPORTED_SCHEMAS:
        raise AndroidABError(
            f"{path}: expected one of {sorted(SUPPORTED_SCHEMAS)!r}"
        )
    if report.get("status") == "error" or report.get("interpretation", {}).get("status") != "device_measured":
        raise AndroidABError(f"{path}: report is not a successful device measurement")

    target = report.get("target")
    capture = report.get("capture")
    results = report.get("results")
    if not isinstance(target, dict) or not isinstance(capture, dict) or not isinstance(results, list):
        raise AndroidABError(f"{path}: missing target, capture, or results objects")
    device_name = str(target.get("device_name", "")).lower()
    if "adreno" not in device_name or "840" not in device_name:
        raise AndroidABError(f"{path}: Vulkan device is not identified as Adreno 840")

    for key in ("device_name", "vendor_id", "vulkan_device_id", "vulkan_api", "driver_name", "driver_info", "driver_id", "turnip_detected"):
        if key not in target:
            raise AndroidABError(f"{path}: target.{key} is missing")

    if report.get("schema") == SCHEMA:
        for key in ("loader_source", "requested_driver", "custom_driver_sha256"):
            if key not in target:
                raise AndroidABError(f"{path}: v5 target.{key} is missing")
        if target["turnip_detected"] is True:
            if target["loader_source"] != "adrenotools_custom_driver":
                raise AndroidABError(f"{path}: Turnip must come from the AdrenoTools custom loader")
            if target["requested_driver"] != "Mesa Turnip (custom)":
                raise AndroidABError(f"{path}: Turnip request provenance is inconsistent")
            if not isinstance(target["custom_driver_sha256"], str) or not re.fullmatch(r"[0-9a-f]{64}", target["custom_driver_sha256"]):
                raise AndroidABError(f"{path}: custom Turnip SHA-256 is missing or malformed")
        else:
            if target["loader_source"] != "android_system_loader":
                raise AndroidABError(f"{path}: non-Turnip report must identify the Android system loader")
            if target["requested_driver"] != "Android system driver":
                raise AndroidABError(f"{path}: system-driver request provenance is inconsistent")
            if target["custom_driver_sha256"] not in ("", None):
                raise AndroidABError(f"{path}: system-driver report must not claim a custom driver SHA-256")
    for key in ("warmup_runs", "measured_runs", "global_invocations", "workgroup_size", "timestamp_valid_bits", "timestamp_period_ns", "timestamp_compute_graphics_supported", "thermal_status_start", "thermal_status_end"):
        if key not in capture:
            raise AndroidABError(f"{path}: capture.{key} is missing")
    for key in ("thermal_status_start", "thermal_status_end"):
        value = capture[key]
        if isinstance(value, bool) or not isinstance(value, int) or value < -1 or value > 6:
            raise AndroidABError(f"{path}: capture.{key} must be an Android thermal status in [-1, 6]")
    if capture["timestamp_compute_graphics_supported"] is not True:
        raise AndroidABError(f"{path}: Vulkan does not advertise compute timestamp support")
    if isinstance(capture["measured_runs"], bool) or not isinstance(capture["measured_runs"], int) or capture["measured_runs"] < 10:
        raise AndroidABError(f"{path}: fewer than 10 measured GPU dispatches")
    total_invocations = capture["global_invocations"]
    local_size = capture["workgroup_size"]
    if isinstance(total_invocations, bool) or not isinstance(total_invocations, int) or total_invocations <= 0:
        raise AndroidABError(f"{path}: capture.global_invocations must be a positive integer")
    if isinstance(local_size, bool) or not isinstance(local_size, int) or local_size <= 0:
        raise AndroidABError(f"{path}: capture.workgroup_size must be a positive integer")
    expected_workgroups = (total_invocations + local_size - 1) // local_size

    expected_probe_keys = {
        ("affine_lsr_probe", 1),
        ("divergent_loop_probe", 1),
        ("memory_stride_probe", 1),
        ("memory_stride_probe", 4),
        ("memory_stride_probe", 16),
        ("shared_reduce_probe", 1),
    }

    normalized: dict[tuple[str, int], dict[str, Any]] = {}
    for index, result in enumerate(results):
        if not isinstance(result, dict):
            raise AndroidABError(f"{path}: results[{index}] is not an object")
        name = result.get("shader")
        stride = result.get("stride", 1)
        gpu = result.get("gpu_time_ms")
        if not isinstance(name, str) or not name:
            raise AndroidABError(f"{path}: results[{index}].shader is invalid")
        if isinstance(stride, bool) or not isinstance(stride, int) or stride < 1:
            raise AndroidABError(f"{path}: results[{index}].stride is invalid")
        if result.get("correctness") != "pass":
            raise AndroidABError(f"{path}: {name} stride={stride} did not pass CPU correctness")
        for field in ("input_elements", "output_elements", "input_bytes", "output_bytes", "correctness_checks"):
            value = result.get(field)
            if isinstance(value, bool) or not isinstance(value, int) or value <= 0:
                raise AndroidABError(f"{path}: {name} stride={stride} has invalid {field}")
        if result["input_bytes"] != result["input_elements"] * 4:
            raise AndroidABError(f"{path}: {name} stride={stride} input byte size does not match element count")
        if result["output_bytes"] != result["output_elements"] * 4:
            raise AndroidABError(f"{path}: {name} stride={stride} output byte size does not match element count")
        if result["correctness_checks"] != result["output_elements"]:
            raise AndroidABError(
                f"{path}: {name} stride={stride} did not validate every output element"
            )
        workgroup_size = result.get("workgroup_size")
        workgroups = result.get("workgroups")
        if not isinstance(workgroup_size, list) or len(workgroup_size) != 3 or any(not isinstance(v, int) or v <= 0 for v in workgroup_size):
            raise AndroidABError(f"{path}: {name} stride={stride} has invalid workgroup_size")
        if isinstance(workgroups, bool) or not isinstance(workgroups, int) or workgroups <= 0:
            raise AndroidABError(f"{path}: {name} stride={stride} has invalid workgroups")
        if not isinstance(gpu, dict):
            raise AndroidABError(f"{path}: {name} stride={stride} has no GPU timestamp summary")
        for metric in ("pipeline_build_ms", "host_submit_wait_p50_ms"):
            value = result.get(metric)
            if isinstance(value, bool) or not isinstance(value, (int, float)):
                raise AndroidABError(f"{path}: {name} stride={stride} missing {metric}")
            if not math.isfinite(float(value)) or float(value) < 0:
                raise AndroidABError(f"{path}: {name} stride={stride} has invalid {metric}")
        for metric in ("min", "p50", "p95"):
            value = gpu.get(metric)
            if isinstance(value, bool) or not isinstance(value, (int, float)):
                raise AndroidABError(f"{path}: {name} stride={stride} missing GPU {metric}")
            if not math.isfinite(float(value)) or float(value) <= 0:
                raise AndroidABError(f"{path}: {name} stride={stride} has invalid GPU {metric}")

        key = (name, stride)
        if key in normalized:
            raise AndroidABError(f"{path}: duplicate result {name} stride={stride}")
        normalized[key] = result

    if set(normalized) != expected_probe_keys:
        missing = sorted(expected_probe_keys - set(normalized))
        unexpected = sorted(set(normalized) - expected_probe_keys)
        raise AndroidABError(
            f"{path}: probe set mismatch; missing={missing}, unexpected={unexpected}"
        )

    for (name, stride), result in normalized.items():
        expected_input_elements = (
            total_invocations * stride if name == "memory_stride_probe"
            else total_invocations
        )
        expected_output_elements = (
            expected_workgroups if name == "shared_reduce_probe"
            else total_invocations
        )
        if result["workgroup_size"] != [local_size, 1, 1]:
            raise AndroidABError(
                f"{path}: {name} stride={stride} workgroup_size does not match capture"
            )
        if result["workgroups"] != expected_workgroups:
            raise AndroidABError(
                f"{path}: {name} stride={stride} expected {expected_workgroups} workgroups"
            )
        if result["input_elements"] != expected_input_elements:
            raise AndroidABError(
                f"{path}: {name} stride={stride} expected input_elements={expected_input_elements}"
            )
        if result["output_elements"] != expected_output_elements:
            raise AndroidABError(
                f"{path}: {name} stride={stride} expected output_elements={expected_output_elements}"
            )

    return {
        "path": path.name,
        "target": target,
        "capture": capture,
        "results": normalized,
    }


def _bootstrap(ratios: list[float], seed: int) -> dict[str, Any]:
    if not ratios:
        raise AndroidABError("empty paired ratio sample")
    rng = random.Random(seed)
    medians: list[float] = []
    for _ in range(BOOTSTRAP_SAMPLES):
        sample = [ratios[rng.randrange(len(ratios))] for _ in ratios]
        medians.append(statistics.median(sample))
    ordered = sorted(medians)

    def pct(p: float) -> float:
        idx = max(0, min(len(ordered) - 1, math.ceil(p * len(ordered)) - 1))
        return ordered[idx]

    return {
        "speedup_median": round(statistics.median(ratios), 5),
        "ci95_low": round(pct(0.025), 5),
        "ci95_high": round(pct(0.975), 5),
        "paired_speedup_ratios": [round(x, 5) for x in ratios],
        "interpretation": "baseline GPU time / candidate GPU time; >1.0 means candidate faster",
    }


def _same_target(runs: list[dict[str, Any]]) -> dict[str, Any]:
    fields = ("device_name", "vendor_id", "vulkan_device_id", "vulkan_api")
    first = runs[0]["target"]
    for run in runs[1:]:
        for field in fields:
            if run["target"].get(field) != first.get(field):
                raise AndroidABError(
                    f"device mismatch across captures at target.{field}: "
                    f"{first.get(field)!r} versus {run['target'].get(field)!r}"
                )
    return {field: first.get(field) for field in fields}


def _same_group_driver(runs: list[dict[str, Any]], label: str) -> dict[str, Any]:
    keys = (
        "driver_name", "driver_info", "driver_id", "turnip_detected",
        "loader_source", "requested_driver", "custom_driver_sha256",
    )
    first = runs[0]["target"]
    for run in runs[1:]:
        for key in keys:
            if run["target"].get(key) != first.get(key):
                raise AndroidABError(f"{label} captures changed driver identity ({key})")
    return {key: first.get(key) for key in keys}


def _check_capture_compatibility(
    baseline: list[dict[str, Any]],
    candidate: list[dict[str, Any]],
) -> None:
    fields = (
        "warmup_runs",
        "measured_runs",
        "global_invocations",
        "workgroup_size",
        "timestamp_valid_bits",
        "timestamp_period_ns",
        "run_profile",
    )
    all_runs = baseline + candidate
    for field in fields:
        values = [run["capture"].get(field) for run in all_runs]
        if any(value != values[0] for value in values[1:]):
            raise AndroidABError(f"capture configuration differs at {field}")

    baseline_results = set(baseline[0]["results"])
    candidate_results = set(candidate[0]["results"])
    if baseline_results != candidate_results:
        raise AndroidABError("baseline and candidate shader/stride sets differ")
    for run in all_runs:
        if set(run["results"]) != baseline_results:
            raise AndroidABError("shader/stride set differs between repeated runs")
    for key in baseline_results:
        signatures = {
            (
                tuple(run["results"][key]["workgroup_size"]),
                run["results"][key]["workgroups"],
                run["results"][key]["input_elements"],
                run["results"][key]["output_elements"],
                run["results"][key]["input_bytes"],
                run["results"][key]["output_bytes"],
            )
            for run in all_runs
        }
        if len(signatures) != 1:
            raise AndroidABError(
                f"dispatch geometry or buffer layout differs for shader={key[0]} stride={key[1]}"
            )

    for b, c in zip(baseline, candidate):
        for phase in ("start", "end"):
            bt = b["capture"][f"thermal_status_{phase}"]
            ct = c["capture"][f"thermal_status_{phase}"]
            if bt == -1 or ct == -1:
                if bt != ct:
                    raise AndroidABError(
                        f"thermal status is unknown on only one side of paired {phase}"
                    )
            elif abs(bt - ct) > 1:
                raise AndroidABError(
                    f"thermal states differ too much in paired {phase}: "
                    f"baseline={bt}, candidate={ct}"
                )

        for label, run in (("baseline", b), ("candidate", c)):
            start = run["capture"]["thermal_status_start"]
            end = run["capture"]["thermal_status_end"]
            if start != -1 and end != -1 and abs(start - end) > 1:
                raise AndroidABError(
                    f"{label} thermal state changed too much during capture: "
                    f"start={start}, end={end}"
                )


def evaluate(
    baseline_paths: list[Path],
    candidate_paths: list[Path],
    *,
    candidate_id: str,
    workload_id: str,
) -> dict[str, Any]:
    if len(baseline_paths) != len(candidate_paths):
        raise AndroidABError("baseline and candidate need the same number of paired runs")
    if len(baseline_paths) < MIN_RUNS:
        raise AndroidABError(f"at least {MIN_RUNS} independent runs per side are required")

    baseline = [_load(path) for path in baseline_paths]
    candidate = [_load(path) for path in candidate_paths]
    target = _same_target(baseline + candidate)
    _check_capture_compatibility(baseline, candidate)
    baseline_driver = _same_group_driver(baseline, "baseline")
    candidate_driver = _same_group_driver(candidate, "candidate")

    metrics: dict[str, Any] = {}
    result_keys = sorted(baseline[0]["results"])
    for name, stride in result_keys:
        result_key = f"{name}:stride={stride}"
        ratios_p50 = [
            b["results"][(name, stride)]["gpu_time_ms"]["p50"]
            / c["results"][(name, stride)]["gpu_time_ms"]["p50"]
            for b, c in zip(baseline, candidate)
        ]
        ratios_p95 = [
            b["results"][(name, stride)]["gpu_time_ms"]["p95"]
            / c["results"][(name, stride)]["gpu_time_ms"]["p95"]
            for b, c in zip(baseline, candidate)
        ]
        baseline_probe = [b["results"][(name, stride)] for b in baseline]
        candidate_probe = [c["results"][(name, stride)] for c in candidate]
        metrics[result_key] = {
            "gpu_p50": _bootstrap(ratios_p50, seed=0xA840 + len(result_key)),
            "gpu_p95": _bootstrap(ratios_p95, seed=0xF04E + len(result_key)),
            "baseline_gpu_p50_ms": round(statistics.median(
                item["gpu_time_ms"]["p50"] for item in baseline_probe
            ), 6),
            "candidate_gpu_p50_ms": round(statistics.median(
                item["gpu_time_ms"]["p50"] for item in candidate_probe
            ), 6),
            "baseline_pipeline_build_median_ms": round(statistics.median(
                item["pipeline_build_ms"] for item in baseline_probe
            ), 6),
            "candidate_pipeline_build_median_ms": round(statistics.median(
                item["pipeline_build_ms"] for item in candidate_probe
            ), 6),
            "baseline_host_submit_wait_median_ms": round(statistics.median(
                item["host_submit_wait_p50_ms"] for item in baseline_probe
            ), 6),
            "candidate_host_submit_wait_median_ms": round(statistics.median(
                item["host_submit_wait_p50_ms"] for item in candidate_probe
            ), 6),
        }

    all_p95 = [m["gpu_p95"]["speedup_median"] for m in metrics.values()]
    all_p95_low = [m["gpu_p95"]["ci95_low"] for m in metrics.values()]
    all_p95_high = [m["gpu_p95"]["ci95_high"] for m in metrics.values()]
    baseline_turnip = bool(baseline_driver["turnip_detected"])
    candidate_turnip = bool(candidate_driver["turnip_detected"])
    same_turnip_family = (
        baseline_driver["driver_name"].strip().lower()
        == candidate_driver["driver_name"].strip().lower()
        and baseline_driver["driver_id"] == candidate_driver["driver_id"]
    )
    attribution_allowed = baseline_turnip and candidate_turnip and same_turnip_family
    if not baseline_turnip and not candidate_turnip:
        status = "system_driver_only"
        explanation = (
            "Neither capture group identified Turnip; these measurements cannot "
            "prove a FORGE Turnip improvement."
        )
    elif not baseline_turnip or not candidate_turnip:
        status = "mixed_driver_provenance"
        explanation = (
            "Baseline and candidate did not both use Turnip. The measured speedup "
            "cannot be attributed to a Turnip code change."
        )
    elif not same_turnip_family:
        status = "driver_family_mismatch"
        explanation = (
            "Baseline and candidate reported different Vulkan driver names or IDs; "
            "the comparison is not a controlled Turnip build-to-build test."
        )
    elif all_p95_low and all(value > 1.01 for value in all_p95_low):
        status = "validated_turnip_gpu_gain"
        explanation = "Every tested shader/stride p95 GPU-time comparison cleared a 1% gain at the lower 95% bootstrap bound."
    elif all_p95_high and any(value < 0.99 for value in all_p95_high):
        status = "turnip_regression"
        explanation = "At least one shader/stride p95 GPU-time comparison shows a regression beyond 1%."
    else:
        status = "turnip_inconclusive"
        explanation = "The repeated paired captures do not establish a consistent gain across all probes."

    return {
        "schema": OUTPUT_SCHEMA,
        "target": target,
        "workload_id": workload_id,
        "candidate_id": candidate_id,
        "paired_runs": len(baseline),
        "baseline_driver": baseline_driver,
        "candidate_driver": candidate_driver,
        "turnip_provenance": {
            "baseline_turnip_detected": baseline_turnip,
            "candidate_turnip_detected": candidate_turnip,
            "same_turnip_driver_family": same_turnip_family,
            "candidate_may_be_attributed_to_turnip": attribution_allowed,
        },
        "metrics_by_shader": metrics,
        "aggregate": {
            "median_of_shader_p95_speedups": round(statistics.median(all_p95), 5) if all_p95 else None,
            "min_shader_p95_speedup": round(min(all_p95), 5) if all_p95 else None,
            "max_shader_p95_speedup": round(max(all_p95), 5) if all_p95 else None,
        },
        "decision": {"status": status, "explanation": explanation},
        "limitations": [
            "Results are compute microbenchmarks, not game FPS or graphics-pipeline performance.",
            "A standalone Android app may use the system Vulkan driver rather than a driver injected privately into an emulator process.",
            "Only the Vulkan-reported driver name and properties are used for Turnip attribution; Android does not expose KGSL chip ID through standard Vulkan properties.",
            "The bootstrap interval resamples independent paired run summaries, not per-dispatch timestamps.",
        ],
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", choices=("evaluate",))
    parser.add_argument("--baseline", action="append", type=Path, required=True)
    parser.add_argument("--candidate", action="append", type=Path, required=True)
    parser.add_argument("--candidate-id", required=True)
    parser.add_argument("--workload-id", required=True)
    parser.add_argument("--output", type=Path, default=Path("-"))
    args = parser.parse_args(argv)
    try:
        result = evaluate(
            args.baseline, args.candidate,
            candidate_id=args.candidate_id,
            workload_id=args.workload_id,
        )
        payload = json.dumps(result, indent=2, sort_keys=True) + "\n"
        if str(args.output) == "-":
            sys.stdout.write(payload)
        else:
            args.output.parent.mkdir(parents=True, exist_ok=True)
            args.output.write_text(payload, encoding="utf-8")
        return 0
    except (AndroidABError, OSError, ValueError) as exc:
        print(f"[A840-FORGE][ANDROID-AB][ERROR] {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
