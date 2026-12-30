import json
import tempfile
import unittest
from pathlib import Path

from learner import (
    FEATURES, RecordError, all_configs, bits_config, config_bits,
    empty_plan, load_ledger, promotion_gate, suggest, validate_record,
)


def make_row(i, config, ratio=0.95, tier="device", crash=0, p50_ratio=1.0,
             gpu_ratio=1.0, visual="pass", controlled=True):
    if tier != "device":
        return {"schema_version": 1, "record_id": f"static-{i}", "tier": tier,
                "config": config, "result": "pass"}
    baseline = {"frame_p50_ms": 8.0, "frame_p95_ms": 12.0,
                "gpu_p50_ms": 7.0, "gpu_p95_ms": 10.0}
    candidate = {"frame_p50_ms": 8.0 * p50_ratio,
                 "frame_p95_ms": 12.0 * ratio,
                 "gpu_p50_ms": 7.0,
                 "gpu_p95_ms": 10.0 * gpu_ratio}
    return {
        "schema_version": 1, "record_id": f"device-{i}", "tier": "device",
        "pair_id": f"pair-{i}", "device_fingerprint": "adreno840-test-profile",
        "workload_fingerprint": "ctr-track-workload-hash",
        "environment_fingerprint": "native-120hz-profile",
        "baseline_driver_sha256": "a" * 64,
        "candidate_driver_sha256": "b" * 64,
        "config": config, "controlled": controlled,
        "visual_validation": visual, "crash_count": crash,
        "baseline": baseline, "candidate": candidate,
    }


class LearnerTests(unittest.TestCase):
    def test_search_space_and_one_factor_screen(self):
        self.assertEqual(len(all_configs()), 32)
        report = empty_plan()
        self.assertEqual(report["hardware_measurements"], 0)
        self.assertFalse(report["performance_claims"])
        self.assertEqual(len(report["initial_candidates"]), 12)
        for config in report["initial_candidates"][:len(FEATURES)]:
            self.assertEqual(sum(config_bits(config)), 1)

    def test_schema_rejects_non_boolean_features(self):
        config = bits_config((0,) * len(FEATURES))
        config[FEATURES[0]] = 1
        with self.assertRaises(RecordError):
            validate_record({"schema_version": 1, "record_id": "bad",
                             "tier": "static", "config": config, "result": "pass"})

    def test_static_and_compiler_records_never_train_fps_model(self):
        config = all_configs()[1]
        rows = [validate_record(make_row(1, config, tier="static")),
                validate_record(make_row(2, config, tier="compiler"))]
        ranked = suggest(rows, "ctr-track-workload-hash", "adreno840-test-profile",
                         "native-120hz-profile", limit=6)
        self.assertEqual(len(ranked), 6)
        self.assertTrue(all(row["device_pairs"] == 0 for row in ranked))
        self.assertTrue(all(row["selection"] == "initial_factorial_screen" for row in ranked))

    def test_gp_ranks_measured_configuration_and_excludes_crashed_one(self):
        good = next(c for c in all_configs()
                    if c[FEATURES[0]] and not any(c[k] for k in FEATURES[1:]))
        bad = next(c for c in all_configs()
                   if c[FEATURES[1]] and not any(c[k] for k in (FEATURES[0], *FEATURES[2:])))
        rows = [validate_record(make_row(i, good, ratio=0.90 + (i % 3) * 0.002))
                for i in range(1, 7)]
        rows.append(validate_record(make_row(20, bad, ratio=0.8, crash=1)))
        ranked = suggest(rows, "ctr-track-workload-hash", "adreno840-test-profile",
                         "native-120hz-profile", limit=63)
        keys = [config_bits(row["config"]) for row in ranked]
        self.assertNotIn(config_bits(bad), keys)
        self.assertIn(config_bits(good), keys)
        self.assertGreater(ranked[0]["uncertainty_pct"], 0)

    def test_promotion_gate_requires_pairs_and_human_review(self):
        config = all_configs()[1]
        rows = [validate_record(make_row(i, config, ratio=0.94,
                                         p50_ratio=1.01, gpu_ratio=1.01))
                for i in range(1, 7)]
        result = promotion_gate(rows, config, "ctr-track-workload-hash",
                                "adreno840-test-profile", "native-120hz-profile", "b" * 64)
        self.assertEqual(result["status"], "READY_FOR_HUMAN_REVIEW")
        self.assertFalse(result["automatic_promotion"])
        self.assertGreater(result["bootstrap_90pct_lower_improvement_pct"], 0)

    def test_gate_rejects_crash_and_large_tail_regression(self):
        config = all_configs()[1]
        rows = [validate_record(make_row(i, config, ratio=0.90, p50_ratio=1.04,
                                         crash=1 if i == 1 else 0))
                for i in range(1, 7)]
        result = promotion_gate(rows, config, "ctr-track-workload-hash",
                                "adreno840-test-profile", "native-120hz-profile", "b" * 64)
        self.assertEqual(result["status"], "NOT_READY")
        self.assertTrue(any("crashed" in reason for reason in result["reasons"]))
        self.assertTrue(any("p50 regression" in reason for reason in result["reasons"]))

    def test_gate_rejects_duplicate_pair_ids(self):
        config = all_configs()[1]
        rows = [validate_record(make_row(i, config, ratio=0.94)) for i in range(1, 6)]
        rows[-1]["pair_id"] = rows[0]["pair_id"]
        result = promotion_gate(rows, config, "ctr-track-workload-hash",
                                "adreno840-test-profile", "native-120hz-profile", "b" * 64)
        self.assertEqual(result["status"], "NOT_READY")
        self.assertTrue(any("duplicate pair_id" in reason for reason in result["reasons"]))

    def test_ledger_round_trip(self):
        config = all_configs()[1]
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "ledger.jsonl"
            path.write_text("\n", encoding="utf-8")
            self.assertEqual(load_ledger(path), [])
            row = validate_record(make_row(1, config))
            path.write_text(json.dumps(row) + "\n", encoding="utf-8")
            self.assertEqual(len(load_ledger(path)), 1)


if __name__ == "__main__":
    unittest.main()
