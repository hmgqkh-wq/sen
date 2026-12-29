#!/usr/bin/env python3
"""A840 FORGE: fail-closed hardware audit and workload-genome tools.

This first implementation is deliberately A840-only. It does not change GPU
behavior unless the explicit `fix-concurrent-binning` command is requested.
"""
from __future__ import annotations

import argparse
import json
import math
import re
import sys
from pathlib import Path
from typing import Any

A840_CHIP_ID = 0xFFFF44050A31
A840_CHIP_ID_TEXT = f"0x{A840_CHIP_ID:012x}"
TRACE_SCHEMA = "a840-forge-trace-v1"


class ForgeError(RuntimeError):
    """Input or source tree does not satisfy the A840 FORGE contract."""


def _read(path: Path) -> str:
    try:
        return path.read_text(encoding="utf-8")
    except OSError as exc:
        raise ForgeError(f"cannot read {path}: {exc}") from exc


def _extract_a840_device_block(source: str) -> str:
    needles = (
        'GPUId(chip_id=0xffff44050A31, name="Adreno (TM) 840")',
        "GPUId(chip_id=0xFFFF44050A31, name=\"Adreno (TM) 840\")",
    )
    positions = [source.find(n) for n in needles]
    positions = [p for p in positions if p >= 0]
    if len(positions) != 1:
        raise ForgeError(
            "expected exactly one Mesa device entry for A840 chip ID "
            f"{A840_CHIP_ID_TEXT}; found {len(positions)}"
        )
    pos = positions[0]
    start = source.rfind("add_gpus([", 0, pos)
    end = source.find("\n    ))", pos)
    if start < 0 or end < 0:
        raise ForgeError("could not isolate the A840 add_gpus() device block")
    block = source[start:end]
    if "0xffff44050A31" not in block and "0xFFFF44050A31" not in block:
        raise ForgeError("isolated Mesa block does not contain the exact A840 ID")
    return block


def _int_property(block: str, name: str) -> int | None:
    match = re.search(rf"\b{re.escape(name)}\s*=\s*(\d+)\s*(?:,|$)", block, re.M)
    if match:
        return int(match.group(1))
    match = re.search(
        rf"\b{re.escape(name)}\s*=\s*(\d+)\s*\*\s*1024\s*\*\s*1024",
        block,
    )
    if match:
        return int(match.group(1)) * 1024 * 1024
    match = re.search(
        rf"\b{re.escape(name)}\s*=\s*(\d+)\s*\*\s*1024",
        block,
    )
    if match:
        return int(match.group(1)) * 1024
    return None


def _source_has_guarded_no_binning(device_source: str) -> bool:
    """Recognize the FORGE guarded form, not merely a nearby arbitrary if."""
    return (
        "const bool a840_concurrent_binning_allowed" in device_source
        and re.search(
            r"if\s*\(\s*!a840_concurrent_binning_allowed\s*\)\s*"
            r"tu_env\.debug\s*\|=\s*TU_DEBUG_NO_CONCURRENT_BINNING\s*;",
            device_source,
        ) is not None
    )


