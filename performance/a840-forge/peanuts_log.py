#!/usr/bin/env python3
"""A840 FORGE Peanuts Native log ingester and controlled A/B comparator.

Extracts explicit host-reported measurements only. It never infers a GPU
bottleneck from aggregate timings, nor treats an environment variable as
proof that a driver feature was activated.
"""
from __future__ import annotations
import argparse, gzip, json, re, sys
from pathlib import Path
from typing import Any

SCHEMA = "a840-forge-peanuts-log-v1"
READINESS = re.compile(r"\[readiness\].*?\b(?:WARN|OK)\s*;\s*(Turnip Adreno \(TM\) 840)\s*,\s*Vulkan\s+([^;]+);\s*driver\s+(.+?),\s*driver ID\s+(\d+)", re.I)
CUSTOM_DRIVER = re.compile(r"\bcustom driver\s+([^;]+)")
GPU_DRIVER = re.compile(r"\[nxlaunch\]\s+GPU driver:\s+(.+?)\s+\(Vulkan\s+")
GAME = re.compile(r"\bgame:\s+(.+?)\s+\(\.nup\)")
MESA_GIT = re.compile(r"\bMesa\s+[^()]*\((git-[0-9a-fA-F]+)\)")
GPU_TICK = re.compile(r"\bGPU time:\s+timestamps at\s+([\d.]+)\s+ns a tick")
TIMING = re.compile(
    r"\btiming up to frame\s+(?P<frame>\d+):\s*frame time p50\s+(?P<fp50>[\d.]+)\s*/\s*p95\s+(?P<fp95>[\d.]+)\s*/\s*max\s+(?P<fmax>[\d.]+)\s*ms\s*\((?P<frames>\d+) frames\);\s*"
    r"frame work p50\s+(?P<wp50>[\d.]+)\s*/\s*p95\s+(?P<wp95>[\d.]+)\s*/\s*max\s+(?P<wmax>[\d.]+)\s*ms;\s*"
    r"NVN submit\+present p50\s+(?P<sp50>[\d.]+)\s*/\s*p95\s+(?P<sp95>[\d.]+)\s*/\s*max\s+(?P<smax>[\d.]+)\s*ms;\s*"
    r"GPU p50\s+(?P<gp50>[\d.]+)\s*/\s*p95\s+(?P<gp95>[\d.]+)\s*/\s*max\s+(?P<gmax>[\d.]+)\s*ms\s*\((?P<gframes>\d+) frames\)", re.I)
PACE = re.compile(
    r"\bpace up to frame\s+(?P<frame>\d+)\s*\((?P<elapsed>[\d.]+)\s*s\):\s*interval\s+(?P<source>[A-Za-z0-9 _-]+?)\s+(?P<pct>[\d.]+)\s*%;\s*(?P<fps>[\d.]+)\s*fps;\s*GPU busy p50/p90\s+(?P<bp50>[\d.]+)/(?P<bp90>[\d.]+)\s*ms,\s*recording start to GPU end p50/p90\s+(?P<rp50>[\d.]+)/(?P<rp90>[\d.]+)\s*ms", re.I)
FRAME_INTERVAL = re.compile(r"\bframe interval up to frame\s+(\d+):\s*>16\.7ms\s+(\d+)\s*/\s*(\d+) frames,\s*p99\s+([\d.]+)\s*ms", re.I)
ONSCREEN = re.compile(r"\bon-screen up to frame\s+(\d+):\s*(\d+) frames,\s*dropped\s+(\d+)\s*\(discarded\s+(\d+)\)", re.I)
DIAGNOSTIC_ENV = {"DM_VK_GPUPROF", "DM_VK_SHADER_STATS", "MESA_GPU_TRACES", "MESA_GPU_TRACEFILE", "TU_GPU_TRACEPOINT"}

class LogError(ValueError):
    pass

def _last(pattern: re.Pattern[str], text: str):
    found = list(pattern.finditer(text))
    return found[-1] if found else None

def _read(path: Path) -> str:
    try:
        opener = gzip.open if path.suffix.lower() == ".gz" else open
        with opener(path, "rt", encoding="utf-8", errors="replace") as stream:
            return stream.read()
    except OSError as exc:
        raise LogError(f"cannot read {path}: {exc}") from exc

def _env(text: str) -> dict[str, str]:
    values = {}
    for line in text.splitlines():
        m = re.search(r"\[nxlaunch\]\s+env\s+([A-Z][A-Z0-9_]*)=(.*)$", line.strip())
        if m:
            values[m.group(1)] = m.group(2).strip()
    return values

