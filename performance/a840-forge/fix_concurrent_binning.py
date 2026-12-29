#!/usr/bin/env python3
"""Apply the A840-only concurrent-binning guard in tu_CreateDevice safely."""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path


class FixError(RuntimeError):
    pass


OLD_HACK = (
    "   /* HACK: disable concurrent binning for now */\n"
    "   tu_env.debug |= TU_DEBUG_NO_CONCURRENT_BINNING;"
)

OLD_BAD_GUARD = r'''   /*
    * Preserve the conservative no-concurrent-binning default everywhere.
    * Only the exact A840 KGSL device may opt in through an explicit setting.
    * This guard is intentionally local to tu_CreateDevice.
    */
   {
      const char *a840_concurrent_binning_override =
         os_get_option("TU_A840_CONCURRENT_BINNING");
      const bool a840_concurrent_binning_allowed =
         device->dev_id.chip_id == 0xffff44050A31 && is_kgsl(instance) &&
         a840_concurrent_binning_override &&
         strcmp(a840_concurrent_binning_override, "1") == 0;
      if (!a840_concurrent_binning_allowed)
         tu_env.debug |= TU_DEBUG_NO_CONCURRENT_BINNING;
   }'''

CORRECT_GUARD = r'''   /*
    * Preserve the conservative no-concurrent-binning default everywhere.
    * Only the exact A840 KGSL device may opt in through an explicit setting.
    * This guard is intentionally local to tu_CreateDevice.
    */
   {
      const char *a840_concurrent_binning_override =
         os_get_option("TU_A840_CONCURRENT_BINNING");
      const bool a840_concurrent_binning_allowed =
         physical_device->dev_id.chip_id == 0xffff44050A31 &&
         is_kgsl(physical_device->instance) &&
         a840_concurrent_binning_override &&
         strcmp(a840_concurrent_binning_override, "1") == 0;
      if (!a840_concurrent_binning_allowed)
         tu_env.debug |= TU_DEBUG_NO_CONCURRENT_BINNING;
   }'''


def _matching_delimiter(source: str, opening: int, left: str, right: str) -> int:
    depth = 0
    i = opening
    state = "code"
    while i < len(source):
        ch = source[i]
        nxt = source[i + 1] if i + 1 < len(source) else ""
        if state == "line":
            if ch == "\n":
                state = "code"
        elif state == "block":
            if ch == "*" and nxt == "/":
                state = "code"
                i += 1
        elif state in ("string", "char"):
            if ch == "\\":
                i += 1
            elif (state == "string" and ch == '"') or (state == "char" and ch == "'"):
                state = "code"
        else:
            if ch == "/" and nxt == "/":
                state = "line"
                i += 1
            elif ch == "/" and nxt == "*":
                state = "block"
                i += 1
            elif ch == '"':
                state = "string"
            elif ch == "'":
                state = "char"
            elif ch == left:
                depth += 1
            elif ch == right:
                depth -= 1
                if depth == 0:
                    return i
        i += 1
    return -1


def _create_device_body(source: str) -> tuple[int, int, str]:
    matches = list(re.finditer(r"\btu_CreateDevice\s*\(", source))
    if len(matches) != 1:
        raise FixError(f"expected one tu_CreateDevice() definition, found {len(matches)}")
    open_paren = source.find("(", matches[0].start())
    close_paren = _matching_delimiter(source, open_paren, "(", ")")
    if close_paren < 0:
        raise FixError("cannot parse tu_CreateDevice() parameter list")
    opening = source.find("{", close_paren + 1)
    if opening < 0:
        raise FixError("cannot locate tu_CreateDevice() body")
    closing = _matching_delimiter(source, opening, "{", "}")
    if closing < 0:
        raise FixError("cannot locate end of tu_CreateDevice() body")
    body = source[opening + 1:closing]
    alias = re.search(
        r"(?:TU|VK)_FROM_HANDLE\s*\(\s*tu_physical_device\s*,\s*"
        r"physical_device\s*,\s*physicalDevice\s*\)",
        body,
    )
    if not alias:
        raise FixError("tu_CreateDevice() has no physical_device handle; refusing rewrite")
    return opening, closing, body


def apply_concurrent_binning_guard(mesa_dir: Path) -> bool:
    path = mesa_dir / "src/freedreno/vulkan/tu_device.cc"
    try:
        source = path.read_text(encoding="utf-8")
    except OSError as exc:
        raise FixError(f"cannot read {path}: {exc}") from exc

    opening, closing, body = _create_device_body(source)
    correct_count = body.count(CORRECT_GUARD)
    bad_count = body.count(OLD_BAD_GUARD)
    hack_count = body.count(OLD_HACK)

    if correct_count == 1 and bad_count == 0 and hack_count == 0:
        return False
    if correct_count > 1:
        raise FixError("correct A840 guard appears more than once in tu_CreateDevice()")

    candidates = bad_count + hack_count
    if candidates != 1:
        raise FixError(
            "refusing ambiguous concurrent-binning rewrite: expected exactly one "
            f"known old guard or upstream HACK in tu_CreateDevice(), found {candidates}"
        )

    if bad_count:
        updated_body = body.replace(OLD_BAD_GUARD, CORRECT_GUARD, 1)
    else:
        updated_body = body.replace(OLD_HACK, CORRECT_GUARD, 1)

    updated = source[:opening + 1] + updated_body + source[closing:]
    _new_opening, _new_closing, verified_body = _create_device_body(updated)
    if verified_body.count(CORRECT_GUARD) != 1:
        raise FixError("post-write validation failed: corrected guard is not unique")
    if re.search(r"(?<!physical_)device->dev_id\.chip_id", CORRECT_GUARD):
        raise FixError("internal error: invalid tu_device member access remains")
    if "is_kgsl(instance)" in CORRECT_GUARD:
        raise FixError("internal error: unbound instance reference remains")
    if updated.count("TU_DEBUG_NO_CONCURRENT_BINNING") != source.count("TU_DEBUG_NO_CONCURRENT_BINNING"):
        raise FixError("rewrite unexpectedly changed NO_CONCURRENT_BINNING reference count")

    try:
        path.write_text(updated, encoding="utf-8")
    except OSError as exc:
        raise FixError(f"cannot write {path}: {exc}") from exc
    return True


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Apply the A840 tu_CreateDevice concurrent-binning guard")
    parser.add_argument("--mesa-dir", required=True, type=Path)
    args = parser.parse_args(argv)
    try:
        changed = apply_concurrent_binning_guard(args.mesa_dir)
    except FixError as exc:
        print(f"[A840-FORGE][ERROR] {exc}", file=sys.stderr)
        return 2
    print("A840 tu_CreateDevice guard: " + ("corrected" if changed else "already correct"))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
