#!/usr/bin/env python3
"""Avoid predicating SFU-bearing leaf branches on the exact Adreno 840."""
from __future__ import annotations

import argparse
from pathlib import Path
import sys

SOURCE = Path("src/freedreno/ir3/ir3_compiler_nir.c")
PRED_BEGIN = "static struct ir3_instruction *\nemit_predicated_branch("
PRED_END = "\nstatic struct ir3_instruction *\nemit_conditional_branch("
PREDICATE_ANCHOR = "   if (!nif_can_be_predicated(nif))"
MARKER = "A840 FORGE: avoid SFU predication"
HELPERS = r'''/* A840 FORGE: avoid SFU predication for leaf branches. */
static bool
a840_block_has_sfu_alu(nir_block *block)
{
   nir_foreach_instr (instr, block) {
      if (instr->type != nir_instr_type_alu)
         continue;

      switch (nir_instr_as_alu(instr)->op) {
      case nir_op_frsq:
      case nir_op_fsqrt:
      case nir_op_frcp:
      case nir_op_fexp2:
      case nir_op_flog2:
      case nir_op_fsin:
      case nir_op_fcos:
         return true;
      default:
         break;
      }
   }

   return false;
}

static bool
a840_if_has_sfu_alu(nir_if *nif)
{
   if (!exec_list_is_singular(&nif->then_list) ||
       !exec_list_is_singular(&nif->else_list))
      return false;

   return a840_block_has_sfu_alu(nir_if_first_then_block(nif)) ||
          a840_block_has_sfu_alu(nir_if_first_else_block(nif));
}

'''


class ApplyError(RuntimeError):
    pass


def _predicated_function_span(source: str) -> tuple[int, int]:
    begin_count = source.count(PRED_BEGIN)
    end_count = source.count(PRED_END)
    if begin_count != 1 or end_count != 1:
        raise ApplyError(
            "expected one emit_predicated_branch and one following "
            f"emit_conditional_branch boundary; found predicated={begin_count}, "
            f"conditional={end_count}"
        )
    start = source.index(PRED_BEGIN)
    end = source.index(PRED_END, start + len(PRED_BEGIN))
    if end < 0:
        raise ApplyError("emit_predicated_branch does not precede emit_conditional_branch")
    return start, end


def transform_source(source: str) -> str:
    start, end = _predicated_function_span(source)
    function = source[start:end]
    marker_count = source.count(MARKER)

    if marker_count:
        if marker_count != 1:
            raise ApplyError(f"expected one A840 SFU marker, found {marker_count}")
        required = (
            "static bool\na840_block_has_sfu_alu(nir_block *block)",
            "static bool\na840_if_has_sfu_alu(nir_if *nif)",
            "ctx->compiler->dev_id->chip_id == 0xffff44050A31",
            "a840_if_has_sfu_alu(nif)",
        )
        missing = [item for item in required if source.count(item) != 1]
        if missing:
            raise ApplyError(f"existing A840 SFU patch is incomplete: {missing}")
        return source

    if source.count(PREDICATE_ANCHOR) != 1 or function.count(PREDICATE_ANCHOR) != 1:
        raise ApplyError("expected one predication decision anchor inside emit_predicated_branch")

    updated = source[:start] + HELPERS + source[start:]
    start, end = _predicated_function_span(updated)
    function = updated[start:end]
    guard = (
        "   if (ctx->compiler->dev_id->chip_id == 0xffff44050A31 &&\n"
        "       a840_if_has_sfu_alu(nif))\n"
        "      return NULL;\n\n"
    )
    updated_function = function.replace(PREDICATE_ANCHOR, guard + PREDICATE_ANCHOR, 1)
    updated = updated[:start] + updated_function + updated[end:]
    if updated.count(MARKER) != 1:
        raise ApplyError("A840 SFU patch marker was not installed exactly once")
    return updated


def apply_to_mesa(mesa_dir: Path) -> None:
    target = mesa_dir / SOURCE
    if not target.is_file():
        raise ApplyError(f"pinned IR3 source is missing: {target}")
    original = target.read_text(encoding="utf-8")
    updated = transform_source(original)
    if updated != original:
        target.write_text(updated, encoding="utf-8")
        print("[A840-FORGE] SFU-bearing leaf branches avoid predication on exact A840")
    else:
        print("[A840-FORGE] A840 SFU branch selection already installed")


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
