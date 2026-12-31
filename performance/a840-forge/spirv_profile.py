#!/usr/bin/env python3
"""Build a static, explicitly non-measured genome from validated SPIR-V modules.

The output is intended to guide A840 shader experiments. It never claims that
static instruction counts are hardware counters or measured bottlenecks.
"""
from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
from collections import Counter
from pathlib import Path
from typing import Any

SCHEMA = "a840-spirv-genome-v1"
INSTRUCTION = re.compile(r"^\s*(?:%[^\s]+\s*=\s*)?(Op[A-Za-z0-9_]+)\b(.*)$")
ENTRY = re.compile(r'\bOpEntryPoint\s+(\w+)\s+%(\S+)\s+"([^"]+)"')
LOCAL_SIZE = re.compile(r"\bOpExecutionMode\s+%(\S+)\s+LocalSize\s+(\d+)\s+(\d+)\s+(\d+)")
BINDING = re.compile(r"\bOpDecorate\s+%(\S+)\s+Binding\s+(\d+)")
DESCRIPTOR_SET = re.compile(r"\bOpDecorate\s+%(\S+)\s+DescriptorSet\s+(\d+)")
STORAGE_CLASS = re.compile(r"\bOpVariable\s+%\S+\s+(\w+)\b")

CATEGORY_PREFIXES = {
    "float_alu": ("OpFAdd", "OpFSub", "OpFMul", "OpFDiv", "OpFRem", "OpFMod",
                  "OpVectorTimes", "OpMatrixTimes", "OpDot", "OpExtInst"),
    "integer_alu": ("OpIAdd", "OpISub", "OpIMul", "OpUDiv", "OpSDiv",
                    "OpUMod", "OpSRem", "OpSMod", "OpShift", "OpBitwise",
                    "OpBitField", "OpNot", "OpSelect"),
    "memory": ("OpLoad", "OpStore", "OpCopyMemory", "OpAccessChain",
               "OpInBoundsAccessChain", "OpPtrAccessChain", "OpArrayLength"),
    "texture": ("OpImage", "OpSampledImage", "OpImageTexelPointer"),
    "control": ("OpBranch", "OpSwitch", "OpSelectionMerge", "OpLoopMerge",
                "OpPhi", "OpReturn", "OpReturnValue", "OpKill", "OpDemoteToHelperInvocation"),
    "barrier": ("OpControlBarrier", "OpMemoryBarrier"),
    "subgroup": ("OpGroupNonUniform", "OpGroupAsyncCopy", "OpGroupWaitEvents"),
    "conversion": ("OpConvert", "OpBitcast", "OpSConvert", "OpUConvert", "OpFConvert"),
    "composite": ("OpComposite", "OpVectorShuffle", "OpVectorExtractDynamic",
                  "OpVectorInsertDynamic"),
}


class ProfileError(ValueError):
    pass


def _category(opcode: str) -> str:
    for category, prefixes in CATEGORY_PREFIXES.items():
        if any(opcode.startswith(prefix) for prefix in prefixes):
            return category
    if opcode in {"OpLabel", "OpFunction", "OpFunctionParameter", "OpFunctionEnd",
                  "OpVariable", "OpDecorate", "OpMemberDecorate", "OpName",
                  "OpEntryPoint", "OpExecutionMode", "OpCapability", "OpMemoryModel"}:
        return "declaration"
    return "other"


