#!/usr/bin/env python3
"""A840 FORGE multi-fidelity learner. Host evidence is never GPU performance evidence."""
from __future__ import annotations

import argparse
import itertools
import json
import math
import random
import statistics
from collections import defaultdict
from pathlib import Path

SCHEMA_VERSION = 1
FEATURES = (
    "gmem_maximize", "gmem_lifetime_alias", "sage_policy",
    "ubo_coalesce_64", "workload_genome",
)
PRIOR_STD = 0.08
NOISE_FLOOR = 0.0001
EXPLORATION_BETA = 1.5


class RecordError(ValueError):
    pass


def config_bits(config):
    if not isinstance(config, dict) or set(config) != set(FEATURES):
        raise RecordError("config must contain exactly the five declared feature names")
    bits = []
    for key in FEATURES:
        if type(config[key]) is not bool:
            raise RecordError(f"config.{key} must be boolean")
        bits.append(int(config[key]))
    return tuple(bits)


def bits_config(bits):
    return {key: bool(bit) for key, bit in zip(FEATURES, bits)}


def all_configs():
    return [bits_config(tuple(bits)) for bits in itertools.product((0, 1), repeat=len(FEATURES))]


def validate_record(row):
    if not isinstance(row, dict) or row.get("schema_version") != SCHEMA_VERSION:
        raise RecordError("unsupported schema_version")
    if row.get("tier") not in {"static", "compiler", "device"}:
        raise RecordError("tier must be static, compiler, or device")
    config_bits(row.get("config"))
    if not isinstance(row.get("record_id"), str) or not row["record_id"].strip():
        raise RecordError("record_id is required")
    if row["tier"] != "device":
        if row.get("result") not in {"pass", "fail"}:
            raise RecordError("static/compiler records require result=pass or fail")
        return row

    for key in ("pair_id", "device_fingerprint", "workload_fingerprint", "environment_fingerprint"):
        if not isinstance(row.get(key), str) or not row[key].strip():
            raise RecordError(f"{key} is required")
    for key in ("baseline_driver_sha256", "candidate_driver_sha256"):
        value = row.get(key)
        if not isinstance(value, str) or len(value) != 64 or any(c not in "0123456789abcdef" for c in value):
            raise RecordError(f"{key} must be a lowercase SHA-256")
    if type(row.get("controlled")) is not bool:
        raise RecordError("controlled must be boolean")
    if row.get("visual_validation") not in {"pass", "fail", "not_run"}:
        raise RecordError("visual_validation must be pass, fail, or not_run")
    crashes = row.get("crash_count")
    if isinstance(crashes, bool) or not isinstance(crashes, int) or crashes < 0:
        raise RecordError("crash_count must be a non-negative integer")

    for section in ("baseline", "candidate"):
        metrics = row.get(section)
        if not isinstance(metrics, dict):
            raise RecordError(f"{section} metrics are missing")
        for metric in ("frame_p50_ms", "frame_p95_ms", "gpu_p50_ms", "gpu_p95_ms"):
            value = metrics.get(metric)
            if isinstance(value, bool) or not isinstance(value, (int, float)):
                raise RecordError(f"{section}.{metric} must be numeric")
            if not math.isfinite(value) or value <= 0:
                raise RecordError(f"{section}.{metric} must be finite and positive")
            metrics[metric] = float(value)
        if metrics["frame_p95_ms"] < metrics["frame_p50_ms"]:
            raise RecordError(f"{section} frame p95 cannot be lower than p50")
        if metrics["gpu_p95_ms"] < metrics["gpu_p50_ms"]:
            raise RecordError(f"{section} GPU p95 cannot be lower than p50")
    return row


def load_ledger(path):
    p = Path(path)
    if not p.exists():
        return []
    rows = []
    for number, line in enumerate(p.read_text(encoding="utf-8").splitlines(), 1):
        if not line.strip():
            continue
        try:
            rows.append(validate_record(json.loads(line)))
        except (json.JSONDecodeError, RecordError) as exc:
            raise RecordError(f"{p}:{number}: {exc}") from exc
    return rows


def initial_design(limit=12):
    base = (0,) * len(FEATURES)
    configs = all_configs()
    configs.sort(key=lambda c: (
        sum(config_bits(c)),
        tuple(i for i, bit in enumerate(config_bits(c)) if bit),
    ))
    return [c for c in configs if config_bits(c) != base][:max(0, limit)]


