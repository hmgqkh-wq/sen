#!/usr/bin/env python3
"""A840 FORGE paired-run evaluator and UCB experiment scheduler.

Consumes Peanuts Native logs from the exact Adreno 840. It deliberately
separates GPU-time improvement from end-to-end frame-time improvement and
rejects runs whose recorded launch environment is not controlled.
"""
from __future__ import annotations

import argparse
import gzip
import json
import math
import random
import statistics
import sys
from pathlib import Path
from typing import Any

import peanuts_log

CHIP_NAME = "Adreno 840"
EXPECTED_CHIP_ID = "0xffff44050a31"
MIN_RUNS = 3
MIN_FRAMES = 60
BOOTSTRAP_SAMPLES = 6000
IGNORED_PATH_ENV = {"MESA_GPU_TRACEFILE"}


class AutotuneError(ValueError):
    """Invalid or incomparable A840 experiment data."""


def _read_text(path: Path) -> str:
    try:
        opener = gzip.open if path.suffix.lower() == ".gz" else open
        with opener(path, "rt", encoding="utf-8", errors="replace") as stream:
            return stream.read()
    except OSError as exc:
        raise AutotuneError(f"cannot read {path}: {exc}") from exc


def _run(path: Path) -> dict[str, Any]:
    raw = _read_text(path)
    report = peanuts_log.analyze_text(raw)
    timing = report.get("measurements", {}).get("timing_summary")
    if not isinstance(timing, dict):
        raise AutotuneError(f"{path.name}: missing Peanuts frame/GPU timing summary")
    frames = timing.get("sample_frames")
    if not isinstance(frames, int) or frames < MIN_FRAMES:
        raise AutotuneError(
            f"{path.name}: need at least {MIN_FRAMES} sampled frames; got {frames!r}"
        )

    frame = timing.get("frame_time_ms", {})
    gpu = timing.get("gpu_time_ms", {})
    values = {
        "frame_p50_ms": frame.get("p50"),
        "frame_p95_ms": frame.get("p95"),
        "gpu_p50_ms": gpu.get("p50"),
        "gpu_p95_ms": gpu.get("p95"),
    }
    for key, value in values.items():
        if isinstance(value, bool) or not isinstance(value, (int, float)):
            raise AutotuneError(f"{path.name}: missing numeric {key}")
        if not math.isfinite(float(value)) or float(value) <= 0:
            raise AutotuneError(f"{path.name}: invalid {key}={value!r}")

    provenance = report.get("provenance", {})
    game = provenance.get("game_package_path")
    vulkan = provenance.get("vulkan_version")
    if not game or not vulkan:
        raise AutotuneError(f"{path.name}: game package or Vulkan version is missing")

    interval = report.get("measurements", {}).get("frame_interval_summary")
    dropped_ratio = None
    if isinstance(interval, dict) and interval.get("sample_frames"):
        dropped_ratio = (
            int(interval.get("over_16_7ms_frames", 0))
            / int(interval["sample_frames"])
        )

    return {
        "file": path.name,
        "game": game,
        "vulkan": vulkan,
        "environment": peanuts_log._env(raw),
        "frames": frames,
        **{key: float(value) for key, value in values.items()},
        "over_16_7ms_ratio": dropped_ratio,
    }


def _percentile(values: list[float], fraction: float) -> float:
    if not values:
        raise AutotuneError("cannot calculate percentile of an empty sample")
    ordered = sorted(values)
    index = max(0, min(len(ordered) - 1, math.ceil(fraction * len(ordered)) - 1))
    return ordered[index]


def _bootstrap_ratio(
    ratios: list[float],
    *,
    seed: int,
    samples: int = BOOTSTRAP_SAMPLES,
) -> dict[str, float]:
    rng = random.Random(seed)
    n = len(ratios)
    medians = []
    for _ in range(samples):
        draw = [ratios[rng.randrange(n)] for _ in range(n)]
        medians.append(statistics.median(draw))
    return {
        "median": round(statistics.median(ratios), 5),
        "ci95_low": round(_percentile(medians, 0.025), 5),
        "ci95_high": round(_percentile(medians, 0.975), 5),
        "paired_ratios": [round(value, 5) for value in ratios],
    }


