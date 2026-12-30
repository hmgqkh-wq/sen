#!/usr/bin/env python3
"""Install the conservative IR3/NIR if-store-forward optimization."""
from __future__ import annotations

import argparse
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PATCHES = (
    Path("patches/a840/rebased/nir-if-store-forward.patch"),
    Path("patches/a840/rebased/ir3-if-store-forward.patch"),
)

class ApplyError(RuntimeError):
    pass

def _state(mesa: Path, patch_path: Path) -> str:
    header = (mesa / "src/compiler/nir/nir.h").read_text(encoding="utf-8")
    meson = (mesa / "src/compiler/nir/meson.build").read_text(encoding="utf-8")
    pass_src = mesa / "src/compiler/nir/nir_opt_if_store_forward.c"
    ir3 = (mesa / "src/freedreno/ir3/ir3_nir.c").read_text(encoding="utf-8")
    if patch_path.name.startswith("nir-"):
        flags = [
            pass_src.is_file(),
            header.count("bool nir_opt_if_store_forward(nir_shader *shader);") == 1,
            meson.count("'nir_opt_if_store_forward.c',") == 1,
        ]
        partial = pass_src.exists() or "nir_opt_if_store_forward" in header or "nir_opt_if_store_forward.c" in meson
    else:
        flags = [ir3.count("OPT(s, nir_opt_if_store_forward)") == 1]
        partial = "nir_opt_if_store_forward" in ir3
    if all(flags):
        return "present"
    if partial:
        raise ApplyError(f"partial/ambiguous installation detected for {patch_path.name}")
    return "absent"

def _apply(mesa: Path, patch_path: Path) -> None:
    result = subprocess.run(
        ["patch", "--batch", "-p1", "--fuzz=0", "--forward", "--no-backup-if-mismatch"],
        cwd=mesa, input=(ROOT / patch_path).read_bytes(),
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False,
    )
    output = result.stdout.decode("utf-8", errors="replace")
    if output:
        print(output, end="")
    if result.returncode:
        raise ApplyError(f"strict zero-fuzz patch application failed: {patch_path.name}")

def validate(mesa: Path) -> None:
    header = (mesa / "src/compiler/nir/nir.h").read_text(encoding="utf-8")
    meson = (mesa / "src/compiler/nir/meson.build").read_text(encoding="utf-8")
    pass_src = mesa / "src/compiler/nir/nir_opt_if_store_forward.c"
    ir3 = (mesa / "src/freedreno/ir3/ir3_nir.c").read_text(encoding="utf-8")
    source = pass_src.read_text(encoding="utf-8") if pass_src.is_file() else ""
    checks = {
        "NIR source": pass_src.is_file(),
        "NIR declaration": header.count("bool nir_opt_if_store_forward(nir_shader *shader);") == 1,
        "Meson registration": meson.count("'nir_opt_if_store_forward.c',") == 1,
        "IR3 hook": ir3.count("OPT(s, nir_opt_if_store_forward)") == 1,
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
    print("[A840-FORGE] NIR branch-store forwarding enabled for IR3 compute/kernel lowering")

def apply(mesa: Path) -> None:
    for patch_path in PATCHES:
        if _state(mesa, patch_path) == "present":
            print(f"[A840-FORGE] {patch_path.name}: already installed")
        else:
            _apply(mesa, patch_path)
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
