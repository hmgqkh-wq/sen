#!/usr/bin/env python3
"""Evidence-driven experiment learning for A840 FORGE.

This tool ranks research hypotheses and evaluates paired, controlled A/B runs.
It does not modify Mesa source, tune the driver, emulate Adreno, or claim FPS
improvements without compatible device measurements.
"""
from __future__ import annotations

import argparse
import json
import math
import random
import statistics
import sys
from pathlib import Path
from typing import Any

SCHEMA = "a840-forge-learning-lab-v1"
RECORD_SCHEMA = "a840-forge-run-v1"
LOWER_IS_BETTER = ("gpu_frame_time_ns", "frame_time_ns", "cpu_frame_time_ns")
PROXY_METRICS = ("shader_isa_bytes", "shader_instruction_count", "max_vgpr")
PAIR_KEYS = (
    "device_id",
    "workload_id",
    "workload_hash",
    "settings_hash",
    "thermal_band",
    "benchmark_version",
    "mesa_commit",
)
RISK_PENALTY = {"low": 0.00, "medium": 0.06, "high": 0.14}


class LearningLabError(ValueError):
    """Invalid or incomparable experiment evidence."""


def _percentile(values: list[float], q: float) -> float:
    if not values:
        raise LearningLabError("cannot calculate percentile of an empty sample")
    ordered = sorted(float(value) for value in values)
    if len(ordered) == 1:
        return ordered[0]
    position = (len(ordered) - 1) * q
    lower = math.floor(position)
    upper = math.ceil(position)
    if lower == upper:
        return ordered[lower]
    fraction = position - lower
    return ordered[lower] * (1.0 - fraction) + ordered[upper] * fraction


def _read_json(path: Path) -> Any:
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        raise LearningLabError("cannot read JSON file " + str(path) + ": " + str(exc)) from exc


def _read_jsonl(path: Path) -> list[dict[str, Any]]:
    records = []
    try:
        lines = path.read_text(encoding="utf-8").splitlines()
    except OSError as exc:
        raise LearningLabError("cannot read experiment JSONL " + str(path) + ": " + str(exc)) from exc
    for line_number, line in enumerate(lines, 1):
        if not line.strip():
            continue
        try:
            item = json.loads(line)
        except json.JSONDecodeError as exc:
            raise LearningLabError("invalid JSON on line " + str(line_number) + ": " + str(exc)) from exc
        if not isinstance(item, dict):
            raise LearningLabError("each JSONL line must be an object")
        records.append(item)
    return records


def validate_catalog(catalog: Any) -> list[dict[str, Any]]:
    if not isinstance(catalog, dict) or catalog.get("schema") != "a840-forge-hypothesis-catalog-v1":
        raise LearningLabError("unsupported hypothesis catalog schema")
    items = catalog.get("hypotheses")
    if not isinstance(items, list) or not items:
        raise LearningLabError("hypotheses must be a non-empty list")
    seen = set()
    for item in items:
        if not isinstance(item, dict):
            raise LearningLabError("each hypothesis must be an object")
        required = ("id", "subsystem", "title", "rationale", "risk", "cost", "priority", "success_metric")
        missing = [key for key in required if key not in item]
        if missing:
            raise LearningLabError("hypothesis missing fields: " + ", ".join(missing))
        if not isinstance(item["id"], str) or not item["id"].strip() or item["id"] in seen:
            raise LearningLabError("hypothesis IDs must be unique, non-empty strings")
        seen.add(item["id"])
        if item["risk"] not in RISK_PENALTY:
            raise LearningLabError("invalid risk for " + item["id"])
        if not isinstance(item["cost"], int) or not 1 <= item["cost"] <= 5:
            raise LearningLabError("cost must be an integer from 1 to 5 for " + item["id"])
        if not isinstance(item["priority"], (int, float)) or not 1 <= item["priority"] <= 5:
            raise LearningLabError("priority must be between 1 and 5 for " + item["id"])
    return items