def analyze_text(raw: str) -> dict[str, Any]:
    if not isinstance(raw, str) or not raw.strip():
        raise LogError("log is empty")
    text = re.sub(r"\s+", " ", raw)
    ready = _last(READINESS, text)
    if ready is None:
        raise LogError("no exact 'Turnip Adreno (TM) 840' readiness record; refusing non-A840 or partial log")
    env = _env(raw)
    custom, gpu_driver, game = (_last(p, text) for p in (CUSTOM_DRIVER, GPU_DRIVER, GAME))
    mesa_git, tick = _last(MESA_GIT, text), _last(GPU_TICK, text)
    tm = _last(TIMING, text)
    timing = None
    if tm:
        g = tm.groupdict()
        timing = {
            "summary_frame": int(g["frame"]), "sample_frames": int(g["frames"]),
            "frame_time_ms": {"p50": float(g["fp50"]), "p95": float(g["fp95"]), "max": float(g["fmax"])},
            "frame_work_ms": {"p50": float(g["wp50"]), "p95": float(g["wp95"]), "max": float(g["wmax"])},
            "submit_present_ms": {"p50": float(g["sp50"]), "p95": float(g["sp95"]), "max": float(g["smax"])},
            "gpu_time_ms": {"p50": float(g["gp50"]), "p95": float(g["gp95"]), "max": float(g["gmax"])},
            "gpu_sample_frames": int(g["gframes"]),
        }
    pm = _last(PACE, text)
    pace = None
    if pm:
        g = pm.groupdict()
        pace = {
            "summary_frame": int(g["frame"]), "elapsed_seconds": float(g["elapsed"]),
            "interval_source": g["source"].strip(), "interval_source_percent": float(g["pct"]),
            "fps": float(g["fps"]),
            "gpu_busy_ms": {"p50": float(g["bp50"]), "p90": float(g["bp90"])},
            "recording_start_to_gpu_end_ms": {"p50": float(g["rp50"]), "p90": float(g["rp90"])},
        }
    fim = _last(FRAME_INTERVAL, text)
    frame_interval = ({"summary_frame": int(fim[1]), "over_16_7ms_frames": int(fim[2]),
                       "sample_frames": int(fim[3]), "p99_ms": float(fim[4])} if fim else None)
    om = _last(ONSCREEN, text)
    onscreen = ({"summary_frame": int(om[1]), "frames": int(om[2]),
                 "dropped": int(om[3]), "discarded": int(om[4])} if om else None)
    requested = env.get("TU_A840_CONCURRENT_BINNING")
    render_trace = bool(re.search(r"\b(?:start|end)_render_pass\b|\"event\"\s*:\s*\"(?:start|end)_render_pass\"", raw))
    warnings = []
    if timing is None and pace is None:
        warnings.append("No aggregate GPU/frame timing summary was found.")
    if not render_trace:
        warnings.append("No per-render-pass u_trace interval is present; aggregate timings cannot identify the expensive render pass.")
    if requested == "1":
        warnings.append("TU_A840_CONCURRENT_BINNING=1 reached the process environment; that does not prove driver acceptance or activation.")
    if "MESA_GPU_TRACES" not in env and "MESA_GPU_TRACEFILE" not in env:
        warnings.append("Mesa u_trace capture was not configured in the recorded environment.")
    if custom is None:
        warnings.append("Custom driver label missing; use the build artifact manifest for exact chip-ID/source provenance.")
    return {
        "schema": SCHEMA,
        "target": {"gpu_name": "Adreno 840", "chip_id": None,
                   "chip_id_status": "not present in Peanuts readiness text; verify build artifact manifest"},
        "provenance": {
            "vulkan_version": ready.group(2).strip(), "mesa_driver_string": ready.group(3).strip(),
            "mesa_git_id": mesa_git.group(1) if mesa_git else None,
            "custom_driver": custom.group(1).strip() if custom else None,
            "selected_gpu_driver": gpu_driver.group(1).strip() if gpu_driver else None,
            "game_package_path": game.group(1).strip() if game else None,
            "gpu_timestamp_tick_ns": float(tick.group(1)) if tick else None,
        },
        "environment": {
            "concurrent_binning_requested": requested == "1", "concurrent_binning_value": requested,
            "gpuprof_value": env.get("DM_VK_GPUPROF"), "shader_stats_value": env.get("DM_VK_SHADER_STATS"),
            "mesa_gpu_traces": env.get("MESA_GPU_TRACES"), "mesa_gpu_tracefile": env.get("MESA_GPU_TRACEFILE"),
            "tu_gpu_tracepoint": env.get("TU_GPU_TRACEPOINT"),
        },
        "measurements": {"timing_summary": timing, "pace_summary": pace,
                         "frame_interval_summary": frame_interval, "onscreen_summary": onscreen},
        "trace_coverage": {"render_pass_u_trace_present": render_trace,
                            "detail_level": "render_pass_trace" if render_trace else "aggregate_only"},
        "warnings": warnings,
    }

