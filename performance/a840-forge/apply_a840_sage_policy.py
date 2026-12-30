#!/usr/bin/env python3
"""Install the opt-in A840 SAGE profiled render-mode policy.

SAGE (Sample-balanced Adaptive GMEM Engine) replaces randomized 5%-step
exploration for the exact Adreno 840 with deterministic paired warm-up,
hysteretic winner selection, and periodic counterfactual probes.
"""
from __future__ import annotations

import argparse
from pathlib import Path
import re
import sys

RELATIVE_PATH = Path("src/freedreno/vulkan/tu_autotune.cc")
MARKER = "A840 FORGE: SAGE sample-balanced adaptive render-mode policy v1"
CHIP_ID = "0xffff44050A31"

POLICY_HELPER = r"""
/* A840 FORGE: SAGE sample-balanced adaptive render-mode policy v1
 * Device-guarded and opt-in. Uses the existing timestamp metrics only.
 */
static bool
a840_sage_policy_enabled(const struct tu_device *device)
{
   static const bool requested = []() {
      const char *value = os_get_option("TU_A840_POLICY");
      return value && std::string_view(value) == "sage";
   }();

   const bool enabled = requested && device && device->physical_device &&
                        device->physical_device->dev_id.chip_id == 0xffff44050A31;
   if (enabled) {
      static std::atomic<bool> active_logged { false };
      bool expected = false;
      if (active_logged.compare_exchange_strong(expected, true, std::memory_order_relaxed))
         a840_telemetry_log("[A840-SAGE][ACTIVE] chip_id=0xffff44050A31 policy=sample-balanced-hysteresis probe_interval=adaptive training_samples=8");
   }
   return enabled;
}

"""

FIELD_ANCHOR = "std::atomic<uint32_t> sysmem_probability = PROBABILITY_MID;"
FIELD_REPLACEMENT = FIELD_ANCHOR + r"""
   /* SAGE: per-render-pass counter for deterministic counterfactual probes. */
   std::atomic<uint32_t> a840_decision_count { 0 };
   std::atomic<uint32_t> a840_probe_interval { 16 };
   /* Signed issued-sample balance. CAS makes concurrent command recording
    * reserve alternating GMEM/SYSMEM training slots without overbooking. */
   std::atomic<int32_t> a840_training_balance { 0 };
   std::atomic<bool> a840_training_complete { false };"""

UPDATE_SIGNATURE = "void update(rp_history &history, bool immediate)"
UPDATE_SIGNATURE_NEW = "void update(rp_history &history, bool immediate, bool a840_policy)"
GET_SIGNATURE = "render_mode get_optimal_mode(rp_history &history)"
GET_SIGNATURE_NEW = "render_mode get_optimal_mode(rp_history &history, bool a840_policy)"

UPDATE_CALL_OLD = "profiled.update(*this, at_config.is_enabled(algorithm::PROFILED_IMM));"
UPDATE_CALL_NEW = (
    "profiled.update(*this, at_config.is_enabled(algorithm::PROFILED_IMM), "
    "at_config.is_enabled(algorithm::PROFILED) && a840_sage_policy_enabled(at.device));"
)
GET_CALL_OLD = "return history.profiled.get_optimal_mode(history);"
GET_CALL_NEW = (
    "return history.profiled.get_optimal_mode(\n"
    "       history, config.is_enabled(algorithm::PROFILED) &&\n"
    "       a840_sage_policy_enabled(cmd_buffer->device));"
)