def _validate_record(record: dict[str, Any]) -> None:
    if record.get("schema") != RECORD_SCHEMA:
        raise LearningLabError("unsupported run record schema")
    required = (
        "experiment_id", "hypothesis_id", "pair_id", "arm",
        "device_id", "workload_id", "workload_hash", "settings_hash",
        "thermal_band", "benchmark_version", "mesa_commit",
        "correctness_passed", "samples",
    )
    missing = [key for key in required if key not in record]
    if missing:
        raise LearningLabError("run record missing required fields: " + ", ".join(missing))
    if record["arm"] not in ("baseline", "candidate"):
        raise LearningLabError("arm must be 'baseline' or 'candidate'")
    if not isinstance(record["correctness_passed"], bool):
        raise LearningLabError("correctness_passed must be a boolean")
    samples = record["samples"]
    if not isinstance(samples, dict):
        raise LearningLabError("samples must be an object")
    for metric in LOWER_IS_BETTER + PROXY_METRICS:
        if metric not in samples:
            continue
        values = samples[metric]
        if not isinstance(values, list) or not values:
            raise LearningLabError(metric + " must be a non-empty array when supplied")
        for value in values:
            if not isinstance(value, (int, float)) or not math.isfinite(value) or value < 0:
                raise LearningLabError(metric + " values must be finite, non-negative numbers")
    if not any(metric in samples for metric in LOWER_IS_BETTER):
        raise LearningLabError("at least one runtime timing metric is required")


def _bootstrap_mean_ci(values: list[float], *, seed: int, rounds: int = 2000) -> tuple[float, float]:
    if len(values) < 2:
        return values[0], values[0]
    rng = random.Random(seed)
    means = []
    for _ in range(rounds):
        sample = [values[rng.randrange(len(values))] for _ in values]
        means.append(statistics.fmean(sample))
    return _percentile(means, 0.025), _percentile(means, 0.975)


def _paired_delta(
    pairs: list[tuple[dict[str, Any], dict[str, Any]]],
    metric: str,
    *,
    statistic: str,
) -> list[float]:
    deltas = []
    for baseline, candidate in pairs:
        base_values = baseline["samples"].get(metric, [])
        cand_values = candidate["samples"].get(metric, [])
        if not base_values or not cand_values:
            continue
        base = _percentile(base_values, 0.50) if statistic == "p50" else _percentile(base_values, 0.95)
        cand = _percentile(cand_values, 0.50) if statistic == "p50" else _percentile(cand_values, 0.95)
        if base <= 0:
            raise LearningLabError("baseline " + metric + " must be greater than zero")
        # Positive means the candidate is faster / lower.
        deltas.append((base - cand) / base * 100.0)
    return deltas