def audit_mesa_tree(mesa_dir: Path) -> dict[str, Any]:
    devices_path = mesa_dir / "src/freedreno/common/freedreno_devices.py"
    tu_device_path = mesa_dir / "src/freedreno/vulkan/tu_device.cc"
    devices = _read(devices_path)
    tu_device = _read(tu_device_path)
    block = _extract_a840_device_block(devices)

    base_start = devices.find("a8xx_base = GPUProps(")
    base_end = devices.find("\na8xx_base_raw_magic_regs", base_start)
    if base_start < 0 or base_end < 0:
        raise ForgeError("could not isolate Mesa's A8xx base GPUProps block")
    base_block = devices[base_start:base_end]

    props: dict[str, Any] = {
        "gmem_bytes": _int_property(block, "gmem_size"),
        "num_ccu": _int_property(block, "num_ccu"),
        "num_slices": _int_property(block, "num_slices"),
        "cs_shared_mem_bytes": _int_property(block, "cs_shared_mem_size"),
        "max_waves": _int_property(block, "max_waves"),
        "max_workgroup_waves": _int_property(block, "max_wg_waves"),
        "supports_double_threadsize_false": base_block.count("supports_double_threadsize = False,") == 1,
        "supports_double_threadsize_true": "supports_double_threadsize = True," in base_block,
    }

    findings: list[dict[str, str]] = []
    missing = [key for key, value in props.items() if value is None]
    if missing:
        findings.append({
            "severity": "error",
            "code": "A840_PROFILE_FIELDS_MISSING",
            "message": "Missing or unrecognized A840 profile fields: " + ", ".join(missing),
        })

    slices = props["num_slices"]
    ccus = props["num_ccu"]
    gmem = props["gmem_bytes"]
    known_profiles = {
        (2, 4, 12 * 1024 * 1024),
        (3, 6, 18 * 1024 * 1024),
    }
    if slices is not None and ccus is not None and gmem is not None:
        if (slices, ccus, gmem) not in known_profiles:
            findings.append({
                "severity": "error",
                "code": "A840_SKU_PROFILE_UNRECOGNIZED",
                "message": (
                    "A840 slice/CCU/GMEM tuple is not one of the explicitly "
                    "reviewed profiles; do not infer a SKU configuration."
                ),
            })

    if props["supports_double_threadsize_true"] or not props["supports_double_threadsize_false"]:
        findings.append({
            "severity": "error",
            "code": "A840_UNSAFE_DOUBLE_THREADSIZE",
            "message": "A840 must retain supports_double_threadsize=False in this profile.",
        })

    exact_optin = (
        'os_get_option("TU_A840_CONCURRENT_BINNING")' in tu_device
        and "device->dev_id.chip_id == 0xffff44050A31" in tu_device
        and "is_kgsl(instance)" in tu_device
        and 'strcmp(a840_concurrent_binning, "1") == 0' in tu_device
    )
    if not exact_optin:
        findings.append({
            "severity": "warning",
            "code": "A840_CONCURRENT_BINNING_OPTIN_NOT_FOUND",
            "message": "The exact A840/KGSL concurrent-binning opt-in was not recognized.",
        })

    forced_disable = re.search(
        r"/\*\s*HACK:\s*disable concurrent binning for now\s*\*/\s*"
        r"tu_env\.debug\s*\|=\s*TU_DEBUG_NO_CONCURRENT_BINNING\s*;",
        tu_device,
    ) is not None
    guarded_disable = _source_has_guarded_no_binning(tu_device)
    if forced_disable:
        findings.append({
            "severity": "error",
            "code": "A840_CONCURRENT_BINNING_UNCONDITIONAL_OVERRIDE",
            "message": (
                "tu_CreateDevice unconditionally forces NO_CONCURRENT_BINNING; "
                "this overrides the A840 opt-in."
            ),
        })
    elif not guarded_disable:
        findings.append({
            "severity": "warning",
            "code": "A840_CONCURRENT_BINNING_GUARD_UNVERIFIED",
            "message": "The A840-only guarded conservative fallback was not recognized.",
        })

    status = "blocked" if any(f["severity"] == "error" for f in findings) else "pass"
    return {
        "schema": "a840-forge-audit-v1",
        "target": {
            "name": "Adreno 840",
            "chip_id": A840_CHIP_ID_TEXT,
            "mesa_source": str(mesa_dir.resolve()),
        },
        "device_profile": props,
        "concurrent_binning": {
            "exact_a840_kgsl_optin_found": exact_optin,
            "unconditional_force_disable_found": forced_disable,
            "forge_guard_found": guarded_disable,
        },
        "status": status,
        "findings": findings,
    }


