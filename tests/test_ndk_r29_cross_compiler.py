from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]

class NDKR29CrossCompilerTests(unittest.TestCase):
    def test_android_build_uses_ndk_r29_clang_and_target(self):
        for name in ("build_turnip_legacy.sh", "build_turnip_perf.sh"):
            text = (ROOT / name).read_text()
            self.assertIn("$ndk/clang'", text, name)
            self.assertIn("$ndk/clang++'", text, name)
            self.assertIn("--target=aarch64-linux-android$sdkver", text, name)
            self.assertNotIn("aarch64-linux-android$sdkver-clang", text, name)
            self.assertIn("command -v ccache", text, name)

    def test_debug_symbols_add_g_to_target_compiler(self):
        text = (ROOT / "build_turnip_legacy.sh").read_text()
        self.assertIn("--target=aarch64-linux-android$sdkver', '-g'", text)

    def test_a840_workflow_reconstructs_and_verifies_pinned_inputs(self):
        text = (ROOT / ".github/workflows/build-a840v2.yml").read_text()
        self.assertIn("build-essential", text)
        self.assertIn("rebuild_mesa_source.py", text)
        self.assertIn("A840V2_SAFE_PIPELINE", text)
        self.assertIn("sha1sum --check", text)
        self.assertIn("ANDROID_API", text)

if __name__ == "__main__":
    unittest.main()