def _solve(matrix, vector):
    """Dense Gaussian elimination with partial pivoting; only used on <=64 configs."""
    n = len(vector)
    a = [list(matrix[i]) + [float(vector[i])] for i in range(n)]
    for col in range(n):
        pivot = max(range(col, n), key=lambda r: abs(a[r][col]))
        if abs(a[pivot][col]) < 1e-12:
            raise ArithmeticError("singular covariance matrix")
        a[col], a[pivot] = a[pivot], a[col]
        scale = a[col][col]
        for j in range(col, n + 1):
            a[col][j] /= scale
        for r in range(n):
            if r == col:
                continue
            factor = a[r][col]
            for j in range(col, n + 1):
                a[r][j] -= factor * a[col][j]
    return [a[i][n] for i in range(n)]


def _inverse(matrix):
    n = len(matrix)
    columns = [_solve(matrix, [1.0 if i == j else 0.0 for i in range(n)]) for j in range(n)]
    return [[columns[j][i] for j in range(n)] for i in range(n)]


def _kernel(a, b):
    hamming = sum(x != y for x, y in zip(a, b))
    return PRIOR_STD ** 2 * math.exp(-hamming / 2.0)


def suggest(rows, workload, device, environment, limit=8):
    """Gaussian-process UCB over paired log(baseline frame-p95 / candidate frame-p95)."""
    relevant = [r for r in rows if r["tier"] == "device"
                and r["workload_fingerprint"] == workload
                and r["device_fingerprint"] == device
                and r["environment_fingerprint"] == environment]
    unsafe = set()
    grouped = defaultdict(list)
    for row in relevant:
        bits = config_bits(row["config"])
        if row["crash_count"] or not row["controlled"] or row["visual_validation"] != "pass":
            unsafe.add(bits)
            continue
        grouped[bits].append(math.log(
            row["baseline"]["frame_p95_ms"] / row["candidate"]["frame_p95_ms"]
        ))

    train = sorted(grouped)
    base = (0,) * len(FEATURES)
    candidates = [config_bits(c) for c in all_configs()]
    candidates = [c for c in candidates if c != base and c not in unsafe]
    if not train:
        return [{
            "config": bits_config(config_bits(c)),
            "predicted_median_improvement_pct": 0.0,
            "uncertainty_pct": round((math.exp(PRIOR_STD) - 1) * 100, 3),
            "device_pairs": 0,
            "selection": "initial_factorial_screen",
        } for c in initial_design(limit) if config_bits(c) not in unsafe]

    means = [statistics.mean(grouped[c]) for c in train]
    noise = []
    for c in train:
        values = grouped[c]
        variance = statistics.variance(values) if len(values) > 1 else 0.0
        noise.append(max(NOISE_FLOOR, variance / len(values)))
    covariance = [[_kernel(a, b) for b in train] for a in train]
    for i in range(len(train)):
        covariance[i][i] += noise[i] + 1e-9
    alpha = _solve(covariance, means)
    inverse = _inverse(covariance)

    ranked = []
    for candidate in candidates:
        k = [_kernel(candidate, training) for training in train]
        mean = sum(k[i] * alpha[i] for i in range(len(train)))
        reduction = sum(k[i] * sum(inverse[i][j] * k[j] for j in range(len(train)))
                        for i in range(len(train)))
        std = math.sqrt(max(1e-12, PRIOR_STD ** 2 - reduction))
        ucb = mean + EXPLORATION_BETA * std
        ranked.append((ucb, candidate, mean, std, len(grouped.get(candidate, []))))
    ranked.sort(key=lambda item: (-item[0], item[4], sum(item[1]), item[1]))
    return [{
        "config": bits_config(c),
        "predicted_median_improvement_pct": round((math.exp(mean) - 1) * 100, 3),
        "uncertainty_pct": round((math.exp(std) - 1) * 100, 3),
        "ucb_score": round(ucb, 6),
        "device_pairs": count,
        "selection": "gaussian_process_ucb",
    } for ucb, c, mean, std, count in ranked[:max(0, limit)]]


def _bootstrap_lower(values, seed=8402026, samples=4000):
    rng = random.Random(seed)
    n = len(values)
    medians = [statistics.median(rng.choice(values) for _ in range(n)) for _ in range(samples)]
    medians.sort()
    return medians[max(0, int(0.10 * samples) - 1)]