SELECT_OLD = (
    "bool select_sysmem = (rand_xorshift128plus(seed) % PROBABILITY_MAX) < l_sysmem_probability;"
)
SELECT_NEW = r"""
bool select_sysmem;
      if (a840_policy) {
         const uint32_t decision = a840_decision_count.fetch_add(1, std::memory_order_relaxed);
         if (!a840_training_complete.load(std::memory_order_acquire)) {
            /* Count issued choices, not just completed GPU samples: timestamp
             * retirement is asynchronous and several RPs may be in flight. */
            int32_t balance = a840_training_balance.load(std::memory_order_relaxed);
            do {
               select_sysmem = balance <= 0;
            } while (!a840_training_balance.compare_exchange_weak(
               balance, balance + (select_sysmem ? 1 : -1),
               std::memory_order_relaxed, std::memory_order_relaxed));
         } else {
            const bool preferred_sysmem = l_sysmem_probability == PROBABILITY_MAX;
            /* Probe more often for near-ties; exploit longer when one path clearly wins. */
            const uint32_t interval = a840_probe_interval.load(std::memory_order_relaxed);
            const bool probe = interval >= 2 && ((decision + 1) % interval) == 0;
            select_sysmem = probe ? !preferred_sysmem : preferred_sysmem;
         }
      } else {
         select_sysmem = (rand_xorshift128plus(seed) % PROBABILITY_MAX) < l_sysmem_probability;
      }"""

SAGE_UPDATE = r"""bool a840_new_training_complete = false;
      if (a840_policy && !immediate) {
         constexpr uint32_t A840_TRAINING_SAMPLES = 8;
         constexpr uint64_t A840_MIN_SWITCH_TICKS = (uint64_t) GPU_TICKS_PER_US * 20;
         constexpr uint32_t A840_SWITCH_PERCENT = 5;

         const uint32_t previous_probability = sysmem_probability.load(std::memory_order_relaxed);
         const bool was_training_complete = a840_training_complete.load(std::memory_order_acquire);
         const uint64_t sysmem_samples = sysmem_ema.count;
         const uint64_t gmem_samples = gmem_ema.count;

         if (!was_training_complete &&
             (sysmem_samples < A840_TRAINING_SAMPLES ||
              gmem_samples < A840_TRAINING_SAMPLES)) {
            /* Selection is balanced by an atomic issued-sample reservation in get_optimal_mode(). */
            sysmem_prob = PROBABILITY_MID;
         } else {
            const uint64_t avg_sysmem = sysmem_ema.get();
            const uint64_t avg_gmem = gmem_ema.get();
            const uint64_t max_avg = MAX2(avg_sysmem, avg_gmem);
            const uint64_t min_avg = MIN2(avg_sysmem, avg_gmem);
            const uint64_t difference_percent =
               max_avg ? ((max_avg - min_avg) * 100) / max_avg : 0;
            const uint32_t next_probe_interval =
               difference_percent <= 5 ? 4 :
               difference_percent <= 12 ? 8 :
               difference_percent <= 25 ? 16 : 32;
            a840_probe_interval.store(next_probe_interval, std::memory_order_relaxed);

            if (!was_training_complete) {
               /* First decision is based on balanced, completed GPU samples. */
               sysmem_prob = avg_sysmem <= avg_gmem ? PROBABILITY_MAX : 0;
               a840_new_training_complete = true;
               a840_decision_count.store(0, std::memory_order_relaxed);
               a840_telemetry_log(
                  "[A840-SAGE][TRAINED] hash=%016" PRIx64
                  " prefer=%s gmem_us=%" PRIu64 " sysmem_us=%" PRIu64
                  " samples=%" PRIu64 "/%" PRIu64 " probe_interval=%u",
                  history.hash, sysmem_prob == PROBABILITY_MAX ? "SYSMEM" : "GMEM",
                  ticks_to_us(avg_gmem), ticks_to_us(avg_sysmem),
                  gmem_samples, sysmem_samples, next_probe_interval);
            } else {
               /* Freeze the upstream probability ramp: only a statistically
                * meaningful reversal may change the selected mode. */
               bool prefer_sysmem = previous_probability >= PROBABILITY_MID;
               if (prefer_sysmem && avg_gmem < avg_sysmem) {
                  const uint64_t delta = avg_sysmem - avg_gmem;
                  const uint64_t margin = MAX2(A840_MIN_SWITCH_TICKS,
                                                (avg_sysmem * A840_SWITCH_PERCENT) / 100);
                  if (delta > margin)
                     prefer_sysmem = false;
               } else if (!prefer_sysmem && avg_sysmem < avg_gmem) {
                  const uint64_t delta = avg_gmem - avg_sysmem;
                  const uint64_t margin = MAX2(A840_MIN_SWITCH_TICKS,
                                                (avg_gmem * A840_SWITCH_PERCENT) / 100);
                  if (delta > margin)
                     prefer_sysmem = true;
               }

               sysmem_prob = prefer_sysmem ? PROBABILITY_MAX : 0;
               const bool previous_prefer_sysmem = previous_probability >= PROBABILITY_MID;
               if (previous_prefer_sysmem != prefer_sysmem) {
                  a840_telemetry_log(
                     "[A840-SAGE][SWITCH] hash=%016" PRIx64
                     " prefer=%s gmem_us=%" PRIu64 " sysmem_us=%" PRIu64
                     " samples=%" PRIu64 "/%" PRIu64 " probe_interval=%u",
                     history.hash, prefer_sysmem ? "SYSMEM" : "GMEM",
                     ticks_to_us(avg_gmem), ticks_to_us(avg_sysmem),
                     gmem_samples, sysmem_samples, next_probe_interval);
               }
            }
         }
      }

"""


