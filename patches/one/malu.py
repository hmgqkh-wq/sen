#!/usr/bin/env python3
"""
Adreno 850 matrix unit (MALU): VK_KHR_cooperative_matrix for Banners-AIO and the A8xx driver.
Run from the Mesa tree as the last step of either recipe.

The MALU intrinsic must be classified as subgroup-divergent in NIR. Mesa upstream moves and
extends the cmat cases in visit_intrinsic(), so the case is inserted within that switch's existing
cooperative-matrix case group instead of relying on particular neighboring case labels.
All remaining driver/NIR changes stay in the reviewed patch file.

Every precondition is checked; an unknown NIR layout fails closed instead of applying with fuzz.
"""
from __future__ import annotations

import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent / "malu"
DIVERGENCE_FILE = Path("src/compiler/nir/nir_divergence_analysis.c")
INTRINSICS_FILE = Path("src/compiler/nir/nir_intrinsics.py")
PATCH_MARKER = 'intrinsic("cmat_muladd_ir3",'
CASE = "nir_intrinsic_cmat_muladd_ir3"
FUNCTION_MARKER = "visit_intrinsic(nir_intrinsic_instr *instr"
SWITCH_MARKER = "switch (instr->intrinsic)"


def ensure_divergence_case(path: Path) -> bool:
    """Insert the MALU intrinsic into visit_intrinsic's cmat case group.

    Returns True when a line was added, False when the exact case was already present.
    Raises ValueError if the function/switch/cmat group is missing or the case is duplicated.
    """
    content = path.read_text()
    import re

    function_start = content.find(FUNCTION_MARKER)
    if function_start < 0:
        raise ValueError(f"{path}: {FUNCTION_MARKER!r} was not found")
    switch_start = content.find(SWITCH_MARKER, function_start)
    if switch_start < 0:
        raise ValueError(f"{path}: {SWITCH_MARKER!r} was not found in visit_intrinsic")
    function_end_match = re.search(r"(?m)^\}[ \t]*$", content[switch_start:])
    if not function_end_match:
        raise ValueError(f"{path}: could not find the end of visit_intrinsic")
    switch_body = content[switch_start:switch_start + function_end_match.start()]

    case_re = re.compile(r"(?m)^[ \t]*case[ \t]+" + re.escape(CASE) + r":[ \t]*$")
    existing_in_switch = case_re.findall(switch_body)
    existing_in_file = case_re.findall(content)
    if len(existing_in_file) > 1:
        raise ValueError(f"{path}: duplicate {CASE} cases ({len(existing_in_file)})")
    if len(existing_in_switch) == 1:
        return False
    if existing_in_file:
        raise ValueError(f"{path}: {CASE} exists outside visit_intrinsic's intrinsic switch")

    # Anchor to the first cooperative-matrix case in visit_intrinsic, not a particular
    # neighboring intrinsic. Upstream may add, remove, or reorder cmat variants.
    anchor_re = re.compile(r"(?m)^([ \t]*case[ \t]+nir_intrinsic_cmat_[A-Za-z0-9_]+:[ \t]*)$")
    anchors = list(anchor_re.finditer(switch_body))
    if not anchors:
        raise ValueError(f"{path}: no cooperative-matrix case found in visit_intrinsic switch")

    match = anchors[0]
    indent = match.group(1).split("case", 1)[0]
    insertion = match.group(0) + "\n" + indent + f"case {CASE}:"
    absolute_start = switch_start + match.start()
    absolute_end = switch_start + match.end()
    updated = content[:absolute_start] + insertion + content[absolute_end:]
    # Atomic replacement prevents a partial write if the runner is interrupted.
    temp = path.with_name(path.name + ".malu-tmp")
    temp.write_text(updated)
    temp.replace(path)
    return True


def run_apply(patch: Path) -> None:
    """Apply exactly, or accept an already-applied patch; never use fuzz."""
    check = subprocess.run(
        ["git", "apply", "--check", str(patch)], capture_output=True, text=True
    )
    if check.returncode == 0:
        subprocess.run(
            ["git", "apply", "--whitespace=nowarn", str(patch)], check=True
        )
        print(f"malu.py: {patch.name}: applied")
        return

    reverse = subprocess.run(
        ["git", "apply", "-R", "--check", str(patch)], capture_output=True, text=True
    )
    if reverse.returncode == 0:
        print(f"malu.py: {patch.name}: already in the tree")
        return

    message = check.stderr.strip() or reverse.stderr.strip() or "unknown patch mismatch"
    raise RuntimeError(f"{patch.name} does not apply exactly: {message}")


def main() -> None:
    if not Path("src/freedreno/vulkan/tu_device.cc").is_file():
        sys.exit("malu.py: run from the Mesa source tree")
    if not DIVERGENCE_FILE.is_file() or not INTRINSICS_FILE.is_file():
        sys.exit("malu.py: required NIR source files are missing")

    patches = sorted(HERE.glob("*.patch"))
    if not patches:
        sys.exit("malu.py: no patches in patches/one/malu")

    # The patch file deliberately no longer edits nir_divergence_analysis.c. This semantic
    # insertion tolerates upstream movement, additions, and removals among adjacent cmat cases.
    for patch in patches:
        if "nir_divergence_analysis.c" in patch.read_text():
            sys.exit(
                f"malu.py: {patch.name} still contains a context-sensitive divergence hunk; "
                "move it to ensure_divergence_case()"
            )

    try:
        changed = ensure_divergence_case(DIVERGENCE_FILE)
    except ValueError as exc:
        sys.exit(f"malu.py: NIR divergence precondition failed: {exc}")
    print(
        "malu.py: NIR divergence case: "
        + ("inserted in the cmat subgroup case group" if changed else "already present")
    )

    for patch in patches:
        try:
            run_apply(patch)
        except (RuntimeError, subprocess.CalledProcessError) as exc:
            sys.exit(f"malu.py: {exc}")

    intrinsics = INTRINSICS_FILE.read_text()
    if intrinsics.count(PATCH_MARKER) != 1:
        sys.exit(
            f"malu.py: expected one {PATCH_MARKER!r} declaration after patch application; "
            f"found {intrinsics.count(PATCH_MARKER)}"
        )
    if ensure_divergence_case(DIVERGENCE_FILE):
        sys.exit("malu.py: internal error: divergence case was not retained")

    print("malu.py: done")


if __name__ == "__main__":
    main()
