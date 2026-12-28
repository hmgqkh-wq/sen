#!/usr/bin/env python3
"""Fail the A840v2 build unless Mesa's exact 3-slice A840 profile is present."""
from pathlib import Path
import re
import sys

path = Path("src/freedreno/common/freedreno_devices.py")
source = path.read_text()
needle = 'GPUId(chip_id=0xffff44050A31, name="Adreno (TM) 840")'
pos = source.find(needle)
if pos < 0:
    sys.exit("A840v2 profile: expected KGSL chip ID 0xffff44050A31 was not found")
start = source.rfind("add_gpus([", 0, pos)
end = source.find("\n    ))", pos)
if start < 0 or end < 0:
    sys.exit("A840v2 profile: could not isolate the A840 device block")
block = source[start:end]
checks = {
    "18 MiB GMEM": r"gmem_size\s*=\s*18\s*\*\s*1024\s*\*\s*1024",
    "six CCUs": r"num_ccu\s*=\s*6",
    "three slices": r"num_slices\s*=\s*3",
    "32 KiB compute shared memory baseline": r"cs_shared_mem_size\s*=\s*32\s*\*\s*1024",
    "32 max waves": r"max_waves\s*=\s*32",
    "16 workgroup waves": r"max_wg_waves\s*=\s*16",
}
for label, pattern in checks.items():
    if not re.search(pattern, block):
        sys.exit(f"A840v2 profile: required setting missing or changed: {label}")
# The A8xx family baseline must keep the Mesa upstream-safe subgroup/thread-size setting.
base_start = source.find("a8xx_base = GPUProps(")
base_end = source.find("\na8xx_base_raw_magic_regs", base_start)
if base_start < 0 or base_end < 0:
    sys.exit("A840v2 profile: could not isolate a8xx_base GPUProps block")
base_block = source[base_start:base_end]
if base_block.count("supports_double_threadsize = False,") != 1:
    sys.exit("A840v2 profile: a8xx_base must contain exactly one supports_double_threadsize = False")
if "supports_double_threadsize = True," in base_block:
    sys.exit("A840v2 profile: unsafe supports_double_threadsize=True detected")

compile(source, str(path), "exec")
print("A840v2 profile verified: 0xffff44050A31 / 18 MiB GMEM / 6 CCU / 3 slices / 32 KiB shared memory / double_threadsize=False")
