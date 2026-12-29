from __future__ import annotations

import importlib.util
import json
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MODULE_PATH = ROOT / "performance/a840-forge/utrace.py"
spec = importlib.util.spec_from_file_location("a840_utrace", MODULE_PATH)
module = importlib.util.module_from_spec(spec)
assert spec and spec.loader
spec.loader.exec_module(module)


class A840UTraceTests(unittest.TestCase):
    def setUp(self):
        self.document = json.loads((ROOT / "examples/a840-forge-utrace.sample.json").read_text())

    def test_pairs_render_pass_and_compute_gpu_intervals(self):
        report = module.analyze(self.document)
        self.assertEqual(report["capture_summary"]["paired_intervals"], 3)
        rows = {x["tracepoint"]: x for x in report["intervals_by_total_duration"]}
        self.assertEqual(rows["render_pass"]["total_interval_ns"], 1_600_000)
        self.assertEqual(rows["render_pass"]["p50_ns"], 800_000)
        self.assertEqual(rows["compute"]["total_interval_ns"], 300_000)

    def test_batch_span_is_not_reported_as_gpu_busy(self):
        report = module.analyze(self.document)
        self.assertIn("trace span", " ".join(report["interpretation_limits"]))
        self.assertNotIn("gpu_busy_percent", report["capture_summary"])

    def test_rejects_non_a840_chip_id(self):
        self.document["device"]["chip_id"] = "0xffff44050a30"
        with self.assertRaises(module.TraceError):
            module.analyze(self.document)

    def test_rejects_unpaired_negative_or_malformed_intervals(self):
        events = self.document["trace"][0]["batches"][0]["events"]
        events[0]["time_ns"] = "2000000000"
        events[3]["time_ns"] = "1000000000"
        with self.assertRaises(module.TraceError):
            module.analyze(self.document)

    def test_incomplete_capture_is_reported_not_silently_dropped(self):
        self.document["trace"][0]["batches"][0]["events"].pop()
        report = module.analyze(self.document)
        self.assertGreater(report["capture_summary"]["unmatched_starts"], 0)
        self.assertTrue(report["warnings"])

    def test_cli_writes_report(self):
        with tempfile.TemporaryDirectory() as temp:
            input_path = Path(temp) / "trace.json"
            output_path = Path(temp) / "report.json"
            input_path.write_text(json.dumps(self.document))
            rc = module.main(["--input", str(input_path), "--output", str(output_path)])
            self.assertEqual(rc, 0)
            self.assertEqual(json.loads(output_path.read_text())["schema"], "a840-forge-utrace-analysis-v1")


if __name__ == "__main__":
    unittest.main()