def apply_concurrent_binning_guard(mesa_dir: Path) -> bool:
    """Apply one exact, idempotent A840-only source rewrite.

    Returns True if the source changed. Refuses ambiguous or unexpected source.
    """
    path = mesa_dir / "src/freedreno/vulkan/tu_device.cc"
    source = _read(path)
    if _source_has_guarded_no_binning(source):
        return False

    old = (
        "   /* HACK: disable concurrent binning for now */\n"
        "   tu_env.debug |= TU_DEBUG_NO_CONCURRENT_BINNING;"
    )
    new = r'''   /*
    * Preserve the conservative no-concurrent-binning default everywhere.
    * Only the exact A840 KGSL device may opt in through an explicit setting.
    * This guard is intentionally local to tu_CreateDevice.
    */
   {
      const char *a840_concurrent_binning_override =
         os_get_option("TU_A840_CONCURRENT_BINNING");
      const bool a840_concurrent_binning_allowed =
         device->dev_id.chip_id == 0xffff44050A31 && is_kgsl(instance) &&
         a840_concurrent_binning_override &&
         strcmp(a840_concurrent_binning_override, "1") == 0;
      if (!a840_concurrent_binning_allowed)
         tu_env.debug |= TU_DEBUG_NO_CONCURRENT_BINNING;
   }'''

    count = source.count(old)
    if count != 1:
        raise ForgeError(
            "refusing concurrent-binning rewrite: expected exactly one known "
            f"A840 source block, found {count}"
        )
    updated = source.replace(old, new, 1)
    if not _source_has_guarded_no_binning(updated):
        raise ForgeError("internal verification failed after concurrent-binning rewrite")
    if updated.count("TU_DEBUG_NO_CONCURRENT_BINNING") != source.count("TU_DEBUG_NO_CONCURRENT_BINNING"):
        raise ForgeError("rewrite unexpectedly changed the number of no-binning references")
    path.write_text(updated, encoding="utf-8")
    return True


def _require_int(value: Any, label: str, *, optional: bool = False) -> int | None:
    if optional and value is None:
        return None
    if isinstance(value, bool) or not isinstance(value, int) or value < 0:
        raise ForgeError(f"{label} must be a non-negative integer")
    return value


def _percentile(values: list[int], percentile: float) -> int | None:
    if not values:
        return None
    ordered = sorted(values)
    index = max(0, math.ceil(percentile * len(ordered)) - 1)
    return ordered[index]


