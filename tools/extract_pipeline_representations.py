#!/usr/bin/env python3
"""Extract Vulkan pipeline-executable representations from a RIFT JSON report.

The payloads are vendor-provided internal representations. Their encoding is
implementation-defined; this tool does not identify them as Adreno ISA or
make them inputs to the RIFT runtime.
"""

from __future__ import annotations

import argparse
import base64
import binascii
import hashlib
import json
import sys
from pathlib import Path
from typing import Any, Iterator


def _json_pointer(parts: tuple[str, ...]) -> str:
    def escape(value: str) -> str:
        return value.replace("~", "~0").replace("/", "~1")

    return "" if not parts else "/" + "/".join(escape(part) for part in parts)


def _walk_representations(
    value: Any, path: tuple[str, ...] = ()
) -> Iterator[tuple[str, dict[str, Any]]]:
    """Find representation records anywhere in a single or paired-run report."""
    if isinstance(value, dict):
        if (
            value.get("data_encoding") == "base64"
            and isinstance(value.get("data_base64"), str)
        ):
            yield _json_pointer(path), value
        for key, child in value.items():
            yield from _walk_representations(child, path + (str(key),))
    elif isinstance(value, list):
        for index, child in enumerate(value):
            yield from _walk_representations(child, path + (str(index),))


def _sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def extract_report(report_path: Path, output_dir: Path) -> dict[str, Any]:
    """Extract exported payloads and write a provenance-preserving manifest."""
    report_bytes = report_path.read_bytes()
    try:
        report = json.loads(report_bytes)
    except json.JSONDecodeError as exc:
        raise ValueError(f"invalid JSON report: {exc}") from exc

    if not isinstance(report, (dict, list)):
        raise ValueError("the report root must be a JSON object or array")

    # Validate and decode every payload before touching the destination. A
    # malformed later record must not leave a partial extraction directory.
    decoded_records: list[tuple[str, dict[str, Any], bytes]] = []
    for pointer, representation in _walk_representations(report):
        encoded = representation.get("data_base64", "")
        if not representation.get("data_exported", False) or not encoded:
            continue

        try:
            payload = base64.b64decode(encoded, validate=True)
        except (binascii.Error, ValueError) as exc:
            raise ValueError(
                f"invalid base64 payload at JSON pointer {pointer or '/'}"
            ) from exc

        declared_bytes = representation.get("data_exported_bytes")
        if declared_bytes is not None:
            try:
                declared_bytes = int(declared_bytes)
            except (TypeError, ValueError) as exc:
                raise ValueError(
                    f"invalid data_exported_bytes at JSON pointer {pointer or '/'}"
                ) from exc
            if declared_bytes != len(payload):
                raise ValueError(
                    f"exported byte count mismatch at JSON pointer {pointer or '/'}: "
                    f"declared {declared_bytes}, decoded {len(payload)}"
                )
        decoded_records.append((pointer, representation, payload))

    if output_dir.exists():
        if not output_dir.is_dir():
            raise FileExistsError(f"output path is not a directory: {output_dir}")
        if any(output_dir.iterdir()):
            raise FileExistsError(
                f"output directory is not empty; refusing to overwrite: {output_dir}"
            )
    else:
        output_dir.mkdir(parents=True, exist_ok=False)

    records: list[dict[str, Any]] = []
    exported_total = 0
    for pointer, representation, payload in decoded_records:
        is_text = representation.get("is_text") is True
        extension = ".txt" if is_text else ".bin"
        filename = f"representation_{len(records):04d}{extension}"
        output_path = output_dir / filename
        output_path.write_bytes(payload)

        records.append(
            {
                "json_pointer": pointer,
                "name": representation.get("name", ""),
                "description": representation.get("description", ""),
                "is_text": is_text,
                "classification": "vendor_internal_representation_opaque",
                "reported_data_size_bytes": representation.get("data_size"),
                "exported_data_size_bytes": len(payload),
                "capture_truncated": bool(
                    representation.get("capture_truncated", False)
                ),
                "data_export_truncated": bool(
                    representation.get("data_export_truncated", False)
                ),
                "file": filename,
                "sha256": _sha256(payload),
            }
        )
        exported_total += len(payload)

    manifest = {
        "schema": "rift-offline-vendor-representation-extraction-v1",
        "source_report": report_path.name,
        "source_report_sha256": _sha256(report_bytes),
        "source_report_schema": (
            report.get("schema") if isinstance(report, dict) else None
        ),
        "extraction_role": "offline_reference_only_not_runtime_dependency",
        "native_isa_identification": "not_assumed",
        "representation_count": len(records),
        "exported_total_bytes": exported_total,
        "records": records,
    }
    manifest_path = output_dir / "manifest.json"
    manifest_path.write_text(
        json.dumps(manifest, ensure_ascii=False, indent=2) + "\n",
        encoding="utf-8",
    )
    return manifest


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description=(
            "Extract Base64 Vulkan pipeline-executable representations from "
            "a RIFT JSON report. Payloads remain opaque vendor reference data."
        )
    )
    parser.add_argument("report", type=Path, help="RIFT JSON report")
    parser.add_argument(
        "--out",
        required=True,
        type=Path,
        help="new or empty output directory",
    )
    args = parser.parse_args(argv)

    try:
        manifest = extract_report(args.report, args.out)
    except (OSError, ValueError, FileExistsError) as exc:
        print(f"extract_pipeline_representations: {exc}", file=sys.stderr)
        return 2

    print(
        f"Extracted {manifest['representation_count']} representations "
        f"({manifest['exported_total_bytes']} bytes) to {args.out}"
    )
    print("Opaque vendor reference data only; no native-ISA classification was made.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
