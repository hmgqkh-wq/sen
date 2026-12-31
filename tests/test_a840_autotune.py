from __future__ import annotations

import importlib.util
import tempfile
import unittest
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
MODULE_DIR = ROOT / "performance/a840-forge"
sys.path.insert(0, str(MODULE_DIR))
SCRIPT = MODULE_DIR / "a840_autotune.py"
SPEC = importlib.util.spec_from_file_location("a840_autotune", SCRIPT)
MODULE = importlib.util.module_from_spec(SPEC)
assert SPEC and SPEC.loader
SPEC.loader.exec_module(MODULE)


def make_log(frame_p50: float, frame_p95: float, gpu_p50: float, gpu_p95: float,
             env: str = "TU_A840_TELEMETRY=1") -> str:
    env_lines = "\n".join(f"[nxlaunch] env {entry}" for entry in env.split("|"))
    return f"""\
[readiness] OK; Turnip Adreno (TM) 840, Vulkan 1.4.370; driver Mesa 27.0.0-devel, driver ID 13
custom driver A840-FORGE-test
[nxlaunch] GPU driver: Turnip (Vulkan 1.4.370)
[nxlaunch] game: /games/test.nup (.nup)
{env_lines}
timing up to frame 300: frame time p50 {frame_p50} / p95 {frame_p95} / max 20.0 ms (300 frames); frame work p50 5.0 / p95 8.0 / max 10.0 ms; NVN submit+present p50 1.0 / p95 2.0 / max 3.0 ms; GPU p50 {gpu_p50} / p95 {gpu_p95} / max 15.0 ms (300 frames)
frame interval up to frame 300: >16.7ms 3 / 300 frames, p99 18.0 ms
"""


class A840AutoTuneTests(unittest.TestCase):
    def _write_group(self, root: Path, prefix: str, metrics: tuple[float, float, float, float]):
        paths = []
        for i in range(3):
            path = root / f"{prefix}-{i}.log"
            path.write_text(make_log(*metrics), encoding="utf-8")
            paths.append(path)
        return paths

    def test_paired_evaluation_detects_repeatable_gpu_and_frame_gain(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            base = self._write_group(root, "base", (10, 15, 8, 12))
            cand = self._write_group(root, "cand", (9, 13, 7, 10))
            result = MODULE.evaluate(
                base, cand, candidate_id="compute", workload_id="ctr-track-a"
            )
            self.assertEqual(result["decision"]["status"], "validated_gain")
            self.assertGreater(result["metrics"]["gpu_time_p95"]["median"], 1.1)
            self.assertEqual(result["paired_runs"], 3)

    def test_rejects_unpaired_or_insufficient_runs(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            base = self._write_group(root, "base", (10, 15, 8, 12))
            with self.assertRaises(MODULE.AutotuneError):
                MODULE.evaluate(base[:2], base, candidate_id="compute", workload_id="x")
            with self.assertRaises(MODULE.AutotuneError):
                MODULE.evaluate(base, base[:2], candidate_id="compute", workload_id="x")

    def test_rejects_unapproved_environment_change(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            base = self._write_group(root, "base", (10, 15, 8, 12))
            cand = []
            for i in range(3):
                path = root / f"cand-{i}.log"
                path.write_text(
                    make_log(9, 13, 7, 10, "TU_A840_TELEMETRY=1|TU_A840_POLICY=sage"),
                    encoding="utf-8",
                )
                cand.append(path)
            with self.assertRaisesRegex(MODULE.AutotuneError, "TU_A840_POLICY"):
                MODULE.evaluate(base, cand, candidate_id="graphics", workload_id="x")
            result = MODULE.evaluate(
                base, cand, candidate_id="graphics", workload_id="x",
                allow_env_diff={"TU_A840_POLICY"},
            )
            self.assertEqual(result["decision"]["status"], "validated_gain")

    def test_ucb_explores_unmeasured_profile_before_repeating(self):
        history = [{
            "schema": "a840-forge-autotune-evaluation-v1",
            "candidate_id": "compute",
            "workload_id": "ctr-track-a",
            "metrics": {
                "frame_time_p95": {"median": 1.05},
                "gpu_time_p95": {"median": 1.10},
            },
        }]
        result = MODULE.suggest_next(
            history, workload_id="ctr-track-a",
            candidates=["compute", "graphics", "full"],
        )
        self.assertEqual(result["selected_candidate"], "graphics")
        self.assertEqual(result["method"], "deterministic_exploration")

    def test_ucb_recommendation_is_reproducible(self):
        history = []
        for candidate, speed in (("compute", 1.05), ("graphics", 1.12), ("full", 1.02)):
            for _ in range(4):
                history.append({
                    "schema": "a840-forge-autotune-evaluation-v1",
                    "candidate_id": candidate,
                    "workload_id": "scene-1",
                    "metrics": {
                        "frame_time_p95": {"median": speed},
                        "gpu_time_p95": {"median": speed},
                    },
                })
        first = MODULE.suggest_next(
            history, workload_id="scene-1", candidates=["compute", "graphics", "full"]
        )
        second = MODULE.suggest_next(
            history, workload_id="scene-1", candidates=["compute", "graphics", "full"]
        )
        self.assertEqual(first, second)
        self.assertEqual(first["method"], "upper_confidence_bound")


if __name__ == "__main__":
    unittest.main()
