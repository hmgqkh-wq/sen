#!/usr/bin/env python3
"""Raise aggressive NIR loop unrolling only for A840 compute shaders."""
from __future__ import annotations

import argparse
from pathlib import Path
import sys

SOURCE = Path("src/freedreno/ir3/ir3_nir.c")
FUNCTION = "bool\nir3_optimize_loop(struct ir3_compiler *compiler,"
MARKER = "A840 FORGE: compute-only aggressive loop unrolling"
ENTRY_ANCHOR = "   MESA_TRACE_FUNC();"
EXIT_ANCHOR = "   OPT(s, nir_lower_var_copies);\n   return did_progress;"

ENTRY_PATCH = """   MESA_TRACE_FUNC();

   /* A840 FORGE: compute-only aggressive loop unrolling.
    * Keep the elevated budget local to this shader's NIR optimization.
    * The shared IR3 compiler also compiles graphics stages, so mutating
    * compiler->nir_options here would leak the policy into VS/FS shaders.
    */
   nir_shader_compiler_options a840_compute_options;
   const nir_shader_compiler_options *a840_original_options = s->options;
   if (s->info.stage == MESA_SHADER_COMPUTE && compiler->dev_id &&
       compiler->dev_id->chip_id == 0xffff44050A31) {
      a840_compute_options = *s->options;
      a840_compute_options.max_unroll_iterations_aggressive = 128;
      s->options = &a840_compute_options;
   }
"""

EXIT_PATCH = """   OPT(s, nir_lower_var_copies);
   s->options = a840_original_options;
   return did_progress;"""

REQUIRED = (
    MARKER,
    "s->info.stage == MESA_SHADER_COMPUTE",
    "compiler->dev_id->chip_id == 0xffff44050A31",
    "a840_compute_options = *s->options;",
    "a840_compute_options.max_unroll_iterations_aggressive = 128;",
    "s->options = &a840_compute_options;",
    "s->options = a840_original_options;",
)


class ApplyError(RuntimeError):
    pass


def transform_source(source: str) -> str:
    if MARKER in source:
        missing = [token for token in REQUIRED if token not in source]
        if source.count(MARKER) != 1 or missing:
            raise ApplyError("existing A840 compute-unroll patch is incomplete: " + ", ".join(missing))
        if "compiler->nir_options.max_unroll_iterations_aggressive = 128;" in source:
            raise ApplyError("unsafe compiler-global aggressive-unroll override is still present")
        return source

    if source.count(FUNCTION) != 1:
        raise ApplyError(f"expected exactly one ir3_optimize_loop function, found {source.count(FUNCTION)}")

    start = source.index(FUNCTION)
    end = source.find("\n}\n", start)
    if end < 0:
        raise ApplyError("cannot find ir3_optimize_loop function end")
    body = source[start:end + 3]
    if body.count(ENTRY_ANCHOR) != 1:
        raise ApplyError("expected exactly one ir3_optimize_loop entry anchor")
    if body.count(EXIT_ANCHOR) != 1:
        raise ApplyError("expected exactly one ir3_optimize_loop exit anchor")

    body = body.replace(ENTRY_ANCHOR, ENTRY_PATCH.rstrip(), 1)
    body = body.replace(EXIT_ANCHOR, EXIT_PATCH, 1)
    patched = source[:start] + body + source[end + 3:]

    missing = [token for token in REQUIRED if token not in patched]
    if missing or patched.count(MARKER) != 1:
        raise ApplyError("post-patch validation failed: " + ", ".join(missing or ["non-unique marker"]))
    if "compiler->nir_options.max_unroll_iterations_aggressive = 128;" in patched:
        raise ApplyError("compiler-global aggressive-unroll override is forbidden")
    return patched


def apply_to_mesa(mesa_dir: Path) -> None:
    target = mesa_dir / SOURCE
    if not target.is_file():
        raise ApplyError(f"pinned IR3 NIR source is missing: {target}")
    old = target.read_text(encoding="utf-8")
    new = transform_source(old)
    if new != old:
        target.write_text(new, encoding="utf-8")
        print("[A840-FORGE] compute-only aggressive NIR loop unroll budget set to 128")
    else:
        print("[A840-FORGE] compute-only A840 aggressive-unroll option already installed")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mesa-dir", type=Path, required=True)
    args = parser.parse_args()
    try:
        apply_to_mesa(args.mesa_dir)
    except (ApplyError, OSError) as exc:
        print(f"[A840-FORGE][FATAL] {exc}", file=sys.stderr)
        raise SystemExit(2) from exc


if __name__ == "__main__":
    main()
