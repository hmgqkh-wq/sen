from __future__ import annotations
import importlib.util, json, tempfile, unittest
from pathlib import Path
ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("peanuts_log", ROOT / "performance/a840-forge/peanuts_log.py")
module = importlib.util.module_from_spec(spec); assert spec and spec.loader; spec.loader.exec_module(module)
BASE = """
[nxlaunch] env TU_A840_CONCURRENT_BINNING=0
[nxlaunch] [readiness] title: WARN; Turnip Adreno (TM) 840, Vulkan 1.4.370; driver turnip Mesa driver (Mesa 27.0.0-devel (git-4995265164)), driver ID 18, version x, custom driver Mesa_Turnip_A840v2_-_gen8-universal-plus; RAM 14.8 GiB
[nxlaunch] GPU driver: Mesa Turnip A840v2 - gen8-universal-plus (Vulkan 1.4.370)
[nxlaunch] game: /games/Ori and the Will of the Wisps.nup (.nup)
[dm] [vk] GPU time: timestamps at 52.08 ns a tick
[dm] [nvn] timing up to frame 300: frame time p50 15.68 / p95 20.87 / max 566.30 ms (299 frames); frame work p50 15.60 / p95 20.71 / max 566.26 ms; NVN submit+present p50 0.03 / p95 0.06 / max 26.75 ms; GPU p50 1.17 / p95 3.63 / max 6.26 ms (292 frames);
[dm] [vk] pace up to frame 324 (5.0 s): interval other 100 %; 64.5 fps; GPU busy p50/p90 1.2/1.4 ms, recording start to GPU end p50/p90 2.5/3.8 ms; GPU clock floor KGSL 100 % (0)
[dm] [nvn] frame interval up to frame 300: >16.7ms 89 / 299 frames, p99 35.90 ms
[dm] [nvn] on-screen up to frame 300: 288 frames, dropped 20 (discarded 0)
"""
CAND = BASE.replace("TU_A840_CONCURRENT_BINNING=0", "TU_A840_CONCURRENT_BINNING=1").replace("frame time p50 15.68 / p95 20.87", "frame time p50 14.80 / p95 19.00").replace("GPU p50 1.17 / p95 3.63", "GPU p50 1.10 / p95 3.20").replace("64.5 fps; GPU busy p50/p90 1.2/1.4", "68.0 fps; GPU busy p50/p90 1.1/1.3")
class PeanutsLogTests(unittest.TestCase):
    def test_extracts_a840_gpu_and_aggregate_metrics(self):
        r = module.analyze_text(BASE)
        self.assertEqual(r["target"]["gpu_name"], "Adreno 840")
        self.assertEqual(r["provenance"]["mesa_git_id"], "git-4995265164")
        self.assertEqual(r["measurements"]["timing_summary"]["frame_time_ms"]["p50"], 15.68)
        self.assertEqual(r["measurements"]["timing_summary"]["gpu_time_ms"]["p95"], 3.63)
        self.assertEqual(r["measurements"]["pace_summary"]["fps"], 64.5)
        self.assertEqual(r["trace_coverage"]["detail_level"], "aggregate_only")
    def test_env_is_not_proof_of_activation(self):
        r = module.analyze_text(CAND)
        self.assertTrue(r["environment"]["concurrent_binning_requested"])
        self.assertTrue(any("does not prove" in w for w in r["warnings"]))
    def test_rejects_non_a840_or_partial_log(self):
        with self.assertRaises(module.LogError): module.analyze_text(BASE.replace("Turnip Adreno (TM) 840", "Turnip Adreno (TM) 830"))
    def test_comparator_is_descriptive_and_reports_deltas(self):
        b, c = module.analyze_text(BASE), module.analyze_text(CAND)
        b["_raw_environment"] = {"TU_A840_CONCURRENT_BINNING": "0"}; c["_raw_environment"] = {"TU_A840_CONCURRENT_BINNING": "1"}
        r = module.compare_reports(b, c); d = {x["metric"]: x for x in r["metric_deltas"]}
        self.assertEqual(r["interpretation"]["status"], "descriptive_only")
        self.assertGreater(d["frame_time_p50_ms"]["improvement_percent"], 0)
        self.assertGreater(d["fps"]["improvement_percent"], 0)
    def test_cli_writes_json(self):
        with tempfile.TemporaryDirectory() as td:
            inp, out = Path(td)/"run.log", Path(td)/"run.json"; inp.write_text(BASE)
            self.assertEqual(module.main(["analyze", "--input", str(inp), "--output", str(out)]), 0)
            self.assertEqual(json.loads(out.read_text())["measurements"]["pace_summary"]["fps"], 64.5)
if __name__ == "__main__": unittest.main()