def _matching_delimiter(source: str, opening: int, left: str, right: str) -> int:
    depth = 0
    i = opening
    state = "code"
    while i < len(source):
        ch = source[i]
        nxt = source[i + 1] if i + 1 < len(source) else ""
        if state == "line":
            if ch == "\n":
                state = "code"
        elif state == "block":
            if ch == "*" and nxt == "/":
                state = "code"
                i += 1
        elif state in ("string", "char"):
            if ch == "\\":
                i += 1
            elif (state == "string" and ch == '"') or (state == "char" and ch == "'"):
                state = "code"
        else:
            if ch == "/" and nxt == "/":
                state = "line"
                i += 1
            elif ch == "/" and nxt == "*":
                state = "block"
                i += 1
            elif ch == '"':
                state = "string"
            elif ch == "'":
                state = "char"
            elif ch == left:
                depth += 1
            elif ch == right:
                depth -= 1
                if depth == 0:
                    return i
        i += 1
    return -1


def _method_span(source: str, scope_start: int, scope_end: int, signature: str) -> tuple[int, int, int]:
    scope = source[scope_start:scope_end]
    if scope.count(signature) != 1:
        raise RuntimeError(f"expected exactly one {signature!r}; found {scope.count(signature)}")
    start = scope_start + scope.index(signature)
    opening = source.find("{", start + len(signature))
    if opening < 0 or opening >= scope_end:
        raise RuntimeError(f"cannot find body for {signature!r}")
    closing = _matching_delimiter(source, opening, "{", "}")
    if closing < 0 or closing >= scope_end:
        raise RuntimeError(f"cannot find closing brace for {signature!r}")
    return start, opening, closing


def _replace_once(source: str, old: str, new: str, label: str) -> str:
    count = source.count(old)
    if count != 1:
        raise RuntimeError(f"expected exactly one {label} anchor; found {count}")
    return source.replace(old, new, 1)


