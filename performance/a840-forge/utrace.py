#!/usr/bin/env python3
"""A840 FORGE u_trace analyzer for Mesa/Turnip JSON traces.

Consumes Mesa u_trace print_json output wrapped in an A840 provenance envelope.
It reports only paired GPU tracepoint intervals; it never equates batch span with
GPU busy time or infers FPS from render-stage timestamps.
"""
from __future__ import annotations

import argparse
import gzip
import json
import math
import re
import sys
from collections import defaultdict
from pathlib import Path
from typing import Any

A840_CHIP_ID = "0xffff44050a31"
SCHEMA = "a840-forge-utrace-v1"


class TraceError(ValueError):
    pass


def _positive_int(value: Any, label: str, *, allow_zero: bool = True) -> int:
    if isinstance(value, bool):
        raise TraceError(f"{label} must be an integer")
    if isinstance(value, int):
        result = value
    elif isinstance(value, str) and re.fullmatch(r"[0-9]+", value):
        result = int(value)
    else:
        raise TraceError(f"{label} must be an integer or decimal integer string")
    if result < 0 or (not allow_zero and result == 0):
        raise TraceError(f"{label} is outside the permitted range")
    return result


def _percentile(values: list[int], fraction: float) -> int | None:
    if not values:
        return None
    ordered = sorted(values)
    return ordered[max(0, math.ceil(fraction * len(ordered)) - 1)]


def _stats(values: list[int]) -> dict[str, int | None]:
    return {
        "samples": len(values),
        "mean_ns": round(sum(values) / len(values)) if values else None,
        "p50_ns": _percentile(values, 0.50),
        "p95_ns": _percentile(values, 0.95),
        "max_ns": max(values) if values else None,
    }


def _load_document(path: Path) -> dict[str, Any]:
    try:
        opener = gzip.open if path.suffix == ".gz" else open
        with opener(path, "rt", encoding="utf-8") as stream:
            data = json.load(stream)
    except (OSError, UnicodeError, json.JSONDecodeError) as exc:
        raise TraceError(f"cannot read trace JSON: {exc}") from exc
    if not isinstance(data, dict):
        raise TraceError("input must be an A840 FORGE provenance envelope object")
    return data