def _check_compatibility(
    baseline: list[dict[str, Any]],
    candidate: list[dict[str, Any]],
    allow_env_diff: set[str],
) -> list[dict[str, Any]]:
    all_runs = baseline + candidate
    games = {run["game"] for run in all_runs}
    vulkan_versions = {run["vulkan"] for run in all_runs}
    if len(games) != 1:
        raise AutotuneError("game package differs between captures")
    if len(vulkan_versions) != 1:
        raise AutotuneError("Vulkan version differs between captures")

    env_diffs: list[dict[str, Any]] = []
    base_env = baseline[0]["environment"]
    cand_env = candidate[0]["environment"]
    for run in baseline[1:]:
        if run["environment"] != base_env:
            raise AutotuneError("baseline logs have inconsistent process environments")
    for run in candidate[1:]:
        if run["environment"] != cand_env:
            raise AutotuneError("candidate logs have inconsistent process environments")

    keys = sorted(set(base_env) | set(cand_env))
    for key in keys:
        before, after = base_env.get(key), cand_env.get(key)
        if before == after or key in IGNORED_PATH_ENV:
            continue
        if key not in allow_env_diff:
            env_diffs.append({"key": key, "baseline": before, "candidate": after})
    if env_diffs:
        names = ", ".join(item["key"] for item in env_diffs)
        raise AutotuneError(
            "launch environments differ outside --allow-env-diff: " + names
        )
    return env_diffs


def evaluate(
    baseline_paths: list[Path],
    candidate_paths: list[Path],
    *,
    candidate_id: str,
    workload_id: str,
    allow_env_diff: set[str] | None = None,
) -> dict[str, Any]:
    if len(baseline_paths) != len(candidate_paths):
        raise AutotuneError("paired A/B requires equal baseline and candidate run counts")
    if len(baseline_paths) < MIN_RUNS:
        raise AutotuneError(f"need at least {MIN_RUNS} paired runs per profile")

    baseline = [_run(path) for path in baseline_paths]
    candidate = [_run(path) for path in candidate_paths]
    env_diffs = _check_compatibility(
        baseline, candidate, allow_env_diff or set()
    )

    metric_pairs = {
        "frame_time_p95": ("frame_p95_ms", "ms"),
        "frame_time_p50": ("frame_p50_ms", "ms"),
        "gpu_time_p95": ("gpu_p95_ms", "ms"),
        "gpu_time_p50": ("gpu_p50_ms", "ms"),
    }
    metrics: dict[str, Any] = {}
    for name, (field, unit) in metric_pairs.items():
        ratios = [
            b[field] / c[field] for b, c in zip(baseline, candidate)
        ]
        metrics[name] = {
            **_bootstrap_ratio(ratios, seed=0xA840 + len(name)),
            "unit": unit,
            "baseline_median": round(statistics.median(r[field] for r in baseline), 5),
            "candidate_median": round(statistics.median(r[field] for r in candidate), 5),
            "interpretation": "speedup ratio; >1.0 means candidate is faster",
        }

    frame_gain = metrics["frame_time_p95"]
    gpu_gain = metrics["gpu_time_p95"]
    if frame_gain["ci95_low"] > 1.01 and gpu_gain["ci95_low"] > 1.01:
        status = "validated_gain"
        explanation = (
            "frame-time p95 and GPU-time p95 both improved by more than 1% "
            "at the lower 95% confidence bound"
        )
    elif frame_gain["ci95_high"] < 0.99 or gpu_gain["ci95_high"] < 0.99:
        status = "regression"
        explanation = "at least one primary p95 metric regressed by more than 1%"
    elif gpu_gain["ci95_low"] > 1.01 and frame_gain["ci95_low"] <= 1.01:
        status = "gpu_gain_not_propagated"
        explanation = (
            "GPU-time improved, but end-to-end frame-time did not clear the "
            "acceptance threshold; investigate CPU, submission, and presentation"
        )
    elif frame_gain["ci95_low"] > 1.01 and gpu_gain["ci95_low"] <= 1.01:
        status = "frame_gain_not_gpu_proven"
        explanation = (
            "frame-time improved, but GPU-time improvement was not established; "
            "do not label this a GPU throughput gain"
        )
    else:
        status = "inconclusive"
        explanation = (
            "the paired sample does not establish a repeatable improvement or regression"
        )

    dropped_base = [r["over_16_7ms_ratio"] for r in baseline if r["over_16_7ms_ratio"] is not None]
    dropped_cand = [r["over_16_7ms_ratio"] for r in candidate if r["over_16_7ms_ratio"] is not None]
    dropped = None
    if dropped_base and dropped_cand:
        dropped = {
            "baseline_median_ratio": round(statistics.median(dropped_base), 5),
            "candidate_median_ratio": round(statistics.median(dropped_cand), 5),
        }

    return {
        "schema": "a840-forge-autotune-evaluation-v1",
        "target": {"gpu": CHIP_NAME, "observed_chip_id": None, "expected_build_chip_id": EXPECTED_CHIP_ID, "identity_note": "Peanuts readiness confirms the Adreno 840 model name; verify the exact chip ID in the packaged driver manifest."},
        "candidate_id": candidate_id,
        "workload_id": workload_id,
        "paired_runs": len(baseline_paths),
        "sample_frames": {
            "baseline_total": sum(r["frames"] for r in baseline),
            "candidate_total": sum(r["frames"] for r in candidate),
        },
        "environment_differences": env_diffs,
        "metrics": metrics,
        "frame_interval_over_16_7ms": dropped,
        "decision": {"status": status, "explanation": explanation},
        "limitations": [
            "This compares Peanuts aggregate timing summaries, not per-shader instruction throughput.",
            "No temperature sensor value is embedded in these logs; alternate A/B runs at comparable thermal state.",
            "Rendering correctness must be checked independently; timing alone cannot validate image quality.",
            "Confidence intervals are based on paired run summaries, not independent per-frame samples.",
        ],
    }


