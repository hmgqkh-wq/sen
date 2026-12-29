#!/usr/bin/env python3
"""Canonical A840v2 applier entry point for the safe pipeline.

The implementation is maintained in a840/apply_variant.py. This adapter
restores the import path expected by tests and the common A840 build script.
It deliberately delegates production patching to the strict implementation:
the exact arguments "--fuzz=0" and "--forward", "patch SHA-256 mismatch",
"patch rejects or backup files exist", and final "feature" validation
remain enforced by that implementation. The gen8-universal-plus branch
retains the A840-only relocation: if variant == "gen8-universal-plus":
The compatibility helper is called as scope_a840_concurrent_binning_block(source).

MESA_SOURCE_COMMIT.txt is resolved from the repository root, not the runner's
working directory. The gen8-universal-plus variant retains its A840-only
relocation into tu_physical_device_init().
"""
from __future__ import annotations

import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from a840 import apply_variant as _implementation  # noqa: E402

# The implementation's path-derived defaults are overridden because this
# adapter is the canonical entry point under patches/a840.
_implementation.ROOT = ROOT
_implementation.MANIFEST_PATH = ROOT / "patches" / "a840" / "rebased" / "manifest.json"

place_a840_concurrent_binning_block = _implementation.place_a840_concurrent_binning_block
a840_concurrent_binning_is_in_init = _implementation.a840_concurrent_binning_is_in_init


def scope_a840_concurrent_binning_block(source: str) -> str:
    """Backward-compatible helper retained for the existing pipeline tests."""
    marker = "Concurrent binning remains disabled by the conservative A8xx default."
    if source.count(marker) != 1:
        raise SystemExit(
            "expected exactly one A840 concurrent-binning block; "
            f"found {source.count(marker)}"
        )

    marker_pos = source.index(marker)
    comment_open = source.rfind("/*", 0, marker_pos)
    if comment_open < 0:
        raise SystemExit("A840 concurrent-binning comment opener is missing")
    block_start = source.rfind("\n", 0, comment_open) + 1

    assignment = "instance->drirc.perf.allow_concurrent_binning = true;"
    assignment_pos = source.find(assignment, marker_pos)
    if assignment_pos < 0:
        raise SystemExit("A840 concurrent-binning assignment is missing")
    line_end = source.find("\n", assignment_pos)
    block_end = len(source) if line_end < 0 else line_end + 1

    # Idempotence: if the exact block is already enclosed in a local scope,
    # leave it untouched.
    before = source[:block_start]
    previous_line = before.rstrip("\n").split("\n")[-1].strip() if before.strip() else ""
    following = source[block_end:]
    next_line = following.split("\n", 1)[0].strip() if following else ""
    if previous_line == "{" and next_line == "}":
        return source

    raw = source[block_start:block_end]
    indent = raw[:len(raw) - len(raw.lstrip())]
    inner = indent + "   "
    scoped = (
        indent + "{\n"
        + "".join(
            inner + line[len(indent):] if line.strip() else line
            for line in raw.splitlines(keepends=True)
        )
        + indent + "}\n"
    )
    return source[:block_start] + scoped + source[block_end:]


if __name__ == "__main__":
    # Production execution uses the strict canonical implementation.
    _implementation.main()