def promotion_gate(rows, config, workload, device, environment, candidate_sha256, min_pairs=5):
    bits = config_bits(config)
    subset = [r for r in rows if r["tier"] == "device"
              and config_bits(r["config"]) == bits
              and r.get("workload_fingerprint") == workload
              and r.get("device_fingerprint") == device
              and r.get("environment_fingerprint") == environment
              and r.get("candidate_driver_sha256") == candidate_sha256]
    if not subset:
        return {"status": "INSUFFICIENT_EVIDENCE", "automatic_promotion": False,
                "pair_count": 0, "reasons": ["no matching paired device measurements"]}

    reasons = []
    pair_ids = [r["pair_id"] for r in subset]
    if len(pair_ids) != len(set(pair_ids)):
        reasons.append("duplicate pair_id: paired windows are not independent")
    if len(set(pair_ids)) < min_pairs:
        reasons.append(f"need at least {min_pairs} distinct paired device windows")
    if any(r["crash_count"] for r in subset):
        reasons.append("one or more candidate runs crashed")
    if any(not r["controlled"] for r in subset):
        reasons.append("one or more pairs were not controlled")
    if any(r["visual_validation"] != "pass" for r in subset):
        reasons.append("visual correctness is not validated for every pair")

    improvements = [math.log(r["baseline"]["frame_p95_ms"] /
                              r["candidate"]["frame_p95_ms"]) for r in subset]
    median_pct = (math.exp(statistics.median(improvements)) - 1) * 100
    lower_pct = (math.exp(_bootstrap_lower(improvements)) - 1) * 100
    worst_p50 = max(r["candidate"]["frame_p50_ms"] / r["baseline"]["frame_p50_ms"] - 1
                    for r in subset) * 100
    worst_gpu = max(r["candidate"]["gpu_p95_ms"] / r["baseline"]["gpu_p95_ms"] - 1
                    for r in subset) * 100
    if median_pct < 3.0:
        reasons.append("median frame-p95 improvement is below 3%")
    if lower_pct <= 0:
        reasons.append("one-sided 90% bootstrap lower bound is not positive")
    if worst_p50 > 2.0:
        reasons.append("frame-p50 regression exceeds 2% in at least one pair")
    if worst_gpu > 2.0:
        reasons.append("GPU-p95 regression exceeds 2% in at least one pair")

    return {
        "status": "READY_FOR_HUMAN_REVIEW" if not reasons else "NOT_READY",
        "automatic_promotion": False,
        "pair_count": len(set(pair_ids)),
        "median_frame_p95_improvement_pct": round(median_pct, 3),
        "bootstrap_90pct_lower_improvement_pct": round(lower_pct, 3),
        "worst_frame_p50_regression_pct": round(worst_p50, 3),
        "worst_gpu_p95_regression_pct": round(worst_gpu, 3),
        "reasons": reasons,
    }


def empty_plan():
    return {
        "schema_version": SCHEMA_VERSION,
        "report_type": "EXPERIMENT_PLAN_ONLY",
        "hardware_measurements": 0,
        "performance_claims": False,
        "search_space_size": 2 ** len(FEATURES),
        "features": list(FEATURES),
        "control_map": {
            "gmem_maximize": "A840_GMEM_MAXIMIZE build input",
            "gmem_lifetime_alias": "A840_GMEM_LIFETIME_ALIAS build input",
            "ubo_coalesce_64": "A840_UBO_COALESCE_64 build input",
            "sage_policy": "TU_A840_POLICY=sage versus default",
            "workload_genome": "TU_A840_WORKLOAD_GENOME=1 versus unset/0",
        },
        "fixed_features": {"nir_store_forward": "held constant until a safe build toggle and correctness matrix exist"},
        "baseline_config": bits_config((0,) * len(FEATURES)),
        "initial_candidates": initial_design(12),
        "policy": {
            "model": "Gaussian-process UCB with paired log frame-p95 ratios",
            "evidence_hierarchy": ["static", "compiler", "device"],
            "only_device_evidence_trains_performance_model": True,
            "promotion_requires_human_review": True,
            "default_minimum_pairs": 5,
            "median_frame_p95_gain_threshold_pct": 3.0,
            "max_frame_p50_or_gpu_p95_regression_pct": 2.0,
        },
        "note": "No Adreno 840 benchmark data is present; this is a plan, not a speed result.",
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    plan = commands.add_parser("plan")
    plan.add_argument("--output", required=True)
    recommend = commands.add_parser("recommend")
    recommend.add_argument("--ledger", required=True)
    recommend.add_argument("--workload", required=True)
    recommend.add_argument("--device", required=True)
    recommend.add_argument("--environment", required=True)
    recommend.add_argument("--limit", type=int, default=8)
    recommend.add_argument("--output", required=True)
    args = parser.parse_args()

    if args.command == "plan":
        report = empty_plan()
    else:
        rows = load_ledger(args.ledger)
        report = {
            "schema_version": SCHEMA_VERSION,
            "report_type": "CANDIDATE_RANKING",
            "hardware_measurement_count": sum(r["tier"] == "device" for r in rows),
            "scope": {"workload": args.workload, "device": args.device,
                      "environment": args.environment},
            "recommendations": suggest(rows, args.workload, args.device,
                                       args.environment, args.limit),
            "performance_claims": False,
        }
    output = Path(args.output)
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(json.dumps(report, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    print(f"wrote {output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
