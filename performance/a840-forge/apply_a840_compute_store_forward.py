#!/usr/bin/env python3
"""Install conservative NIR store forwarding and its IR3 compute/kernel hook."""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
NIR_SOURCE = Path("performance/a840-forge/nir_opt_if_store_forward.c")
NIR_TEST_SOURCE = Path("performance/a840-forge/nir_opt_if_store_forward_tests.cpp")
NIR_TEST_ENTRY = "          'tests/nir_opt_if_store_forward_tests.cpp',"
NIR_TEST_ANCHOR = "          'tests/opt_if_tests.cpp',"
IR3_HOOK = "OPT(s, nir_opt_if_store_forward)"
INITIAL_OPTIMIZE = re.compile(
    r"(?m)^(?P<indent>[ \t]*)struct ir3_optimize_options optimize_options = \{\};\n"
    r"(?P=indent)ir3_optimize_loop\(compiler, &optimize_options, s\);\n"
)

class ApplyError(RuntimeError):
    pass

def _install_nir_pass(mesa: Path) -> None:
    header_path = mesa / "src/compiler/nir/nir.h"
    meson_path = mesa / "src/compiler/nir/meson.build"
    pass_path = mesa / "src/compiler/nir/nir_opt_if_store_forward.c"

    header = header_path.read_text(encoding="utf-8")
    meson = meson_path.read_text(encoding="utf-8")
    pass_source = (ROOT / NIR_SOURCE).read_text(encoding="utf-8")
    declaration = "bool nir_opt_if_store_forward(nir_shader *shader);"
    meson_entry = "  'nir_opt_if_store_forward.c',"

    if pass_path.exists():
        if pass_path.read_text(encoding="utf-8") != pass_source:
            raise ApplyError("NIR store-forward source exists with unexpected contents")
    if header.count(declaration) > 1:
        raise ApplyError("NIR store-forward declaration is duplicated")
    if meson.count(meson_entry) > 1:
        raise ApplyError("NIR store-forward Meson entry is duplicated")

    if declaration not in header and header.count(
        "bool nir_opt_if(nir_shader *shader, nir_opt_if_options options);"
    ) != 1:
        raise ApplyError("cannot uniquely locate nir_opt_if declaration in nir.h")
    if meson_entry not in meson and meson.count("  'nir_opt_if.c',") != 1:
        raise ApplyError("cannot uniquely locate nir_opt_if.c in NIR meson.build")

    updated_header = header
    if declaration not in header:
        anchor = "bool nir_opt_if(nir_shader *shader, nir_opt_if_options options);"
        updated_header = header.replace(anchor, anchor + "\n" + declaration, 1)

    updated_meson = meson
    if meson_entry not in meson:
        anchor = "  'nir_opt_if.c',"
        updated_meson = meson.replace(anchor, anchor + "\n" + meson_entry, 1)

    # All anchors are validated before any file is changed.
    if not pass_path.exists():
        pass_path.write_text(pass_source, encoding="utf-8")
    if updated_header != header:
        header_path.write_text(updated_header, encoding="utf-8")
    if updated_meson != meson:
        meson_path.write_text(updated_meson, encoding="utf-8")
    print("[A840-FORGE] NIR store-forward pass source, declaration and Meson registration installed")

def _install_nir_tests(mesa: Path) -> None:
    meson_path = mesa / "src/compiler/nir/meson.build"
    test_path = mesa / "src/compiler/nir/tests/nir_opt_if_store_forward_tests.cpp"
    meson = meson_path.read_text(encoding="utf-8")
    test_source = (ROOT / NIR_TEST_SOURCE).read_text(encoding="utf-8")

    if test_path.exists() and test_path.read_text(encoding="utf-8") != test_source:
        raise ApplyError("NIR store-forward test source exists with unexpected contents")
    if meson.count(NIR_TEST_ENTRY) > 1:
        raise ApplyError("NIR store-forward test Meson entry is duplicated")
    if NIR_TEST_ENTRY not in meson and meson.count(NIR_TEST_ANCHOR) != 1:
        raise ApplyError("cannot uniquely locate opt_if_tests.cpp in NIR test Meson list")

    updated_meson = meson
    if NIR_TEST_ENTRY not in meson:
        updated_meson = meson.replace(NIR_TEST_ANCHOR,
                                      NIR_TEST_ANCHOR + chr(10) + NIR_TEST_ENTRY, 1)

    # Validate both destinations before changing either one.
    if not test_path.exists():
        test_path.parent.mkdir(parents=True, exist_ok=True)
        test_path.write_text(test_source, encoding="utf-8")
    if updated_meson != meson:
        meson_path.write_text(updated_meson, encoding="utf-8")
    print("[A840-FORGE] native NIR regression tests installed in nir_tests")


