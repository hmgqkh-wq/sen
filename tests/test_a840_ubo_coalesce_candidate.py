from __future__ import annotations

import hashlib
import importlib.util
import json
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "performance/a840-forge/apply_ubo_candidate.py"
PATCH = ROOT / "patches/a840/rebased/a840-ubo-coalesce-64.patch"
spec = importlib.util.spec_from_file_location("a840_ubo_candidate", SCRIPT)
candidate = importlib.util.module_from_spec(spec)
assert spec and spec.loader
spec.loader.exec_module(candidate)


class A840UboCoalesceCandidateTests(unittest.TestCase):
    def _mesa_fixture(self, root: Path) -> Path:
        ir3 = root / "src/freedreno/ir3"
        ir3.mkdir(parents=True)
        (ir3 / "ir3_compiler.h").write_text(
            "struct ir3_compiler {\n"
            "   bool coalesce_ubo_push_ranges;\n"
            "};\n",
            encoding="utf-8",
        )
        (ir3 / "ir3_compiler.c").write_text(
            "void init(struct ir3_compiler *compiler, const struct fd_dev_id *dev_id) {\n"
            "   compiler->coalesce_ubo_push_ranges = dev_id->chip_id == 0xffff44010000ull;\n"
            "}\n",
            encoding="utf-8",
        )
        (ir3 / "ir3_nir_analyze_ubo_ranges.c").write_text(
            "void analyze(struct ir3_compiler *compiler) {\n"
            "   uint32_t max_coalesce_gap = compiler->coalesce_ubo_push_ranges ? 128 : 0;\n"
            "}\n",
            encoding="utf-8",
        )
        return root

    def test_patch_applies_to_the_expected_universal_plus_context(self):
        with tempfile.TemporaryDirectory() as temp:
            mesa = self._mesa_fixture(Path(temp))
            result = subprocess.run(
                ["patch", "--batch", "-p1", "--fuzz=0", "--forward", "--no-backup-if-mismatch"],
                cwd=mesa, input=PATCH.read_bytes(), stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
            )
            self.assertEqual(result.returncode, 0, result.stdout.decode(errors="replace"))
            report = candidate.validate_source(mesa)
            self.assertEqual(report["status"], "pass")

    def test_candidate_keeps_a810_value_and_limits_a840_to_64_bytes(self):
        with tempfile.TemporaryDirectory() as temp:
            mesa = self._mesa_fixture(Path(temp))
            result = subprocess.run(
                ["patch", "--batch", "-p1", "--fuzz=0", "--forward", "--no-backup-if-mismatch"],
                cwd=mesa, input=PATCH.read_bytes(), stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
            )
            self.assertEqual(result.returncode, 0, result.stdout.decode(errors="replace"))
            compiler = (mesa / "src/freedreno/ir3/ir3_compiler.c").read_text()
            self.assertIn("0xffff44050A31ull ? 64", compiler)
            self.assertIn("0xffff44010000ull ? 128 : 0", compiler)

    def test_apply_candidate_updates_build_fingerprint_manifest(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            mesa = root / "mesa"
            self._mesa_fixture(mesa)
            (root / "patches/a840/rebased").mkdir(parents=True)
            (root / "patches/a840/rebased/a840-ubo-coalesce-64.patch").write_bytes(PATCH.read_bytes())
            base_path = root / "patches/a840/rebased/base.patch"
            base_path.write_bytes(b"base patch bytes\n")
            manifest_path = root / "patches/a840/rebased/manifest.json"
            manifest_path.write_text(json.dumps({
                "variants": {
                    "gen8-universal-plus": {
                        "patch": "patches/a840/rebased/base.patch",
                        "sha256": hashlib.sha256(base_path.read_bytes()).hexdigest(),
                        "size": base_path.stat().st_size,
                    }
                }
            }), encoding="utf-8")

            report = candidate.apply_candidate(root, mesa, "gen8-universal-plus")
            self.assertEqual(report["status"], "pass")
            updated = json.loads(manifest_path.read_text())
            entry = updated["variants"]["gen8-universal-plus"]
            self.assertEqual(entry["size"], base_path.stat().st_size)
            self.assertEqual(entry["sha256"], hashlib.sha256(base_path.read_bytes()).hexdigest())
            self.assertNotEqual(entry["sha256"], hashlib.sha256(b"base patch bytes\n").hexdigest())

    def test_candidate_refuses_other_base_variants(self):
        with tempfile.TemporaryDirectory() as temp:
            with self.assertRaises(candidate.CandidateError):
                candidate.apply_candidate(Path(temp), Path(temp), "gen8-full")

    def test_workflow_exposes_candidate_as_opt_in_and_common_hook_applies_it(self):
        workflow = (ROOT / ".github/workflows/build-a840v2.yml").read_text()
        common = (ROOT / "patches/common/apply_common.sh").read_text()
        self.assertIn("a840_ubo_coalesce_64:", workflow)
        self.assertIn("type: boolean", workflow)
        self.assertIn("default: false", workflow)
        self.assertIn("A840_UBO_COALESCE_64", common)
        self.assertIn("apply_ubo_candidate.py", common)

    def test_candidate_validator_rejects_missing_exact_a840_guard(self):
        with tempfile.TemporaryDirectory() as temp:
            mesa = self._mesa_fixture(Path(temp))
            with self.assertRaises(candidate.CandidateError):
                candidate.validate_source(mesa)


if __name__ == "__main__":
    unittest.main()