def patch_source(source: str) -> str:
    if MARKER in source:
        required = (
            "a840_sage_policy_enabled",
            'os_get_option("TU_A840_POLICY")',
            "a840_decision_count",
            "a840_training_complete",
            "a840_training_balance",
            "compare_exchange_weak",
            "a840_training_complete.load(std::memory_order_acquire)",
            "a840_new_training_complete = true",
            "a840_training_complete.store(true, std::memory_order_release)",
            "A840_TRAINING_SAMPLES = 8",
            "A840_SWITCH_PERCENT = 5",
            "a840_probe_interval",
            "difference_percent <= 12 ? 8",
            "[A840-SAGE][ACTIVE]",
            "[A840-SAGE][TRAINED]",
            "[A840-SAGE][SWITCH]",
            "profiled.update(*this, at_config.is_enabled(algorithm::PROFILED_IMM),",
            "a840_sage_policy_enabled(cmd_buffer->device)",
        )
        missing = [token for token in required if token not in source]
        if source.count(MARKER) != 1 or missing:
            raise RuntimeError("existing SAGE patch is incomplete: " + ", ".join(missing))
        return source

    source = _replace_once(source, "/** Configuration **/", POLICY_HELPER + "/** Configuration **/", "configuration anchor")

    struct_marker = "struct profiled_algo {"
    if source.count(struct_marker) != 1:
        raise RuntimeError("expected exactly one profiled_algo struct")
    struct_start = source.index(struct_marker)
    struct_open = source.find("{", struct_start)
    struct_close = _matching_delimiter(source, struct_open, "{", "}")
    if struct_close < 0:
        raise RuntimeError("cannot find closing brace of profiled_algo")

    class_body = source[struct_start:struct_close]
    class_body = _replace_once(class_body, FIELD_ANCHOR, FIELD_REPLACEMENT, "SAGE decision state")
    source = source[:struct_start] + class_body + source[struct_close:]

    source = _replace_once(source, UPDATE_SIGNATURE, UPDATE_SIGNATURE_NEW, "profiled update signature")
    source = _replace_once(source, GET_SIGNATURE, GET_SIGNATURE_NEW, "profiled selection signature")

    struct_open = source.find("{", struct_start)
    struct_close = _matching_delimiter(source, struct_open, "{", "}")
    if struct_close < 0:
        raise RuntimeError("cannot reparse profiled_algo after state insertion")

    _, update_open, update_close = _method_span(source, struct_start, struct_close, UPDATE_SIGNATURE_NEW)
    update_body = source[update_open:update_close + 1]
    lock_pattern = re.compile(r"if \(locked\)\s*return;")
    if len(list(lock_pattern.finditer(update_body))) != 1:
        raise RuntimeError("expected exactly one profiled lock early-return")
    update_body = lock_pattern.sub("if (locked && !a840_policy)\n            return;", update_body, count=1)
    update_body = _replace_once(
        update_body,
        "if (has_resolved && enough_samples && max_avg >= MIN_LOCK_THRESHOLD &&",
        "if (!a840_policy && has_resolved && enough_samples && max_avg >= MIN_LOCK_THRESHOLD &&",
        "legacy long-term lock guard",
    )
    update_body = _replace_once(
        update_body,
        "sysmem_probability.store(sysmem_prob, std::memory_order_relaxed);",
        SAGE_UPDATE +
        "sysmem_probability.store(sysmem_prob, std::memory_order_relaxed);\n"
        "      if (a840_new_training_complete)\n"
        "         a840_training_complete.store(true, std::memory_order_release);",
        "SAGE policy update point",
    )
    source = source[:update_open] + update_body + source[update_close + 1:]

    struct_open = source.find("{", struct_start)
    struct_close = _matching_delimiter(source, struct_open, "{", "}")
    _, get_open, get_close = _method_span(source, struct_start, struct_close, GET_SIGNATURE_NEW)
    get_body = source[get_open:get_close + 1]
    get_body = _replace_once(get_body, SELECT_OLD, SELECT_NEW, "profiled selection expression")
    source = source[:get_open] + get_body + source[get_close + 1:]

    source = _replace_once(source, UPDATE_CALL_OLD, UPDATE_CALL_NEW, "profiled update call")
    source = _replace_once(source, GET_CALL_OLD, GET_CALL_NEW, "profiled selection call")

    required = (
        MARKER,
        "a840_sage_policy_enabled",
        "a840_decision_count",
        "a840_training_complete",
        "a840_training_balance",
        "compare_exchange_weak",
        "a840_new_training_complete = true",
        "a840_training_complete.store(true, std::memory_order_release)",
        "if (locked && !a840_policy)",
        "if (!a840_policy && has_resolved",
        "A840_TRAINING_SAMPLES = 8",
        "A840_SWITCH_PERCENT = 5",
        "a840_probe_interval",
        "difference_percent <= 12 ? 8",
        "[A840-SAGE][ACTIVE]",
        "[A840-SAGE][TRAINED]",
        "[A840-SAGE][SWITCH]",
        "a840_sage_policy_enabled(at.device)",
        "a840_sage_policy_enabled(cmd_buffer->device)",
    )
    missing = [token for token in required if token not in source]
    if missing or source.count(MARKER) != 1:
        raise RuntimeError("post-patch validation failed: " + ", ".join(missing or ["non-unique marker"]))
    return source