def _patch_ir3_source(source: str) -> str:
    count = source.count(IR3_HOOK)
    if count == 1:
        return source
    if count > 1:
        raise ApplyError("IR3 store-forward hook is duplicated")

    fn = source.find("ir3_finalize_nir(")
    if fn < 0:
        raise ApplyError("ir3_finalize_nir() was not found")
    function_end = source.find("\n}\n", fn)
    if function_end < 0:
        raise ApplyError("could not find the end of ir3_finalize_nir()")
    matches = list(INITIAL_OPTIMIZE.finditer(source, fn, function_end + 1))
    if len(matches) != 1:
        raise ApplyError(
            "expected one initial ir3_optimize_loop anchor inside ir3_finalize_nir(); "
            f"found {len(matches)}"
        )

    match = matches[0]
    indent = match.group("indent")
    child = indent + "   "
    insertion = (
        f"{indent}if (s->info.stage == MESA_SHADER_COMPUTE || s->info.stage == MESA_SHADER_KERNEL) {{\n"
        f"{child}if (OPT(s, nir_opt_if_store_forward))\n"
        f"{child}   ir3_optimize_loop(compiler, &optimize_options, s);\n"
        f"{indent}}}\n"
    )
    updated = source[:match.end()] + insertion + source[match.end():]
    if updated.count(IR3_HOOK) != 1:
        raise ApplyError("IR3 hook post-insertion verification failed")
    return updated

def _install_ir3_hook(mesa: Path) -> None:
    path = mesa / "src/freedreno/ir3/ir3_nir.c"
    source = path.read_text(encoding="utf-8")
    updated = _patch_ir3_source(source)
    if updated != source:
        path.write_text(updated, encoding="utf-8")
        print("[A840-FORGE] IR3 store-forward hook inserted after initial optimization loop")

def validate(mesa: Path) -> None:
    header = (mesa / "src/compiler/nir/nir.h").read_text(encoding="utf-8")
    meson = (mesa / "src/compiler/nir/meson.build").read_text(encoding="utf-8")
    pass_src = mesa / "src/compiler/nir/nir_opt_if_store_forward.c"
    ir3 = (mesa / "src/freedreno/ir3/ir3_nir.c").read_text(encoding="utf-8")
    source = pass_src.read_text(encoding="utf-8") if pass_src.is_file() else ""
    fn = ir3.find("ir3_finalize_nir(")
    hook = ir3.find(IR3_HOOK, fn if fn >= 0 else 0)
    prefix = ir3[fn:hook] if fn >= 0 and hook >= 0 else ""
    checks = {
        "NIR source": pass_src.is_file(),
        "native NIR test source": (mesa / "src/compiler/nir/tests/nir_opt_if_store_forward_tests.cpp").is_file(),
        "native NIR test registration": (mesa / "src/compiler/nir/meson.build").read_text(encoding="utf-8").count(NIR_TEST_ENTRY) == 1,
        "NIR declaration": header.count("bool nir_opt_if_store_forward(nir_shader *shader);") == 1,
        "Meson registration": meson.count("'nir_opt_if_store_forward.c',") == 1,
        "IR3 hook": ir3.count(IR3_HOOK) == 1,
        "compute/kernel guard": "MESA_SHADER_COMPUTE" in prefix and "MESA_SHADER_KERNEL" in prefix,
        "SSBO/global load-store coverage": all(x in source for x in (
            "nir_intrinsic_store_ssbo", "nir_intrinsic_load_ssbo",
            "nir_intrinsic_store_global", "nir_intrinsic_load_global")),
        "volatile/coherent exclusions": "ACCESS_VOLATILE | ACCESS_COHERENT" in source,
        "memory-effect barrier": "writes_memory" in source,
        "phi replacement": "nir_phi_instr_create" in source and "nir_def_replace" in source,
    }
    failed = [name for name, ok in checks.items() if not ok]
    if failed:
        raise ApplyError("store-forward source validation failed: " + ", ".join(failed))
    print("[A840-FORGE] NIR branch-store forwarding enabled for compute/kernel lowering")

def apply(mesa: Path) -> None:
    header = (mesa / "src/compiler/nir/nir.h").read_text(encoding="utf-8")
    meson = (mesa / "src/compiler/nir/meson.build").read_text(encoding="utf-8")
    pass_src = mesa / "src/compiler/nir/nir_opt_if_store_forward.c"
    nir_present = (
        pass_src.is_file()
        and header.count("bool nir_opt_if_store_forward(nir_shader *shader);") == 1
        and meson.count("'nir_opt_if_store_forward.c',") == 1
    )
    nir_partial = (
        pass_src.exists()
        or "nir_opt_if_store_forward" in header
        or "nir_opt_if_store_forward.c" in meson
    )
    if nir_present:
        print("[A840-FORGE] NIR pass: already installed")
    elif nir_partial:
        raise ApplyError("partial NIR store-forward installation; refusing to guess")
    else:
        _install_nir_pass(mesa)

    _install_nir_tests(mesa)
    _install_ir3_hook(mesa)
    validate(mesa)

def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mesa-dir", required=True, type=Path)
    args = parser.parse_args()
    try:
        apply(args.mesa_dir.resolve())
    except (OSError, ApplyError) as exc:
        print(f"[A840-FORGE][ERROR] {exc}", file=sys.stderr)
        return 2
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