def build_workload_genome(trace: dict[str, Any]) -> dict[str, Any]:
    if trace.get("schema") != TRACE_SCHEMA:
        raise ForgeError(f"trace schema must be {TRACE_SCHEMA!r}")
    gpu = trace.get("gpu")
    if not isinstance(gpu, dict) or str(gpu.get("chip_id", "")).lower() != A840_CHIP_ID_TEXT:
        raise ForgeError("trace is not from the exact Adreno 840 chip ID; refusing non-A840 data")

    frames = trace.get("frames")
    shaders = trace.get("shaders")
    if not isinstance(frames, list) or not frames:
        raise ForgeError("trace.frames must be a non-empty array")
    if not isinstance(shaders, list):
        raise ForgeError("trace.shaders must be an array")

    shader_map: dict[str, dict[str, Any]] = {}
    for index, shader in enumerate(shaders):
        if not isinstance(shader, dict):
            raise ForgeError(f"shaders[{index}] must be an object")
        shader_hash = shader.get("hash")
        if not isinstance(shader_hash, str) or not re.fullmatch(r"[0-9a-fA-F]{8,128}", shader_hash):
            raise ForgeError(f"shaders[{index}].hash must be 8-128 hexadecimal characters")
        if shader_hash in shader_map:
            raise ForgeError(f"duplicate shader hash: {shader_hash}")
        metrics = shader.get("metrics", {})
        if not isinstance(metrics, dict):
            raise ForgeError(f"shaders[{index}].metrics must be an object")
        names = ("instructions", "scalar_alu", "vector_alu", "texture_ops", "memory_ops", "branches", "divergent_branches", "registers", "spills")
        parsed = {name: _require_int(metrics.get(name, 0), f"shaders[{index}].metrics.{name}") for name in names}
        if parsed["divergent_branches"] > parsed["branches"]:
            raise ForgeError(f"shaders[{index}] divergent_branches cannot exceed branches")
        total = parsed["instructions"]
        ratios = {
            "alu_instruction_ratio": round((parsed["scalar_alu"] + parsed["vector_alu"]) / total, 4) if total else None,
            "texture_instruction_ratio": round(parsed["texture_ops"] / total, 4) if total else None,
            "memory_instruction_ratio": round(parsed["memory_ops"] / total, 4) if total else None,
            "branch_divergence_ratio": round(parsed["divergent_branches"] / parsed["branches"], 4) if parsed["branches"] else None,
        }
        flags: list[str] = []
        if ratios["alu_instruction_ratio"] is not None and ratios["alu_instruction_ratio"] >= 0.60:
            flags.append("alu_dominant_candidate")
        if ratios["texture_instruction_ratio"] is not None and ratios["texture_instruction_ratio"] >= 0.20:
            flags.append("texture_heavy_candidate")
        if ratios["memory_instruction_ratio"] is not None and ratios["memory_instruction_ratio"] >= 0.10:
            flags.append("memory_heavy_candidate")
        if ratios["branch_divergence_ratio"] is not None and ratios["branch_divergence_ratio"] >= 0.30:
            flags.append("divergence_candidate")
        if parsed["registers"] >= 96 or parsed["spills"] > 0:
            flags.append("register_pressure_investigation")
        shader_map[shader_hash] = {
            "stage": str(shader.get("stage", "unknown")),
            "metrics": parsed,
            "ratios": ratios,
            "investigation_flags": flags,
            "interpretation": "heuristic_candidate_not_a_measured_bottleneck",
        }

    frame_ids: set[str] = set()
    pass_totals: dict[str, dict[str, Any]] = {}
    frame_times: list[int] = []
    pass_count = 0
    for fi, frame in enumerate(frames):
        if not isinstance(frame, dict):
            raise ForgeError(f"frames[{fi}] must be an object")
        frame_id = str(frame.get("id", fi))
        if frame_id in frame_ids:
            raise ForgeError(f"duplicate frame id: {frame_id}")
        frame_ids.add(frame_id)
        frame_time = _require_int(frame.get("gpu_time_ns"), f"frames[{fi}].gpu_time_ns", optional=True)
        if frame_time is not None:
            frame_times.append(frame_time)
        passes = frame.get("render_passes", [])
        if not isinstance(passes, list):
            raise ForgeError(f"frames[{fi}].render_passes must be an array")
        for pi, render_pass in enumerate(passes):
            if not isinstance(render_pass, dict):
                raise ForgeError(f"frames[{fi}].render_passes[{pi}] must be an object")
            pass_id = str(render_pass.get("id", f"frame{frame_id}-pass{pi}"))
            duration = _require_int(render_pass.get("duration_ns"), f"render pass {pass_id}.duration_ns")
            draw_calls = _require_int(render_pass.get("draw_calls", 0), f"render pass {pass_id}.draw_calls")
            attachment_bytes = _require_int(render_pass.get("attachment_bytes", 0), f"render pass {pass_id}.attachment_bytes")
            shader_hashes = render_pass.get("shader_hashes", [])
            if not isinstance(shader_hashes, list) or any(not isinstance(x, str) for x in shader_hashes):
                raise ForgeError(f"render pass {pass_id}.shader_hashes must be an array of strings")
            unknown = [x for x in shader_hashes if x not in shader_map]
            if unknown:
                raise ForgeError(f"render pass {pass_id} references unknown shader hashes: {unknown[:4]}")
            record = pass_totals.setdefault(pass_id, {
                "observations": 0, "total_duration_ns": 0, "durations_ns": [],
                "total_draw_calls": 0, "max_attachment_bytes": 0,
                "shader_use_counts": {},
            })
            record["observations"] += 1
            record["total_duration_ns"] += duration
            record["durations_ns"].append(duration)
            record["total_draw_calls"] += draw_calls
            record["max_attachment_bytes"] = max(record["max_attachment_bytes"], attachment_bytes)
            for shader_hash in shader_hashes:
                uses = record["shader_use_counts"]
                uses[shader_hash] = uses.get(shader_hash, 0) + 1
            pass_count += 1

    summarized_passes = []
    for pass_id, record in pass_totals.items():
        durations = record.pop("durations_ns")
        summarized_passes.append({
            "id": pass_id,
            **record,
            "mean_duration_ns": round(record["total_duration_ns"] / record["observations"]),
            "p50_duration_ns": _percentile(durations, 0.50),
            "p95_duration_ns": _percentile(durations, 0.95),
            "top_shaders": sorted(
                ({"hash": key, "uses": value} for key, value in record["shader_use_counts"].items()),
                key=lambda item: (-item["uses"], item["hash"]),
            )[:8],
        })
    summarized_passes.sort(key=lambda item: (-item["total_duration_ns"], item["id"]))

    return {
        "schema": "a840-forge-genome-v1",
        "target": {"name": "Adreno 840", "chip_id": A840_CHIP_ID_TEXT},
        "provenance": trace.get("provenance", {}),
        "capture_summary": {
            "frame_count": len(frames),
            "render_pass_observations": pass_count,
            "shader_count": len(shader_map),
            "gpu_frame_time_ns": {
                "mean": round(sum(frame_times) / len(frame_times)) if frame_times else None,
                "p50": _percentile(frame_times, 0.50),
                "p95": _percentile(frame_times, 0.95),
            },
        },
        "render_passes_by_total_time": summarized_passes,
        "shader_genome": shader_map,
        "limitations": [
            "Shader instruction ratios are candidate classifiers, not execution-time measurements.",
            "Only supplied GPU timings are treated as observed timings.",
            "This tool does not collect device traces; it analyzes normalized A840 trace JSON.",
        ],
    }