def analyze(document: dict[str, Any]) -> dict[str, Any]:
    if document.get("schema") != SCHEMA:
        raise TraceError(f"schema must be {SCHEMA!r}")
    device = document.get("device")
    if not isinstance(device, dict) or str(device.get("chip_id", "")).lower() != A840_CHIP_ID:
        raise TraceError("trace is not explicitly identified as the exact Adreno 840 chip ID")
    provenance = document.get("provenance")
    if not isinstance(provenance, dict):
        raise TraceError("provenance must be an object")
    trace = document.get("trace")
    if not isinstance(trace, list) or not trace:
        raise TraceError("trace must be a non-empty u_trace JSON frame array")

    groups: dict[str, list[dict[str, Any]]] = defaultdict(list)
    frame_values: dict[int, dict[str, list[int]]] = defaultdict(lambda: defaultdict(list))
    batch_spans: list[int] = []
    event_count = 0
    batch_count = 0
    unmatched_starts = 0
    unmatched_ends = 0
    non_interval_events: dict[str, int] = defaultdict(int)

    for fi, frame in enumerate(trace):
        if not isinstance(frame, dict):
            raise TraceError(f"trace[{fi}] must be an object")
        frame_no = _positive_int(frame.get("frame", fi), f"trace[{fi}].frame")
        batches = frame.get("batches")
        if not isinstance(batches, list):
            raise TraceError(f"trace[{fi}].batches must be an array")
        for bi, batch in enumerate(batches):
            if not isinstance(batch, dict) or not isinstance(batch.get("events"), list):
                raise TraceError(f"trace[{fi}].batches[{bi}] must contain an events array")
            batch_count += 1
            if "duration_ns" in batch:
                batch_spans.append(_positive_int(batch["duration_ns"], f"trace[{fi}].batches[{bi}].duration_ns"))
            stacks: dict[str, list[tuple[int, dict[str, Any], int]]] = defaultdict(list)
            for ei, event in enumerate(batch["events"]):
                if not isinstance(event, dict):
                    raise TraceError(f"event [{fi}][{bi}][{ei}] must be an object")
                name = event.get("event")
                if not isinstance(name, str) or not name:
                    raise TraceError(f"event [{fi}][{bi}][{ei}].event must be a non-empty string")
                timestamp = _positive_int(event.get("time_ns"), f"event {name}.time_ns")
                params = event.get("params", {})
                if not isinstance(params, dict):
                    raise TraceError(f"event {name}.params must be an object")
                event_count += 1
                if name.startswith("start_") and len(name) > 6:
                    family = name[6:]
                    stacks[family].append((timestamp, params, ei))
                elif name.startswith("end_") and len(name) > 4:
                    family = name[4:]
                    if not stacks[family]:
                        unmatched_ends += 1
                        continue
                    start_ns, start_params, start_index = stacks[family].pop()
                    if timestamp < start_ns:
                        raise TraceError(f"negative interval for {family} in frame {frame_no}, batch {bi}")
                    duration = timestamp - start_ns
                    record = {
                        "frame": frame_no,
                        "batch": bi,
                        "start_event_index": start_index,
                        "end_event_index": ei,
                        "start_ns": start_ns,
                        "end_ns": timestamp,
                        "duration_ns": duration,
                        "start_params": start_params,
                        "end_params": params,
                    }
                    groups[family].append(record)
                    frame_values[frame_no][family].append(duration)
                else:
                    non_interval_events[name] += 1
            unmatched_starts += sum(len(items) for items in stacks.values())

    summaries = []
    for family, records in groups.items():
        durations = [item["duration_ns"] for item in records]
        summaries.append({
            "tracepoint": family,
            **_stats(durations),
            "total_interval_ns": sum(durations),
            "frames_observed": len({item["frame"] for item in records}),
            "intervals": records,
        })
    summaries.sort(key=lambda item: (-int(item["total_interval_ns"]), item["tracepoint"]))

    per_frame = []
    for frame_no in sorted(frame_values):
        per_frame.append({
            "frame": frame_no,
            "tracepoint_stats": {
                family: _stats(values) for family, values in sorted(frame_values[frame_no].items())
            },
        })

    warnings = []
    if unmatched_starts or unmatched_ends:
        warnings.append("Trace contains unmatched start/end events; intervals may be truncated or capture may be incomplete.")
    if not groups:
        warnings.append("No paired start_/end_ tracepoint intervals were found; no GPU duration conclusion is possible.")
    if not any(name == "render_pass" for name in groups):
        warnings.append("No paired render_pass interval was found; this capture cannot characterize render-pass cost.")

    return {
        "schema": "a840-forge-utrace-analysis-v1",
        "target": {"name": "Adreno 840", "chip_id": A840_CHIP_ID},
        "provenance": provenance,
        "capture_summary": {
            "frames": len(trace),
            "batches": batch_count,
            "events": event_count,
            "paired_intervals": sum(len(v) for v in groups.values()),
            "unmatched_starts": unmatched_starts,
            "unmatched_ends": unmatched_ends,
            "batch_trace_span_ns": _stats(batch_spans),
        },
        "intervals_by_total_duration": summaries,
        "per_frame": per_frame,
        "non_interval_events": dict(sorted(non_interval_events.items())),
        "warnings": warnings,
        "interpretation_limits": [
            "Paired u_trace timestamps are GPU tracepoint intervals, not whole-frame FPS.",
            "Batch duration_ns is a trace span (last timestamp minus first timestamp), not GPU busy time.",
            "Summed intervals may overlap; do not sum different tracepoint families as exclusive GPU utilization.",
            "Missing or unmatched events can result from incomplete capture or application/device teardown not occurring.",
            "No shader, GMEM, bandwidth, power, or slice bottleneck is inferred without corresponding measurements.",
        ],
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Analyze A840 Mesa Turnip u_trace JSON")
    parser.add_argument("--input", required=True, type=Path, help="A840 FORGE envelope JSON (or .json.gz)")
    parser.add_argument("--output", type=Path, default=Path("-"))
    args = parser.parse_args(argv)
    try:
        report = analyze(_load_document(args.input))
        rendered = json.dumps(report, indent=2, sort_keys=True) + "\n"
        if str(args.output) == "-":
            sys.stdout.write(rendered)
        else:
            args.output.parent.mkdir(parents=True, exist_ok=True)
            args.output.write_text(rendered, encoding="utf-8")
        return 0
    except TraceError as exc:
        print(f"[A840-FORGE][UTRACE][ERROR] {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