def sage_next_probability(
    current_probability: int,
    sysmem_samples: int,
    gmem_samples: int,
    avg_sysmem_us: int,
    avg_gmem_us: int,
    training_complete: bool,
    *,
    training_samples: int = 8,
    min_switch_us: int = 20,
    switch_percent: int = 5,
) -> tuple[int, bool]:
    """Reference model of the SAGE update; probability 100 means SYSMEM."""
    if not (0 <= current_probability <= 100):
        raise ValueError("probability must be in [0, 100]")
    if min(sysmem_samples, gmem_samples, avg_sysmem_us, avg_gmem_us) < 0:
        raise ValueError("sample counts and averages must be non-negative")
    if not training_complete and (sysmem_samples < training_samples or gmem_samples < training_samples):
        return 50, False
    if not training_complete:
        return (100 if avg_sysmem_us <= avg_gmem_us else 0), True
    if current_probability == 50:
        return (100 if avg_sysmem_us <= avg_gmem_us else 0), training_complete
    if current_probability == 100 and avg_gmem_us < avg_sysmem_us:
        delta = avg_sysmem_us - avg_gmem_us
        margin = max(min_switch_us, avg_sysmem_us * switch_percent // 100)
        if delta > margin:
            return 0, training_complete
    elif current_probability == 0 and avg_sysmem_us < avg_gmem_us:
        delta = avg_gmem_us - avg_sysmem_us
        margin = max(min_switch_us, avg_gmem_us * switch_percent // 100)
        if delta > margin:
            return 100, training_complete
    return current_probability, training_complete


def sage_next_training_mode(balance: int) -> tuple[bool, int]:
    """Reserve the less-issued mode; True means SYSMEM, with |balance| <= 1."""
    select_sysmem = balance <= 0
    updated = balance + (1 if select_sysmem else -1)
    return select_sysmem, updated


def sage_probe_interval(avg_sysmem_us: int, avg_gmem_us: int) -> int:
    """Probe interval: 4/8/16/32 as the measured modes diverge."""
    if min(avg_sysmem_us, avg_gmem_us) < 0:
        raise ValueError("averages must be non-negative")
    maximum = max(avg_sysmem_us, avg_gmem_us)
    difference_percent = ((maximum - min(avg_sysmem_us, avg_gmem_us)) * 100 // maximum
                          if maximum else 0)
    if difference_percent <= 5:
        return 4
    if difference_percent <= 12:
        return 8
    if difference_percent <= 25:
        return 16
    return 32


def sage_should_probe(decision_index: int, *, interval: int = 16) -> bool:
    if decision_index < 0 or interval < 2:
        raise ValueError("decision index must be non-negative and interval at least two")
    return (decision_index + 1) % interval == 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mesa-dir", required=True, type=Path)
    args = parser.parse_args(argv)
    path = args.mesa_dir / RELATIVE_PATH
    try:
        original = path.read_text(encoding="utf-8")
        updated = patch_source(original)
        changed = updated != original
        if changed:
            path.write_text(updated, encoding="utf-8")
        print("[A840-FORGE] SAGE profiled render-mode policy " + ("installed" if changed else "already installed"))
    except (OSError, RuntimeError) as exc:
        print(f"[A840-FORGE][ERROR] {exc}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())