def _write_json(path: Path | None, data: dict[str, Any]) -> None:
    rendered = json.dumps(data, indent=2, sort_keys=True) + "\n"
    if path is None or str(path) == "-":
        sys.stdout.write(rendered)
    else:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(rendered, encoding="utf-8")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="A840-only FORGE audit and workload-genome tools")
    sub = parser.add_subparsers(dest="command", required=True)

    audit = sub.add_parser("audit", help="audit the exact A840 Mesa source profile")
    audit.add_argument("--mesa-dir", required=True, type=Path)
    audit.add_argument("--output", type=Path, default=Path("-"))

    fix = sub.add_parser("fix-concurrent-binning", help="apply the exact A840-only conservative-default guard")
    fix.add_argument("--mesa-dir", required=True, type=Path)

    genome = sub.add_parser("genome", help="analyze normalized A840 workload trace JSON")
    genome.add_argument("--input", required=True, type=Path)
    genome.add_argument("--output", type=Path, default=Path("-"))

    args = parser.parse_args(argv)
    try:
        if args.command == "audit":
            report = audit_mesa_tree(args.mesa_dir)
            _write_json(None if str(args.output) == "-" else args.output, report)
            return 0 if report["status"] == "pass" else 2
        if args.command == "fix-concurrent-binning":
            changed = apply_concurrent_binning_guard(args.mesa_dir)
            print("A840 concurrent-binning guard: " + ("updated" if changed else "already present"))
            return 0
        if args.command == "genome":
            try:
                trace = json.loads(args.input.read_text(encoding="utf-8"))
            except (OSError, json.JSONDecodeError) as exc:
                raise ForgeError(f"cannot load trace JSON: {exc}") from exc
            _write_json(None if str(args.output) == "-" else args.output, build_workload_genome(trace))
            return 0
    except ForgeError as exc:
        print(f"[A840-FORGE][ERROR] {exc}", file=sys.stderr)
        return 2
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
