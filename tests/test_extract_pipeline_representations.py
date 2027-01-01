#!/usr/bin/env python3

import base64
import json
import sys
import struct
import tempfile
import unittest
from pathlib import Path

REPOSITORY_ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPOSITORY_ROOT / "tools"))

from extract_pipeline_representations import extract_report  # noqa: E402


class ExtractPipelineRepresentationsTests(unittest.TestCase):
    def _write_report(self, directory: Path, report: dict) -> Path:
        path = directory / "probe-report.json"
        path.write_text(json.dumps(report), encoding="utf-8")
        return path

    def test_extracts_nested_binary_and_text_payloads(self) -> None:
        binary = b"\x01\x02\x03\xff"
        text = b"vendor assembly preview\n"
        spirv = struct.pack("<5I", 0x07230203, 0x00010600, 0, 1, 0)
        report = {
            "schema": "rift-probe-test",
            "runs": [
                {
                    "pipeline_executable_diagnostics": {
                        "source_spirv": {
                            "encoding": "base64",
                            "byte_order": "little",
                            "word_count": 5,
                            "byte_count": len(spirv),
                            "payload_base64": base64.b64encode(spirv).decode("ascii"),
                        },
                    },
                    "executables": [
                        {
                            "representations": [
                                {
                                    "name": "../../opaque-binary",
                                    "description": "binary record",
                                    "is_text": False,
                                    "data_encoding": "base64",
                                    "data_base64": base64.b64encode(binary).decode("ascii"),
                                    "data_exported": True,
                                    "data_exported_bytes": len(binary),
                                    "data_size": 1024,
                                    "data_export_truncated": True,
                                },
                                {
                                    "name": "text",
                                    "description": "text record",
                                    "is_text": True,
                                    "data_encoding": "base64",
                                    "data_base64": base64.b64encode(text).decode("ascii"),
                                    "data_exported": True,
                                    "data_exported_bytes": len(text),
                                    "data_size": len(text),
                                },
                            ]
                        }
                    ]
                }
            ],
        }

        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            source = self._write_report(root, report)
            output = root / "extracted"
            manifest = extract_report(source, output)

            self.assertEqual(manifest["representation_count"], 2)
            self.assertEqual(manifest["exported_total_bytes"], len(binary) + len(text))
            self.assertEqual(manifest["source_spirv_module_count"], 1)
            self.assertEqual(manifest["source_spirv_total_bytes"], len(spirv))
            self.assertEqual(manifest["source_report_schema"], "rift-probe-test")
            self.assertEqual(
                manifest["native_isa_identification"], "not_assumed"
            )
            self.assertEqual(
                (output / "representation_0000.bin").read_bytes(), binary
            )
            self.assertEqual(
                (output / "representation_0001.txt").read_bytes(), text
            )
            self.assertEqual(
                (output / "source_spirv_0000.spv").read_bytes(), spirv
            )
            loaded = json.loads((output / "manifest.json").read_text())
            self.assertTrue(loaded["records"][0]["data_export_truncated"])
            self.assertEqual(
                loaded["records"][0]["classification"],
                "vendor_internal_representation_opaque",
            )
            self.assertEqual(
                loaded["source_spirv_modules"][0]["classification"],
                "exact_rift_emitted_source_module",
            )
            self.assertEqual(loaded["paired_representation_count"], 2)
            for record in loaded["records"]:
                self.assertEqual(
                    record["source_spirv_module"]["index"], 0
                )
                self.assertEqual(
                    record["source_spirv_module"]["json_pointer"],
                    loaded["source_spirv_modules"][0]["json_pointer"],
                )
                self.assertEqual(
                    record["source_spirv_module"]["sha256"],
                    loaded["source_spirv_modules"][0]["sha256"],
                )

    def test_does_not_pair_across_ambiguous_source_modules(self) -> None:
        spirv = struct.pack("<5I", 0x07230203, 0x00010600, 0, 1, 0)
        encoded_spirv = base64.b64encode(spirv).decode("ascii")
        payload = base64.b64encode(b"opaque").decode("ascii")
        report = {
            "runs": [
                {
                    "pipeline_executable_diagnostics": {
                        "source_spirv": {
                            "encoding": "base64",
                            "byte_order": "little",
                            "word_count": 5,
                            "byte_count": len(spirv),
                            "payload_base64": encoded_spirv,
                        }
                    },
                    "secondary_diagnostics": {
                        "source_spirv": {
                            "encoding": "base64",
                            "byte_order": "little",
                            "word_count": 5,
                            "byte_count": len(spirv),
                            "payload_base64": encoded_spirv,
                        }
                    },
                    "executables": [
                        {
                            "representations": [
                                {
                                    "data_encoding": "base64",
                                    "data_base64": payload,
                                    "data_exported": True,
                                    "data_exported_bytes": 6,
                                }
                            ]
                        }
                    ],
                }
            ]
        }
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            source = self._write_report(root, report)
            manifest = extract_report(source, root / "out")
            self.assertEqual(manifest["source_spirv_module_count"], 2)
            self.assertEqual(manifest["paired_representation_count"], 0)
            self.assertIsNone(manifest["records"][0]["source_spirv_module"])

    def test_skips_unexported_and_empty_payloads(self) -> None:
        report = {
            "representations": [
                {
                    "data_encoding": "base64",
                    "data_base64": "",
                    "data_exported": False,
                },
                {
                    "data_encoding": "base64",
                    "data_base64": base64.b64encode(b"hidden").decode("ascii"),
                    "data_exported": False,
                },
            ]
        }
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            source = self._write_report(root, report)
            output = root / "out"
            manifest = extract_report(source, output)
            self.assertEqual(manifest["representation_count"], 0)

    def test_rejects_bad_base64(self) -> None:
        report = {
            "item": {
                "data_encoding": "base64",
                "data_base64": "%%%not-base64%%%",
                "data_exported": True,
            }
        }
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            source = self._write_report(root, report)
            with self.assertRaises(ValueError):
                extract_report(source, root / "out")

    def test_rejects_export_size_mismatch(self) -> None:
        report = {
            "item": {
                "data_encoding": "base64",
                "data_base64": base64.b64encode(b"four").decode("ascii"),
                "data_exported": True,
                "data_exported_bytes": 5,
            }
        }
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            source = self._write_report(root, report)
            with self.assertRaises(ValueError):
                extract_report(source, root / "out")

    def test_validation_failure_does_not_leave_partial_output(self) -> None:
        report = {
            "representations": [
                {
                    "data_encoding": "base64",
                    "data_base64": base64.b64encode(b"valid").decode("ascii"),
                    "data_exported": True,
                    "data_exported_bytes": 5,
                },
                {
                    "data_encoding": "base64",
                    "data_base64": "%%%",
                    "data_exported": True,
                },
            ]
        }
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            source = self._write_report(root, report)
            output = root / "out"
            with self.assertRaises(ValueError):
                extract_report(source, output)
            self.assertFalse(output.exists())

    def test_rejects_spirv_magic_mismatch(self) -> None:
        payload = struct.pack("<5I", 0, 0x00010600, 0, 1, 0)
        report = {
            "source_spirv": {
                "encoding": "base64",
                "byte_order": "little",
                "word_count": 5,
                "byte_count": len(payload),
                "payload_base64": base64.b64encode(payload).decode("ascii"),
            }
        }
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            source = self._write_report(root, report)
            output = root / "out"
            with self.assertRaises(ValueError):
                extract_report(source, output)
            self.assertFalse(output.exists())

    def test_refuses_to_overwrite_nonempty_output_directory(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            source = self._write_report(root, {"schema": "empty"})
            output = root / "out"
            output.mkdir()
            (output / "existing.txt").write_text("keep", encoding="utf-8")
            with self.assertRaises(FileExistsError):
                extract_report(source, output)


if __name__ == "__main__":
    unittest.main()
