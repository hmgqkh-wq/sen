#!/usr/bin/env python3
"""Install conservative NIR store forwarding and its IR3 compute/kernel hook."""
from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
NIR_PATCH = Path("patches/a840/rebased/nir-if-store-forward.patch")
IR3_HOOK = "OPT(s, nir_opt_if_store_forward)"
RUNTIME_UNROLL = re.compile(
    r"(?m)^(?P<indent>[ \t]*)if \(OPT\(s, nir_opt_loop_unroll_runtime, 4, 80\)\)\n"
    r"(?P=indent)   ir3_optimize_loop\(compiler, &loop_options, s\);\n"
)

class ApplyError(RuntimeError):
    pass

def _apply_nir_patch(mesa: Path) -> None:
    result = subprocess.run(
        ["patch", "--batch", "-p1", "--fuzz=0", "--forward", "--no-backup-if-mismatch"],
        cwd=mesa, input=(ROOT / NIR_PATCH).read_bytes(),
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False,
    )
    output = result.stdout.decode("utf-8", errors="replace")
    if output:
        print(output, end="")
    if result.returncode:
        raise ApplyError("strict zero-fuzz NIR store-forward patch failed")

def _patch_ir3_source(source: str) -> str:
    count = source.count(IR3_HOOK)
    if count == 1:
        return source
    if count > 1:
        raise ApplyError("IR3 store-forward hook is duplicated")

    fn = source.find("ir3_finalize_nir(")
    if fn < 0:
        raise ApplyError("ir3_finalize_nir() was not found")
    matches = list(RUNTIME_UNROLL.finditer(source, fn))
    if len(matches) != 1:
        raise ApplyError(
            "expected one runtime-unroll anchor inside ir3_finalize_nir(); "
            f"found {len(matches)}"
        )

    match = matches[0]
    prefix = source[fn:match.start()]
    if "MESA_SHADER_COMPUTE" not in prefix or "MESA_SHADER_KERNEL" not in prefix:
        raise ApplyError(
            "runtime-unroll anchor is not preceded by the compute/kernel stage guard"
        )

    indent = match.group("indent")
    insertion = (
        f"{indent}if (OPT(s, nir_opt_if_store_forward))\\n"
        f"{indent}   ir3_optimize_loop(compiler, &loop_options, s);\\n"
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
        print("[A840-FORGE] IR3 store-forward hook inserted after runtime unroll")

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
        _apply_nir_patch(mesa)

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
