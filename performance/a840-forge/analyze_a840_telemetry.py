#!/usr/bin/env python3
"""Summarize A840-FORGE per-render-pass telemetry from a Peanuts/Mesa log."""
from __future__ import annotations

import argparse
import json
import math
from pathlib import Path
import re
import sys
from collections import defaultdict
from statistics import median

HEADER_RE = re.compile(
    r"\[A840-FORGE\]\[RP\] hash=(?P<hash>[0-9a-fA-F]+) "
    r"area=(?P<area_w>\d+)x(?P<area_h>\d+) fb=(?P<fb_w>\d+)x(?P<fb_h>\d+) "
    r"attachments=(?P<attachments>\d+) subpasses=(?P<subpasses>\d+) views=(?P<views>\d+) "
    r"draws=(?P<draws>\d+) gmem_pixels=(?P<gmem0>\d+)/(?P<gmem1>\d+) "
    r"gmem_bpp=(?P<gmem_bpp>\d+) sysmem_bpp=(?P<sysmem_bpp>\d+)"
)
STAT_RE = re.compile(
    r"\[A840-FORGE\]\[RPSTAT\] hash=(?P<hash>[0-9a-fA-F]+) "
    r"sample=(?P<sample>\d+) mode=(?P<mode>GMEM|SYSMEM) "
    r"gpu_rp_us=(?P<gpu_us>\d+) draws=(?P<draws>\d+) tiles=(?P<tiles>\d+) "
    r"gmem_avg_us=(?P<gmem_avg>\d+) gmem_samples=(?P<gmem_n>\d+) "
    r"sysmem_avg_us=(?P<sysmem_avg>\d+) sysmem_samples=(?P<sysmem_n>\d+)"
)


def _distribution(values: list[int]) -> dict[str, int | None]:
    if not values:
        return {"n": 0, "min": None, "median": None, "p95": None, "max": None}
    ordered = sorted(values)
    p95 = ordered[max(0, math.ceil(0.95 * len(ordered)) - 1)]
    return {
        "n": len(ordered),
        "min": ordered[0],
        "median": int(median(ordered)),
        "p95": p95,
        "max": ordered[-1],
    }


def parse_log(content: str) -> dict:
    passes: dict[str, dict] = {}
    seen_samples: set[tuple[str, int]] = set()
    for line in content.splitlines():
        header = HEADER_RE.search(line)
        if header:
            h = header.groupdict()
            key = h["hash"].lower()
            item = passes.setdefault(key, {"hash": key, "samples": [], "mode_counts": defaultdict(int)})
            item["descriptor"] = {
                "render_area": [int(h["area_w"]), int(h["area_h"])],
                "framebuffer": [int(h["fb_w"]), int(h["fb_h"])],
                "attachments": int(h["attachments"]),
                "subpasses": int(h["subpasses"]),
                "views": int(h["views"]),
                "draws_at_first_seen": int(h["draws"]),
                "gmem_pixels": [int(h["gmem0"]), int(h["gmem1"])],
                "gmem_bytes_per_pixel": int(h["gmem_bpp"]),
                "sysmem_bytes_per_pixel": int(h["sysmem_bpp"]),
            }
            continue
        stat = STAT_RE.search(line)
        if stat:
            s = stat.groupdict()
            key = s["hash"].lower()
            sample_key = (key, int(s["sample"]))
            if sample_key in seen_samples:
                continue
            seen_samples.add(sample_key)
            item = passes.setdefault(key, {"hash": key, "samples": [], "mode_counts": defaultdict(int)})
            sample = {
                "sample": int(s["sample"]),
                "mode": s["mode"],
                "gpu_rp_us": int(s["gpu_us"]),
                "draws": int(s["draws"]),
                "tiles": int(s["tiles"]),
                "gmem_avg_us": int(s["gmem_avg"]),
                "gmem_samples": int(s["gmem_n"]),
                "sysmem_avg_us": int(s["sysmem_avg"]),
                "sysmem_samples": int(s["sysmem_n"]),
            }
            item["samples"].append(sample)
            item["mode_counts"][s["mode"]] += 1

    normalized = []
    for key in sorted(passes):
        item = passes[key]
        samples = item["samples"]
        modes = {}
        for mode in ("GMEM", "SYSMEM"):
            durations = [s["gpu_rp_us"] for s in samples if s["mode"] == mode]
            modes[mode] = {
                "records": item["mode_counts"][mode],
                "gpu_rp_us": _distribution(durations),
            }
        normalized.append({
            "hash": key,
            "descriptor": item.get("descriptor"),
            "records": len(samples),
            "mode_summary": modes,
            "last_record": samples[-1] if samples else None,
            "draw_count_range": [min((s["draws"] for s in samples), default=None),
                                 max((s["draws"] for s in samples), default=None)],
            "tile_count_range": [min((s["tiles"] for s in samples), default=None),
                                 max((s["tiles"] for s in samples), default=None)],
        })

    return {
        "format": "a840-forge-telemetry-v1",
        "note": "GPU render-pass timestamps, not FPS or whole-frame time; do not compare unrelated workloads as if identical.",
        "render_pass_fingerprints": len(normalized),
        "gpu_timestamp_records": sum(p["records"] for p in normalized),
        "passes": normalized,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path, help="Peanuts Native / logcat text log")
    parser.add_argument("--output", type=Path, help="write JSON summary to this file (default: stdout)")
    args = parser.parse_args(argv)
    try:
        report = parse_log(args.log.read_text(encoding="utf-8", errors="replace"))
        payload = json.dumps(report, indent=2, sort_keys=True) + "\n"
        if args.output:
            args.output.write_text(payload, encoding="utf-8")
            print(f"[A840-FORGE] telemetry summary written: {args.output}")
        else:
            sys.stdout.write(payload)
    except OSError as exc:
        print(f"[A840-FORGE][ERROR] {exc}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
