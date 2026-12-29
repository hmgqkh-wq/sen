#!/usr/bin/env python3
"""Compatibility entry point for the canonical A840v2 variant applier."""
from __future__ import annotations

import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from patches.a840 import apply_variant as _implementation  # noqa: E402

_implementation.ROOT = ROOT
_implementation.MANIFEST_PATH = ROOT / "patches" / "a840" / "rebased" / "manifest.json"

scope_a840_concurrent_binning_block = _implementation.scope_a840_concurrent_binning_block
place_a840_concurrent_binning_block = _implementation.place_a840_concurrent_binning_block
a840_concurrent_binning_is_in_init = _implementation.a840_concurrent_binning_is_in_init


def main() -> None:
    _implementation.main()


if __name__ == "__main__":
    main()
