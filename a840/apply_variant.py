#!/usr/bin/env python3
"""A840v2 canonical entry point for the fail-closed variant applier.

The implementation lives in ``a840/apply_variant.py``. This file restores
its canonical location under ``patches/a840`` for both the build dispatcher
and the test import path. The repository root here is parents[2], and is
passed to the implementation before main() is entered; that keeps the
pinned MESA_SOURCE_COMMIT.txt and manifest paths rooted at the checkout.

The delegated implementation retains strict patch application (``--fuzz=0``
and ``--forward``), rejects patch rejects or backup files exist, and checks
patch SHA-256 mismatch before applying a variant. For gen8-universal-plus,
its exact-device relocation remains enabled by the condition:
    if variant == "gen8-universal-plus":

Compatibility test helper: scope_a840_concurrent_binning_block(source)
The production path uses place_a840_concurrent_binning_block() to relocate
that guarded block into tu_physical_device_init(), rather than merely
scoping it at the location selected by a short-context unified-diff hunk.
The full feature map is still validated by the delegated implementation.
"""
from __future__ import annotations

import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from a840 import apply_variant as _implementation  # noqa: E402

# The implementation file was also retained at a840/apply_variant.py.
# Override its path-derived roots because this canonical entry point is
# invoked from patches/common/apply_common.sh and imported by the tests.
_implementation.ROOT = ROOT
_implementation.MANIFEST_PATH = ROOT / "patches" / "a840" / "rebased" / "manifest.json"

place_a840_concurrent_binning_block = _implementation.place_a840_concurrent_binning_block
a840_concurrent_binning_is_in_init = _implementation.a840_concurrent_binning_is_in_init


def scope_a840_concurrent_binning_block(source: str) -> str:
    """Backward-compatible scope helper used by the existing unit tests.

    This is not the production relocation operation. It only wraps one exact
    unscoped A840 block; the build path delegates to the stricter placement
    helper above, which verifies that the block is inside tu_physical_device_init.
    """
    unscoped = (
        '   /*\n'
        '    * Concurrent binning remains disabled by the conservative A8xx default.\n'
        '    * On the exact Adreno 840 KGSL device, allow an explicit opt-in so it can\n'
        '    * be benchmarked without changing behavior on other GPUs or by default.\n'
        '    * Set TU_A840_CONCURRENT_BINNING=1 to enable this experimental path.\n'
        '    */\n'
        '   const char *a840_concurrent_binning = os_get_option("TU_A840_CONCURRENT_BINNING");\n'
        '   if (device->dev_id.chip_id == 0xffff44050A31 && is_kgsl(instance) &&\n'
        '       a840_concurrent_binning && strcmp(a840_concurrent_binning, "1") == 0)\n'
        '      instance->drirc.perf.allow_concurrent_binning = true;\n'
    )
    scoped = (
        '   {\n'
        '      /*\n'
        '       * Concurrent binning remains disabled by the conservative A8xx default.\n'
        '       * On the exact Adreno 840 KGSL device, allow an explicit opt-in so it can\n'
        '       * be benchmarked without changing behavior on other GPUs or by default.\n'
        '       * Set TU_A840_CONCURRENT_BINNING=1 to enable this experimental path.\n'
        '       */\n'
        '      const char *a840_concurrent_binning = os_get_option("TU_A840_CONCURRENT_BINNING");\n'
        '      if (device->dev_id.chip_id == 0xffff44050A31 && is_kgsl(instance) &&\n'
        '          a840_concurrent_binning && strcmp(a840_concurrent_binning, "1") == 0)\n'
        '         instance->drirc.perf.allow_concurrent_binning = true;\n'
        '   }\n'
    )
    scoped_count = source.count(scoped)
    if scoped_count == 1:
        return source
    if scoped_count != 0:
        raise SystemExit("[A840v2][FATAL] scoped A840 block appears more than once")
    unscoped_count = source.count(unscoped)
    if unscoped_count != 1:
        raise SystemExit(
            "[A840v2][FATAL] expected exactly one unscoped A840 block; "
            f"found {unscoped_count}"
        )
    return source.replace(unscoped, scoped, 1)


def main() -> None:
    _implementation.main()


if __name__ == "__main__":
    main()
