from __future__ import annotations

import importlib.util
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
MODULE_PATH = ROOT / "performance/a840-forge/apply_a840_sage_policy.py"
SPEC = importlib.util.spec_from_file_location("a840_sage_policy", MODULE_PATH)
assert SPEC and SPEC.loader
MODULE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(MODULE)

FIXTURE = r"""
static void a840_telemetry_log(const char *, ...);
/** Configuration **/
struct tu_autotune::rp_history {
   struct adaptive_average { uint64_t count; uint64_t get() const { return 100; } };
   struct profiled_algo {
   private:
      constexpr static uint32_t PROBABILITY_MAX = 100, PROBABILITY_MID = 50;
      std::atomic<uint32_t> sysmem_probability = PROBABILITY_MID;
      bool should_reset = false;
      bool locked = false;
      uint64_t seed[2] { 1, 2 };
      bool is_sysmem_winning = false;
      uint64_t winning_since_ts = 0;
   public:
      void update(rp_history &history, bool immediate)
      {
         if (locked)
            return;
         auto &sysmem_ema = history.sysmem_rp_average;
         auto &gmem_ema = history.gmem_rp_average;
         uint32_t sysmem_prob = sysmem_probability.load(std::memory_order_relaxed);
         if (immediate) {
            sysmem_prob = 50;
         } else {
            if (sysmem_ema.count < 5 || gmem_ema.count < 5) {
               sysmem_prob = sysmem_ema.count < gmem_ema.count ? 80 : 20;
               should_reset = true;
            } else {
               uint64_t avg_sysmem = sysmem_ema.get();
               uint64_t avg_gmem = gmem_ema.get();
               uint64_t now = 1;
               bool current_sysmem_winning = avg_sysmem < avg_gmem;
               if (winning_since_ts == 0 || current_sysmem_winning != is_sysmem_winning) {
                  winning_since_ts = now;
                  is_sysmem_winning = current_sysmem_winning;
               }
               bool has_resolved = sysmem_prob == 1 || sysmem_prob == 99;
               bool enough_samples = sysmem_ema.count >= 15 && gmem_ema.count >= 15;
               uint64_t min_avg = 1, max_avg = 2;
               constexpr uint64_t MIN_LOCK_THRESHOLD = 1;
               uint64_t now_ts=2;
               constexpr uint32_t LOCK_PERCENT_DIFF = 30;
               constexpr uint64_t LOCK_TIME_WINDOW_NS = 1;
               if (has_resolved && enough_samples && max_avg >= MIN_LOCK_THRESHOLD &&
                   min_avg < max_avg && LOCK_PERCENT_DIFF && now_ts && LOCK_TIME_WINDOW_NS) {
                  locked = true;
               }
            }
         }
         sysmem_probability.store(sysmem_prob, std::memory_order_relaxed);
      }
      render_mode get_optimal_mode(rp_history &history)
      {
         uint32_t l_sysmem_probability = sysmem_probability.load(std::memory_order_relaxed);
         bool select_sysmem = (rand_xorshift128plus(seed) % PROBABILITY_MAX) < l_sysmem_probability;
         render_mode mode = select_sysmem ? render_mode::SYSMEM : render_mode::GMEM;
         return mode;
      }
   } profiled;
   adaptive_average sysmem_rp_average, gmem_rp_average;
   void process(rp_entry &entry, tu_autotune &at) {
      config_t at_config;
      if (at_config.is_enabled(algorithm::PROFILED) || at_config.is_enabled(algorithm::PROFILED_IMM)) {
         profiled.update(*this, at_config.is_enabled(algorithm::PROFILED_IMM));
      }
   }
};
tu_autotune::render_mode tu_autotune::get_optimal_mode(struct tu_cmd_buffer *cmd_buffer) {
  config_t config;
  rp_history &history = get_history();
  if (config.is_enabled(algorithm::PROFILED) || config.is_enabled(algorithm::PROFILED_IMM))
     return history.profiled.get_optimal_mode(history);
  return render_mode::GMEM;
}
"""


