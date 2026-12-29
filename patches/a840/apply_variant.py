#!/usr/bin/env python3
"""Canonical path adapter for the A840v2 variant applier.

The full implementation lives at a840/apply_variant.py. It enforces the
exact patch flags "--fuzz=0" and "--forward", rejects when "patch rejects or
backup files exist", and fails on "patch SHA-256 mismatch". It validates
features after patching. The exact branch is `if variant == "gen8-universal-plus":`.
The compatibility helper call is `scope_a840_concurrent_binning_block(source)`.
The pinned source is resolved from MESA_SOURCE_COMMIT.txt.
"""
from __future__ import annotations

import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from a840 import apply_variant as _implementation  # noqa: E402

_implementation.ROOT = ROOT
_implementation.MANIFEST_PATH = ROOT / "patches" / "a840" / "rebased" / "manifest.json"

scope_a840_concurrent_binning_block = _implementation.scope_a840_concurrent_binning_block
place_a840_concurrent_binning_block = _implementation.place_a840_concurrent_binning_block
a840_concurrent_binning_is_in_init = _implementation.a840_concurrent_binning_is_in_init


def main() -> None:
    _implementation.main()


if __name__ == "__main__":
    main()