def _metric(report: dict[str, Any], group: str, field: str, subfield: str | None = None):
    value = report.get("measurements", {}).get(group)
    if not isinstance(value, dict): return None
    value = value.get(field)
    if subfield is not None: value = value.get(subfield) if isinstance(value, dict) else None
    return float(value) if isinstance(value, (int, float)) else None

def compare_reports(base: dict[str, Any], cand: dict[str, Any]) -> dict[str, Any]:
    for label, obj in (("baseline", base), ("candidate", cand)):
        if obj.get("schema") != SCHEMA or obj.get("target", {}).get("gpu_name") != "Adreno 840":
            raise LogError(f"{label} is not a valid A840 Peanuts report")
    bp, cp = base.get("provenance", {}), cand.get("provenance", {})
    identity = ("mesa_git_id", "custom_driver", "selected_gpu_driver", "game_package_path")
    mismatches = [k for k in identity if bp.get(k) and cp.get(k) and bp[k] != cp[k]]
    be, ce = base.get("_raw_environment", {}), cand.get("_raw_environment", {})
    env_diffs = [{"key": k, "baseline": be.get(k), "candidate": ce.get(k)}
                 for k in sorted(set(be) | set(ce))
                 if be.get(k) != ce.get(k) and k != "TU_A840_CONCURRENT_BINNING" and k not in DIAGNOSTIC_ENV]
    specs = [
        ("frame_time_p50_ms", "timing_summary", "frame_time_ms", "p50", False),
        ("frame_time_p95_ms", "timing_summary", "frame_time_ms", "p95", False),
        ("gpu_time_p50_ms", "timing_summary", "gpu_time_ms", "p50", False),
        ("gpu_time_p95_ms", "timing_summary", "gpu_time_ms", "p95", False),
        ("gpu_busy_p50_ms", "pace_summary", "gpu_busy_ms", "p50", False),
        ("gpu_busy_p90_ms", "pace_summary", "gpu_busy_ms", "p90", False),
        ("fps", "pace_summary", "fps", None, True),
    ]
    deltas = []
    for name, group, field, sub, higher in specs:
        before, after = _metric(base, group, field, sub), _metric(cand, group, field, sub)
        if before is None or after is None or before == 0: continue
        delta = (after - before) / before * 100 if higher else (before - after) / before * 100
        deltas.append({"metric": name, "baseline": before, "candidate": after,
                       "improvement_percent": round(delta, 3), "positive_is_better": True})
    return {
        "schema": "a840-forge-ab-comparison-v1", "target": {"gpu_name": "Adreno 840"},
        "candidate_toggle": {"name": "TU_A840_CONCURRENT_BINNING",
                             "baseline_value": base.get("environment", {}).get("concurrent_binning_value"),
                             "candidate_value": cand.get("environment", {}).get("concurrent_binning_value")},
        "identity_mismatches": mismatches, "non_target_environment_differences": env_diffs,
        "metric_deltas": deltas,
        "interpretation": {"comparable_identity": not mismatches and not env_diffs,
                           "status": "descriptive_only",
                           "acceptance_rule": "A single pair is exploratory. Repeat at least three runs per mode in alternating order; require consistent frame-time and GPU-time changes and unchanged rendering correctness."},
    }

def _load(path: Path):
    raw = _read(path)
    report = analyze_text(raw)
    report["_raw_environment"] = _env(raw)
    return report

def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Analyze/compare A840 Peanuts Native logs")
    sub = parser.add_subparsers(dest="command", required=True)
    a = sub.add_parser("analyze"); a.add_argument("--input", required=True, type=Path); a.add_argument("--output", type=Path, default=Path("-"))
    c = sub.add_parser("compare"); c.add_argument("--baseline", required=True, type=Path); c.add_argument("--candidate", required=True, type=Path); c.add_argument("--output", type=Path, default=Path("-"))
    args = parser.parse_args(argv)
    try:
        if args.command == "analyze":
            report = _load(args.input); report.pop("_raw_environment", None)
        else: report = compare_reports(_load(args.baseline), _load(args.candidate))
        rendered = json.dumps(report, indent=2, sort_keys=True) + "\n"
        if str(args.output) == "-": sys.stdout.write(rendered)
        else: args.output.parent.mkdir(parents=True, exist_ok=True); args.output.write_text(rendered, encoding="utf-8")
        return 0
    except LogError as exc:
        print(f"[A840-FORGE][PEANUTS][ERROR] {exc}", file=sys.stderr); return 2

if __name__ == "__main__": raise SystemExit(main())
