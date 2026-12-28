#!/usr/bin/env python3
"""Rebuild the original Mesa source archive from the two package ZIPs."""
from pathlib import Path
import hashlib, os, sys
root = Path(__file__).resolve().parent
parts = [root / "mesa-source.tar.gz.part1", root / "mesa-source.tar.gz.part2"]
out = root / "mesa-source.tar.gz"
expected_size = 56096363
expected_sha256 = "fd128d8bd7de88aca83ef914c581004f27774eba5a37cce20333f18204ca71d8"
tmp = root / "mesa-source.tar.gz.rebuilding"
try:
    h = hashlib.sha256()
    total = 0
    with tmp.open("wb") as dst:
        for p in parts:
            if not p.is_file():
                raise FileNotFoundError(f"Missing {p.name}. Extract BOTH ZIP files into the same folder first.")
            with p.open("rb") as src:
                while True:
                    block = src.read(1024 * 1024)
                    if not block: break
                    dst.write(block); h.update(block); total += len(block)
    if total != expected_size or h.hexdigest() != expected_sha256:
        raise ValueError("Size/hash check failed; the two parts may be incomplete or mismatched.")
    os.replace(tmp, out)
    print(f"OK: {out.name} rebuilt ({total} bytes); both parts verified.")
except Exception as e:
    try: tmp.unlink(missing_ok=True)
    except Exception: pass
    print(f"ERROR: {e}", file=sys.stderr)
    sys.exit(1)