def parse_disassembly(disassembly: str, module_name: str) -> dict[str, Any]:
    if not isinstance(disassembly, str) or not disassembly.strip():
        raise ProfileError(f"{module_name}: empty SPIR-V disassembly")

    opcodes: Counter[str] = Counter()
    categories: Counter[str] = Counter()
    entry_points: list[dict[str, Any]] = []
    local_sizes: dict[str, list[int]] = {}
    bindings: dict[str, int] = {}
    descriptor_sets: dict[str, int] = {}
    storage_classes: Counter[str] = Counter()
    block_count = 0
    loop_count = 0
    selection_count = 0

    for line in disassembly.splitlines():
        m = INSTRUCTION.match(line)
        if m:
            opcode, operands = m.group(1), m.group(2)
            opcodes[opcode] += 1
            categories[_category(opcode)] += 1
            if opcode == "OpLabel":
                block_count += 1
            elif opcode == "OpLoopMerge":
                loop_count += 1
            elif opcode == "OpSelectionMerge":
                selection_count += 1

            if opcode == "OpEntryPoint":
                e = ENTRY.search(line)
                if e:
                    entry_points.append({
                        "execution_model": e.group(1),
                        "function_id": e.group(2),
                        "name": e.group(3),
                    })
            elif opcode == "OpExecutionMode":
                e = LOCAL_SIZE.search(line)
                if e:
                    local_sizes[e.group(1)] = [int(e.group(2)), int(e.group(3)), int(e.group(4))]
            elif opcode == "OpDecorate":
                b = BINDING.search(line)
                if b:
                    bindings[b.group(1)] = int(b.group(2))
                d = DESCRIPTOR_SET.search(line)
                if d:
                    descriptor_sets[d.group(1)] = int(d.group(2))
            elif opcode == "OpVariable":
                s = STORAGE_CLASS.search(line)
                if s:
                    storage_classes[s.group(1)] += 1

    total = sum(opcodes.values())
    if total == 0:
        raise ProfileError(f"{module_name}: no SPIR-V instructions recognized")

    sizes = []
    for entry in entry_points:
        dimensions = local_sizes.get(entry["function_id"])
        if dimensions:
            entry["local_size"] = dimensions
            entry["workgroup_invocations"] = dimensions[0] * dimensions[1] * dimensions[2]
            sizes.append(entry["workgroup_invocations"])

    arithmetic = categories["float_alu"] + categories["integer_alu"]
    memory = categories["memory"] + categories["texture"]
    control = categories["control"]
    flags: list[str] = []
    if arithmetic / total >= 0.25:
        flags.append("arithmetic_mix_candidate")
    if memory / total >= 0.15:
        flags.append("memory_traffic_candidate")
    if opcodes["OpBranchConditional"] + opcodes["OpSwitch"] > 0:
        flags.append("control_flow_candidate")
    if categories["barrier"]:
        flags.append("workgroup_synchronization_candidate")
    if categories["subgroup"]:
        flags.append("subgroup_primitive_candidate")
    if loop_count:
        flags.append("loop_transform_candidate")
    if storage_classes["Workgroup"]:
        flags.append("shared_memory_candidate")

    return {
        "module": module_name,
        "entry_points": entry_points,
        "instruction_count": total,
        "basic_block_count": block_count,
        "loop_merge_count": loop_count,
        "selection_merge_count": selection_count,
        "categories": dict(sorted(categories.items())),
        "opcode_histogram": dict(sorted(opcodes.items())),
        "descriptor_binding_indices": sorted(bindings.values()),
        "descriptor_sets": sorted(set(descriptor_sets.values())),
        "storage_classes": dict(sorted(storage_classes.items())),
        "workgroup_invocations": sorted(set(sizes)),
        "investigation_flags": flags,
        "interpretation": (
            "Static SPIR-V structure only. These flags are experiment candidates, "
            "not measured Adreno 840 bottlenecks, register counts, or GPU timings."
        ),
    }


def disassemble(path: Path, spirv_dis: str) -> str:
    proc = subprocess.run(
        [spirv_dis, str(path)],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        check=False,
    )
    if proc.returncode:
        raise ProfileError(
            f"{path.name}: spirv-dis failed ({proc.returncode}): {proc.stderr.strip()}"
        )
    return proc.stdout


def profile_directory(input_dir: Path, spirv_dis: str) -> dict[str, Any]:
    modules = sorted(input_dir.rglob("*.spv"))
    if not modules:
        raise ProfileError(f"no .spv modules found in {input_dir}")
    reports = [parse_disassembly(disassemble(path, spirv_dis), path.name) for path in modules]
    return {
        "schema": SCHEMA,
        "target": {
            "intended_gpu": "Adreno 840",
            "chip_id": "0xffff44050A31",
            "identity_status": "intended target only; not hardware-verified by static analysis",
        },
        "measurement_status": "static_spirv_analysis_only",
        "module_count": len(reports),
        "modules": reports,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input-dir", required=True, type=Path)
    parser.add_argument("--spirv-dis", default="spirv-dis")
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args(argv)
    try:
        report = profile_directory(args.input_dir, args.spirv_dis)
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(json.dumps(report, indent=2, sort_keys=True) + "\n", encoding="utf-8")
        print(f"[A840-FORGE][SPIRV] profiled {report['module_count']} modules -> {args.output}")
        return 0
    except (OSError, ProfileError) as exc:
        print(f"[A840-FORGE][SPIRV][ERROR] {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