def compare_experiment(
    records: list[dict[str, Any]],
    *,
    min_pairs: int = 5,
    max_p95_regression_pct: float = 2.0,
    seed: int = 0xA840,
) -> dict[str, Any]:
    if min_pairs < 2:
        raise LearningLabError("min_pairs must be at least 2")
    if not records:
        raise LearningLabError("no experiment records supplied")
    for record in records:
        _validate_record(record)

    hypothesis_ids = {row["hypothesis_id"] for row in records}
    if len(hypothesis_ids) != 1:
        raise LearningLabError("one comparison file must contain exactly one hypothesis_id")
    hypothesis_id = next(iter(hypothesis_ids))
    by_pair: dict[str, dict[str, dict[str, Any]]] = {}
    for row in records:
        arms = by_pair.setdefault(row["pair_id"], {})
        if row["arm"] in arms:
            raise LearningLabError("duplicate " + row["arm"] + " record for pair " + row["pair_id"])
        arms[row["arm"]] = row

    complete_pairs = []
    excluded = []
    for pair_id, arms in sorted(by_pair.items()):
        if set(arms) != {"baseline", "candidate"}:
            excluded.append({"pair_id": pair_id, "reason": "missing baseline or candidate"})
            continue
        baseline, candidate = arms["baseline"], arms["candidate"]
        baseline_key = tuple(baseline.get(key) for key in PAIR_KEYS)
        candidate_key = tuple(candidate.get(key) for key in PAIR_KEYS)
        if baseline_key != candidate_key:
            excluded.append({"pair_id": pair_id, "reason": "comparison contract mismatch"})
            continue
        complete_pairs.append((baseline, candidate))

    if len(complete_pairs) < min_pairs:
        raise LearningLabError(
            "only " + str(len(complete_pairs)) + " fully matched pairs; minimum is " + str(min_pairs)
        )

    candidate_correctness = all(candidate["correctness_passed"] for _, candidate in complete_pairs)
    baseline_correctness = all(baseline["correctness_passed"] for baseline, _ in complete_pairs)
    metrics: dict[str, Any] = {}
    for metric in LOWER_IS_BETTER:
        p50_deltas = _paired_delta(complete_pairs, metric, statistic="p50")
        p95_deltas = _paired_delta(complete_pairs, metric, statistic="p95")
        if not p50_deltas:
            continue
        ci_low, ci_high = _bootstrap_mean_ci(p50_deltas, seed=seed + len(metrics))
        metrics[metric] = {
            "pairs": len(p50_deltas),
            "median_improvement_pct": round(statistics.median(p50_deltas), 6),
            "mean_improvement_pct": round(statistics.fmean(p50_deltas), 6),
            "win_rate": round(sum(delta > 0 for delta in p50_deltas) / len(p50_deltas), 6),
            "bootstrap_mean_ci_95_pct": [round(ci_low, 6), round(ci_high, 6)],
            "p95_median_improvement_pct": round(statistics.median(p95_deltas), 6) if p95_deltas else None,
        }

    proxies = {}
    for metric in PROXY_METRICS:
        deltas = _paired_delta(complete_pairs, metric, statistic="p50")
        if deltas:
            proxies[metric] = {
                "pairs": len(deltas),
                "median_reduction_pct": round(statistics.median(deltas), 6),
                "classification": "compiler-structure proxy; not measured GPU speed",
            }

    primary = metrics.get("gpu_frame_time_ns")
    if primary is None:
        primary = metrics.get("frame_time_ns")
    if not baseline_correctness or not candidate_correctness:
        decision = "reject_correctness_failure"
    elif primary is None:
        decision = "insufficient_runtime_metrics"
    elif primary["pairs"] < min_pairs:
        decision = "insufficient_runtime_pairs"
    elif primary["p95_median_improvement_pct"] is not None and primary["p95_median_improvement_pct"] < -max_p95_regression_pct:
        decision = "reject_tail_latency_regression"
    elif primary["bootstrap_mean_ci_95_pct"][0] > 0 and primary["median_improvement_pct"] > 0:
        decision = "promising_controlled_improvement"
    elif primary["median_improvement_pct"] > 0:
        decision = "inconclusive_positive_signal"
    else:
        decision = "no_demonstrated_improvement"

    return {
        "schema": SCHEMA,
        "hypothesis_id": hypothesis_id,
        "comparison": {
            "matched_pairs": len(complete_pairs),
            "excluded_pairs": excluded,
            "pair_contract": list(PAIR_KEYS),
            "baseline_correctness_all_pass": baseline_correctness,
            "candidate_correctness_all_pass": candidate_correctness,
        },
        "metrics": metrics,
        "compiler_proxies": proxies,
        "primary_metric": "gpu_frame_time_ns" if "gpu_frame_time_ns" in metrics else (
            "frame_time_ns" if "frame_time_ns" in metrics else None
        ),
        "decision": decision,
        "limitations": [
            "A controlled comparison is only as valid as the supplied workload, device, settings and thermal metadata.",
            "The bootstrap interval summarizes paired runs; it is not a substitute for repeated independent device sessions.",
            "Instruction count, ISA bytes and register counts are structural proxies, not direct frame-time measurements.",
            "This report does not change driver policy or automatically promote source patches.",
        ],
    }


