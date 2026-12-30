from __future__ import annotations

import importlib.util
import random
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "performance/a840-forge/learning_lab.py"
SPEC = importlib.util.spec_from_file_location("a840_learning_lab", SCRIPT)
assert SPEC and SPEC.loader
LAB = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(LAB)

CATALOG_PATH = ROOT / "performance/a840-forge/learning/hypotheses.json"
CATALOG = LAB._read_json(CATALOG_PATH)


def _record(pair_id: str, arm: str, values: list[int], *, correct: bool = True,
            workload_hash: str = "scene-abc", p95_values: list[int] | None = None) -> dict:
    samples = {
        "gpu_frame_time_ns": values,
        "frame_time_ns": values,
        "shader_instruction_count": [120, 122, 121],
        "max_vgpr": [32, 33, 32],
    }
    return {
        "schema": LAB.RECORD_SCHEMA,
        "experiment_id": "exp-01",
        "hypothesis_id": "GMEM-MAXMIN-CAPACITY",
        "pair_id": pair_id,
        "arm": arm,
        "device_id": "adreno-840-device-A",
        "workload_id": "ctr-fixed-scene",
        "workload_hash": workload_hash,
        "settings_hash": "settings-v1",
        "thermal_band": "stable",
        "benchmark_version": "bench-1",
        "mesa_commit": "6bdce2d3",
        "correctness_passed": correct,
        "samples": samples,
    }


class LearningLabTests(unittest.TestCase):
    def test_catalog_is_valid_and_unique(self):
        items = LAB.validate_catalog(CATALOG)
        self.assertGreaterEqual(len(items), 7)
        with self.assertRaises(LAB.LearningLabError):
            LAB.validate_catalog({"schema": "bad", "hypotheses": []})

    def test_controlled_improvement_is_detected_with_paired_ci(self):
        rows = []
        for index in range(12):
            base = [10_000, 10_100, 9_900, 10_050, 9_950]
            candidate = [9_500, 9_600, 9_450, 9_550, 9_500]
            rows.extend([
                _record("pair-" + str(index), "baseline", base),
                _record("pair-" + str(index), "candidate", candidate),
            ])
        report = LAB.compare_experiment(rows, min_pairs=5)
        self.assertEqual(report["decision"], "promising_controlled_improvement")
        self.assertGreater(report["metrics"]["gpu_frame_time_ns"]["median_improvement_pct"], 0)
        self.assertGreater(report["metrics"]["gpu_frame_time_ns"]["bootstrap_mean_ci_95_pct"][0], 0)

    def test_correctness_failure_is_a_hard_rejection(self):
        rows = []
        for index in range(6):
            rows.extend([
                _record("pair-" + str(index), "baseline", [10_000, 10_100]),
                _record("pair-" + str(index), "candidate", [9_000, 9_100], correct=index != 2),
            ])
        report = LAB.compare_experiment(rows)
        self.assertEqual(report["decision"], "reject_correctness_failure")

    def test_p95_regression_rejects_apparently_faster_median(self):
        rows = []
        for index in range(6):
            baseline = _record("pair-" + str(index), "baseline", [10_000, 10_100, 10_200, 10_300, 10_400])
            candidate = _record("pair-" + str(index), "candidate", [9_000, 9_100, 9_200, 11_500, 12_000])
            rows.extend([baseline, candidate])
        report = LAB.compare_experiment(rows)
        self.assertEqual(report["decision"], "reject_tail_latency_regression")

    def test_unmatched_workloads_are_excluded_not_mixed(self):
        rows = []
        for index in range(6):
            rows.append(_record("pair-" + str(index), "baseline", [10_000, 10_100]))
            rows.append(_record("pair-" + str(index), "candidate", [9_000, 9_100],
                                workload_hash="different" if index == 0 else "scene-abc"))
        report = LAB.compare_experiment(rows)
        self.assertEqual(report["comparison"]["matched_pairs"], 5)
        self.assertEqual(report["comparison"]["excluded_pairs"][0]["reason"], "comparison contract mismatch")

    def test_too_few_matched_pairs_fails_closed(self):
        rows = [
            _record("p0", "baseline", [10_000, 10_100]),
            _record("p0", "candidate", [9_000, 9_100]),
        ]
        with self.assertRaises(LAB.LearningLabError):
            LAB.compare_experiment(rows)

    def test_ranking_explores_unmeasured_hypotheses_and_uses_results(self):
        ranked_empty = LAB.rank_hypotheses(CATALOG, [])
        self.assertTrue(all(item["trials"] == 0 for item in ranked_empty))
        first_id = ranked_empty[0]["id"]
        report = {
            "hypothesis_id": first_id,
            "decision": "promising_controlled_improvement",
            "primary_metric": "gpu_frame_time_ns",
            "metrics": {"gpu_frame_time_ns": {"median_improvement_pct": 8.0}},
        }
        ranked_after = LAB.rank_hypotheses(CATALOG, [report])
        self.assertEqual(next(item for item in ranked_after if item["id"] == first_id)["trials"], 1)
        self.assertNotEqual([x["id"] for x in ranked_empty], [x["id"] for x in ranked_after])

    def test_bootstrap_is_reproducible(self):
        values = [1.0, 2.0, 3.0, 4.0, 5.0]
        self.assertEqual(
            LAB._bootstrap_mean_ci(values, seed=840),
            LAB._bootstrap_mean_ci(values, seed=840),
        )


if __name__ == "__main__":
    unittest.main(verbosity=2)
