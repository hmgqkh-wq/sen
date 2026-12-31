#!/usr/bin/env python3
"""Package a validated A840v2 Turnip build with ELF/ZIP/hash checks."""
from __future__ import annotations

import argparse
import hashlib
import json
import re
import shutil
import subprocess
import sys
import zipfile
from datetime import datetime, timezone
from pathlib import Path


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def run(command: list[str]) -> str:
    proc = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if proc.returncode:
        raise RuntimeError(f"command failed ({proc.returncode}): {' '.join(command)}\n{proc.stdout}")
    return proc.stdout


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--mesa-dir", required=True, type=Path)
    parser.add_argument("--unstripped", required=True, type=Path)
    parser.add_argument("--ndk-readelf", required=True, type=Path)
    parser.add_argument("--ndk-strip", required=True, type=Path)
    parser.add_argument("--output-dir", required=True, type=Path)
    parser.add_argument("--variant", required=True)
    parser.add_argument("--build-number", required=True)
    parser.add_argument("--mesa-commit", required=True)
    parser.add_argument("--source-sha256", required=True)
    parser.add_argument("--patch-sha256", required=True)
    parser.add_argument("--cache-fingerprint", required=True)
    parser.add_argument("--build-profile", required=True)
    parser.add_argument("--experiment-profile", required=True, choices=("baseline", "compute", "graphics", "full"))
    parser.add_argument("--zstd-version", required=True)
    parser.add_argument("--ndk-version", required=True)
    parser.add_argument("--ndk-sha1", required=True)
    parser.add_argument("--android-api", required=True)
    parser.add_argument("--platform-sdk", required=True)
    args = parser.parse_args()

    expected_source_sha = "fd128d8bd7de88aca83ef914c581004f27774eba5a37cce20333f18204ca71d8"
    expected_ndk_sha1 = "87e2bb7e9be5d6a1c6cdf5ec40dd4e0c6d07c30b"
    if args.source_sha256 != expected_source_sha:
        raise SystemExit("source archive SHA-256 does not match the pinned project input")
    if args.ndk_sha1 != expected_ndk_sha1 or args.ndk_version != "29.0.14206865":
        raise SystemExit("NDK identity does not match the pinned r29 build")
    if args.mesa_commit != "6bdce2d3e53f35b3bed209688bffe83c0757b272":
        raise SystemExit("Mesa commit does not match the pinned project input")
    if args.android_api != "34" or args.platform_sdk != "36":
        raise SystemExit("expected native minimum API 34 and Mesa platform-sdk-version 36")
    if args.build_profile != "a840-universal-zstd1.6.0-shadercache-no-lto-no-cli-no-lz4-v4":
        raise SystemExit("unknown or unreviewed A840 build profile")
    if args.zstd_version != "1.6.0":
        raise SystemExit("expected the pinned Zstandard 1.6.0 dependency")
    if not re.fullmatch(r"[a-z0-9][a-z0-9-]*", args.variant):
        raise SystemExit("unsafe variant identifier")
    if not re.fullmatch(r"[A-Za-z0-9._-]+", args.build_number):
        raise SystemExit("unsafe build identifier")
    if not re.fullmatch(r"[0-9a-f]{64}", args.patch_sha256):
        raise SystemExit("invalid patch SHA-256")
    expected_fingerprint = hashlib.sha256(
        (
            f"{args.mesa_commit}:{args.patch_sha256}:{args.build_profile}:experiment={args.experiment_profile}:"
            f"zstd={args.zstd_version}:shader-cache=enabled:static-zstd=1:lto=disabled:programs=disabled:lz4=disabled"
        ).encode("ascii")
    ).hexdigest()[:10]
    if args.cache_fingerprint != expected_fingerprint:
        raise SystemExit("cache fingerprint does not match the complete source/patch/build profile")

    mesa = args.mesa_dir.resolve()
    zstd_wrap = mesa / "subprojects/zstd.wrap"
    if not zstd_wrap.is_file():
        raise SystemExit("Mesa's pinned Zstandard wrap is missing from source")
    wrap_values = {}
    for line in zstd_wrap.read_text().splitlines():
        if "=" in line:
            key, value = line.split("=", 1)
            if key.strip() in {"source_filename", "source_hash", "patch_hash"}:
                wrap_values[key.strip()] = value.strip()
    expected_wrap = {
        "source_filename": "zstd-1.6.0.tar.gz",
        "source_hash": "2ba599ae2a257976278e7e71e998433a387bfd18aa7b78678229fd5d84f5e9b8",
        "patch_hash": "bc4cf73f66cb22234dfcb5ed994f43aa77c12f1382f7584a93ef83893cad5200",
    }
    if wrap_values != expected_wrap:
        raise SystemExit(f"Mesa Zstandard wrap identity mismatch: {wrap_values}")
    unstripped = args.unstripped.resolve()
    out = args.output_dir.resolve()
    out.mkdir(parents=True, exist_ok=True)
    if not unstripped.is_file() or unstripped.stat().st_size < 1024 * 1024:
        raise SystemExit("unstripped Turnip library missing or unexpectedly small")

    header = (mesa / "include/vulkan/vulkan_core.h").read_text()
    tu_device = (mesa / "src/freedreno/vulkan/tu_device.cc").read_text()
    header_match = re.search(r"^#define\s+VK_HEADER_VERSION\s+(\d+)\s*$", header, re.M)
    api_match = re.search(
        r"^\s*#define\s+TU_API_VERSION\s+VK_MAKE_VERSION\(\s*(\d+)\s*,\s*(\d+)\s*,\s*VK_HEADER_VERSION\s*\)",
        tu_device, re.M,
    )
    if not header_match or not api_match:
        raise SystemExit("cannot derive Vulkan driver version from the pinned Mesa headers")
    vk_header = int(header_match.group(1))
    vk_major, vk_minor = int(api_match.group(1)), int(api_match.group(2))
    driver_version = f"Vulkan {vk_major}.{vk_minor}.{vk_header}"

    # Preserve the unstripped binary for crash-symbolication, but ship a separately stripped copy.
    symbols = out / "symbols"
    symbols.mkdir(exist_ok=True)
    symbols_unstripped = symbols / f"{args.variant}-unstripped.so"
    shutil.copy2(unstripped, symbols_unstripped)

    staged_driver = out / "libvulkan_freedreno.so"
    run([str(args.ndk_strip), "--strip-unneeded", "-o", str(staged_driver), str(unstripped)])
    if not staged_driver.is_file() or staged_driver.stat().st_size < 512 * 1024:
        raise SystemExit("stripped driver output is missing or unexpectedly small")

    elf = run([str(args.ndk_readelf), "--file-header", str(staged_driver)])
    if not re.search(r"Class:\s+ELF64", elf):
        raise SystemExit("stripped driver is not ELF64")
    if not re.search(r"Machine:\s+AArch64", elf):
        raise SystemExit("stripped driver is not AArch64")
    dynamic = run([str(args.ndk_readelf), "--dynamic", str(staged_driver)])
    if "Dynamic section" not in dynamic:
        raise SystemExit("stripped driver has no ELF dynamic section")
    if re.search(r"Shared library:\s+\[libzstd\.so(?:\.|\])", dynamic):
        raise SystemExit("driver has a runtime libzstd dependency; Zstandard must be statically linked")

    meta = {
        "schemaVersion": 1,
        "name": f"Mesa Turnip A840v2 - {args.variant}",
        "description": (
            f"Experimental Adreno 840 build from Mesa {args.mesa_commit[:12]} "
            f"({args.variant}); LTO disabled; Zstandard {args.zstd_version} static shader-cache compression. "
            "Not device-certified; benchmark and crash validation are required."
        ),
        "author": "A840v2 experimental build",
        "packageVersion": str(args.build_number),
        "vendor": "Mesa",
        "driverVersion": driver_version,
        "minApi": int(args.android_api),
        "libraryName": "libvulkan_freedreno.so",
    }
    meta_path = out / "meta.json"
    meta_path.write_text(json.dumps(meta, indent=2, ensure_ascii=False) + "\n")

    package_name = (
        f"Mesa_Turnip_A840v2_{args.variant}_Mesa{args.mesa_commit[:7]}_"
        f"Build{args.build_number}.zip"
    )
    package_path = out / package_name
    with zipfile.ZipFile(package_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
        archive.write(staged_driver, "libvulkan_freedreno.so")
        archive.write(meta_path, "meta.json")

    with zipfile.ZipFile(package_path, "r") as archive:
        corrupt = archive.testzip()
        names = sorted(archive.namelist())
    if corrupt:
        raise SystemExit(f"driver ZIP integrity check failed at {corrupt}")
    if names != ["libvulkan_freedreno.so", "meta.json"]:
        raise SystemExit(f"unexpected driver ZIP contents: {names}")

    driver_hash = sha256(staged_driver)
    package_hash = sha256(package_path)
    manifest = {
        "project": "Turnip A840v2",
        "variant": args.variant,
        "build_number": str(args.build_number),
        "built_at_utc": datetime.now(timezone.utc).isoformat(),
        "mesa_commit": args.mesa_commit,
        "mesa_source_archive_sha256": args.source_sha256,
        "patch_sha256": args.patch_sha256,
        "mesa_cache_fingerprint": args.cache_fingerprint,
        "build_profile": args.build_profile,
        "experiment_profile": args.experiment_profile,
        "shader_cache_enabled": True,
        "lto_enabled": False,
        "lto_mode": "disabled",
        "shader_cache_compression": "zstd",
        "zstd_version": args.zstd_version,
        "zstd_wrap_source_sha256": "2ba599ae2a257976278e7e71e998433a387bfd18aa7b78678229fd5d84f5e9b8",
        "zstd_wrap_patch_sha256": "bc4cf73f66cb22234dfcb5ed994f43aa77c12f1382f7584a93ef83893cad5200",
        "zstd_linkage": "static-aarch64-subproject",
        "android_ndk_version": args.ndk_version,
        "android_ndk_sha1": args.ndk_sha1,
        "android_min_api_level": int(args.android_api),
        "mesa_platform_sdk_version": int(args.platform_sdk),
        "vulkan_driver_version": driver_version,
        "elf_class": "ELF64",
        "elf_machine": "AArch64",
        "driver_sha256": driver_hash,
        "driver_zip": package_name,
        "driver_zip_sha256": package_hash,
        "driver_zip_bytes": package_path.stat().st_size,
        "device_tested": False,
        "device_validation_note": (
            "CI checks cover source reconstruction, exact patch application, compile/package "
            "and ELF/ZIP integrity. Ori/Peanuts Native/GameHub on-device tests are not performed by CI."
        ),
    }
    manifest_path = out / f"{package_name}.manifest.json"
    manifest_path.write_text(json.dumps(manifest, indent=2, ensure_ascii=False) + "\n")
    (symbols / "build-manifest.json").write_text(json.dumps(manifest, indent=2, ensure_ascii=False) + "\n")

    print(f"[A840v2] Driver ZIP: {package_path}")
    print(f"[A840v2] Driver SHA-256: {driver_hash}")
    print(f"[A840v2] Package SHA-256: {package_hash}")
    print(f"[A840v2] Vulkan version: {driver_version}")
    print("[A840v2] Device validation: NOT PERFORMED")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"[A840v2][PACKAGE ERROR] {exc}", file=sys.stderr)
        raise SystemExit(1)