def suggest_next(
    evaluations: list[dict[str, Any]],
    *,
    workload_id: str,
    candidates: list[str],
    exploration: float = 1.414,
) -> dict[str, Any]:
    if not candidates:
        raise AutotuneError("candidate list is empty")
    if len(set(candidates)) != len(candidates):
        raise AutotuneError("candidate list contains duplicates")
    history = [
        item for item in evaluations
        if item.get("schema") == "a840-forge-autotune-evaluation-v1"
        and item.get("workload_id") == workload_id
        and item.get("candidate_id") in candidates
        and item.get("metrics", {}).get("gpu_time_p95", {}).get("median", 0) > 0
    ]
    counts = {name: 0 for name in candidates}
    rewards: dict[str, list[float]] = {name: [] for name in candidates}
    for item in history:
        name = item["candidate_id"]
        frame_metric = item["metrics"]["frame_time_p95"]
        gpu_metric = item["metrics"]["gpu_time_p95"]
        frame = frame_metric.get("ci95_low", frame_metric["median"])
        gpu = gpu_metric.get("ci95_low", gpu_metric["median"])
        if frame <= 0 or gpu <= 0:
            continue
        reward = 0.7 * math.log(gpu) + 0.3 * math.log(frame)
        if frame < 0.98:
            reward -= 0.5
        rewards[name].append(reward)
        counts[name] += 1

    untested = [name for name in candidates if counts[name] == 0]
    if untested:
        chosen = untested[0]
        return {
            "schema": "a840-forge-autotune-next-v1",
            "workload_id": workload_id,
            "selected_candidate": chosen,
            "method": "deterministic_exploration",
            "reason": "this candidate has no paired measurements for this workload",
            "observations": counts,
        }

    total = sum(counts.values())
    scores = {}
    for name in candidates:
        mean = statistics.mean(rewards[name])
        bonus = exploration * math.sqrt(math.log(total + 1) / counts[name])
        scores[name] = round(mean + bonus, 6)
    chosen = max(candidates, key=lambda name: (scores[name], -candidates.index(name)))
    return {
        "schema": "a840-forge-autotune-next-v1",
        "workload_id": workload_id,
        "selected_candidate": chosen,
        "method": "upper_confidence_bound",
        "reason": "maximizes measured log-speedup plus an exploration bonus",
        "scores": scores,
        "observations": counts,
    }


def _load_evaluations(path: Path) -> list[dict[str, Any]]:
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        raise AutotuneError(f"cannot read evaluation history: {exc}") from exc
    if isinstance(data, dict):
        data = data.get("evaluations")
    if not isinstance(data, list) or not all(isinstance(item, dict) for item in data):
        raise AutotuneError("history must be a JSON array or {evaluations:[...]}")
    return data


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)

    ev = sub.add_parser("evaluate", help="paired repeated Peanuts A/B evaluation")
    ev.add_argument("--baseline", action="append", required=True, type=Path)
    ev.add_argument("--candidate", action="append", required=True, type=Path)
    ev.add_argument("--candidate-id", required=True)
    ev.add_argument("--workload-id", required=True)
    ev.add_argument("--allow-env-diff", action="append", default=[])
    ev.add_argument("--output", type=Path, default=Path("-"))

    nxt = sub.add_parser("suggest", help="select the next profile using UCB")
    nxt.add_argument("--history", required=True, type=Path)
    nxt.add_argument("--workload-id", required=True)
    nxt.add_argument("--candidate", action="append", required=True)
    nxt.add_argument("--exploration", type=float, default=1.414)
    nxt.add_argument("--output", type=Path, default=Path("-"))

    args = parser.parse_args(argv)
    try:
        if args.command == "evaluate":
            result = evaluate(
                args.baseline, args.candidate,
                candidate_id=args.candidate_id,
                workload_id=args.workload_id,
                allow_env_diff=set(args.allow_env_diff),
            )
        else:
            result = suggest_next(
                _load_evaluations(args.history),
                workload_id=args.workload_id,
                candidates=args.candidate,
                exploration=args.exploration,
            )

        rendered = json.dumps(result, indent=2, sort_keys=True) + "\n"
        if str(args.output) == "-":
            sys.stdout.write(rendered)
        else:
            args.output.parent.mkdir(parents=True, exist_ok=True)
            args.output.write_text(rendered, encoding="utf-8")
        return 0
    except (AutotuneError, OSError, ValueError) as exc:
        print(f"[A840-FORGE][AUTOTUNE][ERROR] {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