def rank_hypotheses(
    catalog: dict[str, Any],
    history: list[dict[str, Any]],
    *,
    exploration: float = 0.35,
) -> list[dict[str, Any]]:
    items = validate_catalog(catalog)
    if exploration < 0 or not math.isfinite(exploration):
        raise LearningLabError("exploration must be finite and non-negative")
    item_map = {item["id"]: item for item in items}
    rewards: dict[str, list[float]] = {key: [] for key in item_map}
    for report in history:
        if not isinstance(report, dict):
            continue
        hypothesis_id = report.get("hypothesis_id")
        if hypothesis_id not in item_map:
            continue
        decision = report.get("decision")
        primary_name = report.get("primary_metric")
        metric = report.get("metrics", {}).get(primary_name, {}) if primary_name else {}
        if decision == "reject_correctness_failure" or decision == "reject_tail_latency_regression":
            reward = -1.0
        elif decision == "promising_controlled_improvement":
            gain = float(metric.get("median_improvement_pct", 0.0))
            reward = max(-1.0, min(1.0, gain / 20.0))
        elif decision == "inconclusive_positive_signal":
            gain = float(metric.get("median_improvement_pct", 0.0))
            reward = max(-0.5, min(0.5, gain / 40.0))
        else:
            reward = 0.0
        rewards[hypothesis_id].append(reward)

    total_observations = sum(len(values) for values in rewards.values())
    ranked = []
    for hypothesis_id, item in item_map.items():
        observed = rewards[hypothesis_id]
        trials = len(observed)
        mean_reward = statistics.fmean(observed) if observed else 0.0
        ucb = (
            mean_reward + exploration * math.sqrt(2.0 * math.log(total_observations + 1) / trials)
            if trials else exploration * math.sqrt(2.0 * math.log(total_observations + 2)) + 0.5
        )
        risk_penalty = RISK_PENALTY[item["risk"]]
        cost_penalty = 0.025 * item["cost"]
        priority_bonus = 0.06 * item["priority"]
        adjusted = ucb + priority_bonus - risk_penalty - cost_penalty
        ranked.append({
            "id": hypothesis_id,
            "subsystem": item["subsystem"],
            "title": item["title"],
            "trials": trials,
            "mean_reward": round(mean_reward, 6),
            "ucb_score": round(ucb, 6),
            "priority_bonus": round(priority_bonus, 6),
            "risk_penalty": round(risk_penalty, 6),
            "cost_penalty": round(cost_penalty, 6),
            "selection_score": round(adjusted, 6),
            "selection_reason": "explore: no prior experiment" if trials == 0 else "exploit plus uncertainty bonus",
        })
    return sorted(ranked, key=lambda row: (-row["selection_score"], row["id"]))


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)

    catalog_cmd = sub.add_parser("validate-catalog")
    catalog_cmd.add_argument("--catalog", required=True, type=Path)

    compare_cmd = sub.add_parser("compare")
    compare_cmd.add_argument("--input", required=True, type=Path)
    compare_cmd.add_argument("--output", required=True, type=Path)
    compare_cmd.add_argument("--min-pairs", type=int, default=5)
    compare_cmd.add_argument("--seed", type=lambda value: int(value, 0), default=0xA840)

    rank_cmd = sub.add_parser("rank")
    rank_cmd.add_argument("--catalog", required=True, type=Path)
    rank_cmd.add_argument("--history", required=True, type=Path)
    rank_cmd.add_argument("--output", required=True, type=Path)
    rank_cmd.add_argument("--top-k", type=int, default=10)

    args = parser.parse_args(argv)
    try:
        if args.command == "validate-catalog":
            items = validate_catalog(_read_json(args.catalog))
            sys.stdout.write("Validated " + str(len(items)) + " research hypotheses.\n")
            return 0
        if args.command == "compare":
            report = compare_experiment(
                _read_jsonl(args.input), min_pairs=args.min_pairs, seed=args.seed
            )
        else:
            catalog = _read_json(args.catalog)
            history = _read_json(args.history)
            if not isinstance(history, list):
                raise LearningLabError("history must be a JSON array of comparison reports")
            if args.top_k < 1:
                raise LearningLabError("top-k must be positive")
            report = {
                "schema": SCHEMA,
                "ranking": rank_hypotheses(catalog, history)[:args.top_k],
                "history_reports": len(history),
                "note": "ranking prioritizes experiments; it does not autonomously modify or merge driver code",
            }
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(json.dumps(report, indent=2, sort_keys=True) + "\n", encoding="utf-8")
        sys.stdout.write("Wrote " + str(args.output) + "\n")
        return 0
    except (LearningLabError, OSError, json.JSONDecodeError, TypeError, KeyError) as exc:
        sys.stderr.write("[A840-LEARNING][ERROR] " + str(exc) + "\n")
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