class A840SagePolicyTests(unittest.TestCase):
    def test_patch_installs_exactly_once_and_is_idempotent(self):
        patched = MODULE.patch_source(FIXTURE)
        self.assertEqual(patched.count(MODULE.MARKER), 1)
        self.assertIn("TU_A840_POLICY", patched)
        self.assertIn("a840_decision_count", patched)
        self.assertIn("a840_probe_interval", patched)
        self.assertIn("a840_sage_policy_enabled(at.device)", patched)
        self.assertIn("a840_sage_policy_enabled(cmd_buffer->device)", patched)
        self.assertEqual(MODULE.patch_source(patched), patched)

    def test_patch_rejects_missing_or_ambiguous_anchors(self):
        with self.assertRaises(RuntimeError):
            MODULE.patch_source(FIXTURE.replace("rand_xorshift128plus(seed)", "other_rng(seed)"))
        with self.assertRaises(RuntimeError):
            MODULE.patch_source(FIXTURE + FIXTURE)

    def test_training_balances_samples_deterministically(self):
        balance = 0
        sysmem = gmem = 0
        for _ in range(16):
            choose_sysmem, balance = MODULE.sage_next_training_mode(balance)
            if choose_sysmem:
                sysmem += 1
            else:
                gmem += 1
        self.assertEqual((sysmem, gmem), (8, 8))
        self.assertEqual(balance, 0)
        probability, trained = MODULE.sage_next_probability(50, 8, 8, 1000, 900, False)
        self.assertEqual(probability, 0)  # GMEM is 10% faster in the paired sample.
        self.assertTrue(trained)

    def test_atomic_training_reservation_stays_balanced_under_many_inflight_choices(self):
        balance = 0
        sysmem = gmem = 0
        for _ in range(10000):
            choose_sysmem, balance = MODULE.sage_next_training_mode(balance)
            if choose_sysmem:
                sysmem += 1
            else:
                gmem += 1
            self.assertLessEqual(abs(balance), 1)
        self.assertEqual(sysmem, 5000)
        self.assertEqual(gmem, 5000)
        self.assertIn("compare_exchange_weak", MODULE.SELECT_NEW)

    def test_policy_converges_to_faster_mode_after_training(self):
        probability, trained = MODULE.sage_next_probability(
            100, 8, 8, 1100, 900, False
        )
        self.assertEqual(probability, 0)
        self.assertTrue(trained)

    def test_hysteresis_rejects_small_noise_but_switches_on_real_drift(self):
        # Current preference is GMEM. A small apparent SYSMEM win is inside the deadband.
        probability, trained = MODULE.sage_next_probability(0, 40, 40, 920, 900, True)
        self.assertEqual(probability, 0)
        # A large and sustained measured advantage switches to SYSMEM.
        probability, _ = MODULE.sage_next_probability(0, 40, 40, 700, 1000, True)
        self.assertEqual(probability, 100)
        # And the reverse transition is supported too.
        probability, _ = MODULE.sage_next_probability(100, 40, 40, 1100, 700, True)
        self.assertEqual(probability, 0)

    def test_counterfactual_probe_cadence_is_exact(self):
        probes = [i for i in range(32) if MODULE.sage_should_probe(i)]
        self.assertEqual(probes, [15, 31])

    def test_probe_rate_tracks_decision_confidence(self):
        self.assertEqual(MODULE.sage_probe_interval(100, 104), 4)
        self.assertEqual(MODULE.sage_probe_interval(100, 110), 8)
        self.assertEqual(MODULE.sage_probe_interval(100, 120), 16)
        self.assertEqual(MODULE.sage_probe_interval(100, 140), 32)

    def test_invalid_policy_inputs_are_rejected(self):
        with self.assertRaises(ValueError):
            MODULE.sage_next_probability(101, 8, 8, 100, 90, True)
        with self.assertRaises(ValueError):
            MODULE.sage_should_probe(-1)
        with self.assertRaises(ValueError):
            MODULE.sage_probe_interval(-1, 10)

    def test_build_hook_installs_sage_after_timestamp_telemetry(self):
        common = (ROOT / "patches/common/apply_common.sh").read_text(encoding="utf-8")
        telemetry_pos = common.find("apply_a840_telemetry.py")
        sage_pos = common.find("apply_a840_sage_policy.py")
        audit_pos = common.find("audit_a840.py")
        self.assertGreaterEqual(telemetry_pos, 0)
        self.assertGreater(sage_pos, telemetry_pos)
        self.assertGreater(audit_pos, sage_pos)

    def test_a8xx_push_build_uses_the_last_experimental_profile(self):
        workflow = (ROOT / ".github/workflows/build-a840v2.yml").read_text(encoding="utf-8")
        self.assertIn("  push:\n    branches:\n      - A8xx", workflow)
        self.assertIn("github.event_name == 'push' && 'gen8-universal-plus' || inputs.variant", workflow)
        self.assertIn("github.event_name == 'push' && 'false' || inputs.a840_ubo_coalesce_64", workflow)
        self.assertIn("github.event_name == 'push' && 'true' || inputs.a840_gmem_maximize", workflow)
        self.assertIn("github.event_name == 'push' && 'true' || inputs.a840_gmem_lifetime_alias", workflow)
        self.assertIn("Snapshot patched A840 source for reproducible review", workflow)


if __name__ == "__main__":
    unittest.main(verbosity=2)