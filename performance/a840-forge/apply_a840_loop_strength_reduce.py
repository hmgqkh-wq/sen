#!/usr/bin/env python3
"""Install A840-only NIR loop strength reduction before compute loop unrolling."""
from __future__ import annotations
import argparse
from pathlib import Path
import sys

NIR_SOURCE = Path("src/compiler/nir/nir_opt_loop_strength_reduce.c")
NIR_MESON = Path("src/compiler/nir/meson.build")
NIR_HEADER = Path("src/compiler/nir/nir.h")
NIR_TEST_SOURCE = Path("src/compiler/nir/tests/loop_strength_reduce_tests.cpp")
IR3_SOURCE = Path("src/freedreno/ir3/ir3_nir.c")
FORGE_SOURCE = Path("performance/a840-forge/nir_opt_loop_strength_reduce.c")
FORGE_TEST_SOURCE = Path("performance/a840-forge/nir_loop_strength_reduce_tests.cpp")

MESON_ANCHOR = "  'nir_opt_loop.c',"
MESON_MARKER = "  'nir_opt_loop_strength_reduce.c',"
HEADER_ANCHOR = "bool nir_opt_loop(nir_shader *shader);"
HEADER_MARKER = "bool nir_opt_loop_strength_reduce(nir_shader *shader);"
TEST_MESON_ANCHOR = "          'tests/opt_loop_tests.cpp',"
TEST_MESON_MARKER = "          'tests/loop_strength_reduce_tests.cpp',"
HOOK_ANCHOR = """      progress |= OPT(s, nir_opt_if, nir_opt_if_optimize_phi_true_false);
      progress |= OPT(s, nir_opt_loop_unroll);
"""
HOOK_MARKER = "A840 FORGE: strength-reduce exact A840 compute loops"
HOOK_REPLACEMENT = """      /* A840 FORGE: strength-reduce exact A840 compute loops before unrolling. */
      if (s->info.stage == MESA_SHADER_COMPUTE &&
          compiler->dev_id->chip_id == 0xffff44050A31)
         progress |= OPT(s, nir_opt_loop_strength_reduce);

      progress |= OPT(s, nir_opt_if, nir_opt_if_optimize_phi_true_false);
      progress |= OPT(s, nir_opt_loop_unroll);
"""

REQUIRED_INPUT_KEYS = ("meson", "header", "ir3", "forge", "forge_test")

class ApplyError(RuntimeError):
    pass

def _replace_once(source: str, anchor: str, replacement: str, label: str) -> str:
    count = source.count(anchor)
    if count != 1:
        raise ApplyError(f"{label}: expected exactly one anchor, found {count}")
    return source.replace(anchor, replacement, 1)

def transform_meson(source: str) -> str:
    if MESON_MARKER in source:
        if source.count(MESON_MARKER) != 1:
            raise ApplyError("NIR Meson registration is duplicated")
        return source
    return _replace_once(source, MESON_ANCHOR, MESON_ANCHOR + "\n" + MESON_MARKER,
                         "NIR Meson registration")

def transform_header(source: str) -> str:
    if HEADER_MARKER in source:
        if source.count(HEADER_MARKER) != 1:
            raise ApplyError("NIR function declaration is duplicated")
        return source
    return _replace_once(source, HEADER_ANCHOR, HEADER_ANCHOR + "\n" + HEADER_MARKER,
                         "NIR header declaration")

def transform_test_meson(source: str) -> str:
    if TEST_MESON_MARKER in source:
        if source.count(TEST_MESON_MARKER) != 1:
            raise ApplyError("NIR semantic test registration is duplicated")
        return source
    return _replace_once(source, TEST_MESON_ANCHOR,
                         TEST_MESON_MARKER + "\n" + TEST_MESON_ANCHOR,
                         "NIR semantic test registration")

def transform_ir3(source: str) -> str:
    marker_count = source.count(HOOK_MARKER)
    if marker_count:
        required = ("s->info.stage == MESA_SHADER_COMPUTE",
                    "compiler->dev_id->chip_id == 0xffff44050A31",
                    "OPT(s, nir_opt_loop_strength_reduce)")
        if marker_count != 1 or any(source.count(x) != 1 for x in required):
            raise ApplyError("existing A840 loop-strength-reduction hook is incomplete or duplicated")
        return source
    return _replace_once(source, HOOK_ANCHOR, HOOK_REPLACEMENT, "IR3 compute-loop hook")

def apply_to_mesa(project_root: Path, mesa_dir: Path) -> None:
    paths = {"meson": mesa_dir / NIR_MESON, "header": mesa_dir / NIR_HEADER,
             "ir3": mesa_dir / IR3_SOURCE, "forge": project_root / FORGE_SOURCE,
             "forge_test": project_root / FORGE_TEST_SOURCE,
             "nir_test_source": mesa_dir / NIR_TEST_SOURCE,
             "nir_pass": mesa_dir / NIR_SOURCE}
    missing = [str(paths[key]) for key in REQUIRED_INPUT_KEYS if not paths[key].is_file()]
    if missing:
        raise ApplyError(f"required strength-reduction input is missing: {missing}")
    meson = transform_meson(paths["meson"].read_text(encoding="utf-8"))
    meson = transform_test_meson(meson)
    header = transform_header(paths["header"].read_text(encoding="utf-8"))
    ir3 = transform_ir3(paths["ir3"].read_text(encoding="utf-8"))
    pass_source = paths["forge"].read_text(encoding="utf-8")
    test_source = paths["forge_test"].read_text(encoding="utf-8")
    if "nir_opt_loop_strength_reduce(nir_shader *shader)" not in pass_source:
        raise ApplyError("bundled NIR strength-reduction implementation is incomplete")
    if paths["nir_pass"].exists() and paths["nir_pass"].read_text(encoding="utf-8") != pass_source:
        raise ApplyError("Mesa already contains a different NIR strength-reduction implementation")
    if paths["nir_test_source"].exists() and paths["nir_test_source"].read_text(encoding="utf-8") != test_source:
        raise ApplyError("Mesa already contains a different NIR strength-reduction semantic test")
    paths["meson"].write_text(meson, encoding="utf-8")
    paths["header"].write_text(header, encoding="utf-8")
    paths["ir3"].write_text(ir3, encoding="utf-8")
    if not paths["nir_pass"].exists():
        paths["nir_pass"].write_text(pass_source, encoding="utf-8")
    if not paths["nir_test_source"].exists():
        paths["nir_test_source"].write_text(test_source, encoding="utf-8")
    print("[A840-FORGE] NIR affine integer-multiply strength reduction installed for exact A840 compute shaders")

def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--project-root", type=Path, required=True)
    parser.add_argument("--mesa-dir", type=Path, required=True)
    args = parser.parse_args()
    try:
        apply_to_mesa(args.project_root, args.mesa_dir)
    except (ApplyError, OSError) as exc:
        print(f"[A840-FORGE][FATAL] {exc}", file=sys.stderr)
        raise SystemExit(2) from exc

if __name__ == "__main__":
    main()
