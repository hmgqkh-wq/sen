#!/usr/bin/env bash
# Strict, isolated build path for Adreno 840.
# Legacy non-A840 builds use build_turnip_legacy.sh.

set -Eeuo pipefail
IFS=$'\n\t'

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"

WORK_ROOT="${WORK_ROOT:-$ROOT/turnip_workdir}"
MESA_SOURCE_DIR="${MESA_SOURCE_DIR:-$WORK_ROOT/mesa}"
ANDROID_NDK_ROOT="${ANDROID_NDK_ROOT:-$WORK_ROOT/android-ndk-r29}"
OUT_DIR="${A840_OUTPUT_DIR:-$WORK_ROOT/out}"
A840_EXPERIMENT_PROFILE="${A840_EXPERIMENT_PROFILE:-full}"
case "$A840_EXPERIMENT_PROFILE" in
    baseline|compute|graphics|full) ;;
    *) echo "[A840v2][FATAL] unknown experiment profile: $A840_EXPERIMENT_PROFILE" >&2; exit 2 ;;
esac
export A840_EXPERIMENT_PROFILE
BUILD_DIR="${A840_BUILD_DIR:-$WORK_ROOT/build-a840v2-${A840_VARIANT:-unset}-${A840_EXPERIMENT_PROFILE}}"
STAGE_DIR="$WORK_ROOT/stage-a840v2-${A840_VARIANT:-unset}-${A840_EXPERIMENT_PROFILE}"

: "${A840_VARIANT:?A840_VARIANT must name a variant from patches/a840/rebased/manifest.json}"
: "${BUILD_VERSION:?BUILD_VERSION is required}"
: "${MESA_COMMIT:?MESA_COMMIT is required}"

[[ "$A840_VARIANT" =~ ^[a-z0-9][a-z0-9-]*$ ]] || {
    echo "[A840v2][FATAL] unsafe variant name" >&2
    exit 2
}

[[ "$BUILD_VERSION" =~ ^[A-Za-z0-9._-]+$ ]] || {
    echo "[A840v2][FATAL] unsafe build number" >&2
    exit 2
}

ANDROID_API="${ANDROID_API:-34}"
ANDROID_PLATFORM_SDK="${ANDROID_PLATFORM_SDK:-36}"
BUILD_JOBS="${BUILD_JOBS:-$(nproc)}"

NDK_PREBUILT="$ANDROID_NDK_ROOT/toolchains/llvm/prebuilt/linux-x86_64"
NDK_BIN="$NDK_PREBUILT/bin"
NDK_SYSROOT="$NDK_PREBUILT/sysroot"
TARGET_ZLIB_LIB_DIR="$NDK_SYSROOT/usr/lib/aarch64-linux-android/$ANDROID_API"
TARGET_ZLIB_SO="$TARGET_ZLIB_LIB_DIR/libz.so"
TARGET_ZLIB_PC_DIR="$WORK_ROOT/ndk-pkgconfig-aarch64"
BUILD_PROFILE="a840-universal-zstd1.6.0-shadercache-no-lto-no-cli-no-lz4-v4"
ZSTD_VERSION="1.6.0"
ZSTD_SOURCE_SHA256="2ba599ae2a257976278e7e71e998433a387bfd18aa7b78678229fd5d84f5e9b8"
ZSTD_PATCH_SHA256="bc4cf73f66cb22234dfcb5ed994f43aa77c12f1382f7584a93ef83893cad5200"

fail() {
    echo "[A840v2][FATAL] $*" >&2
    exit 1
}

trap 'rc=$?; echo "[A840v2][ERROR] command failed at line ${LINENO} (exit ${rc})" >&2; exit "$rc"' ERR

[[ "$MESA_COMMIT" == "$(tr -d '[:space:]' < "$ROOT/MESA_SOURCE_COMMIT.txt")" ]] \
    || fail "MESA_COMMIT does not match MESA_SOURCE_COMMIT.txt"

[[ -d "$MESA_SOURCE_DIR/src/freedreno/vulkan" ]] \
    || fail "Mesa source is not extracted at $MESA_SOURCE_DIR"

ZSTD_WRAP="$MESA_SOURCE_DIR/subprojects/zstd.wrap"
[[ -s "$ZSTD_WRAP" ]] || fail "Mesa's pinned zstd.wrap is missing"
grep -Fqx "source_filename = zstd-$ZSTD_VERSION.tar.gz" "$ZSTD_WRAP" \
    || fail "Mesa zstd wrap source filename/version mismatch"
grep -Fqx "source_hash = $ZSTD_SOURCE_SHA256" "$ZSTD_WRAP" \
    || fail "Mesa zstd source hash differs from the pinned Zstandard release"
grep -Fqx "patch_hash = $ZSTD_PATCH_SHA256" "$ZSTD_WRAP" \
    || fail "Mesa zstd WrapDB patch hash differs from the pinned value"

[[ -x "$NDK_BIN/clang" && -x "$NDK_BIN/clang++" ]] \
    || fail "NDK r29 clang/clang++ not found under $ANDROID_NDK_ROOT"

[[ -f "$ANDROID_NDK_ROOT/source.properties" ]] \
    || fail "NDK source.properties is missing"

grep -q '^Pkg.Revision = 29[.]0[.]14206865$' \
    "$ANDROID_NDK_ROOT/source.properties" \
    || fail "NDK version mismatch; expected 29.0.14206865"

[[ -x "$NDK_BIN/llvm-ar" && \
   -x "$NDK_BIN/llvm-strip" && \
   -x "$NDK_BIN/llvm-readelf" && \
   -x "$NDK_BIN/ld.lld" ]] \
    || fail "NDK r29 LLVM tools are incomplete"

[[ -f "$NDK_SYSROOT/usr/include/zlib.h" ]] \
    || fail "NDK sysroot zlib.h is missing"

[[ -s "$TARGET_ZLIB_SO" ]] \
    || fail "NDK AArch64 API-$ANDROID_API libz.so is missing: $TARGET_ZLIB_SO"

TARGET_ZLIB_ELF_HEADER="$("$NDK_BIN/llvm-readelf" --file-header "$TARGET_ZLIB_SO")"
grep -q 'Class:.*ELF64' <<< "$TARGET_ZLIB_ELF_HEADER" \
    || fail "NDK libz.so is not ELF64"
grep -q 'Machine:.*AArch64' <<< "$TARGET_ZLIB_ELF_HEADER" \
    || fail "NDK libz.so is not AArch64"

[[ "$BUILD_JOBS" =~ ^[1-9][0-9]*$ ]] \
    || fail "BUILD_JOBS must be a positive integer"

(( BUILD_JOBS <= 16 )) \
    || fail "BUILD_JOBS over 16 is rejected to avoid accidental host overcommit"

[[ "$ANDROID_API" == "34" ]] \
    || fail "This pinned build uses Android native minimum API 34"

[[ "$ANDROID_PLATFORM_SDK" == "36" ]] \
    || fail "This pinned Mesa snapshot expects platform-sdk-version 36"

command -v meson >/dev/null 2>&1 || fail "meson is not installed"
command -v ninja >/dev/null 2>&1 || fail "ninja is not installed"
command -v patch >/dev/null 2>&1 || fail "GNU patch is not installed"
command -v python3 >/dev/null 2>&1 || fail "python3 is not installed"

mkdir -p "$OUT_DIR" "$WORK_ROOT"

rm -f "$OUT_DIR"/Mesa_Turnip_A840v2_"$A840_VARIANT"_Mesa*_Build"$BUILD_VERSION".zip
rm -f "$OUT_DIR"/Mesa_Turnip_A840v2_"$A840_VARIANT"_Mesa*_Build"$BUILD_VERSION".zip.manifest.json

rm -rf "$BUILD_DIR" "$STAGE_DIR"

mkdir -p "$BUILD_DIR" "$STAGE_DIR"

# Preserve one source tree per GitHub runner.
# The source archive must already be reconstructed and SHA-256 verified.

export A840V2_SAFE_PIPELINE=1
export A840_VARIANT

bash "$ROOT/patches/common/apply_common.sh" "$MESA_SOURCE_DIR"

# Run Mesa's native NIR semantic regression suite against the exact patched source.
# This is a host-side correctness gate, not an Adreno performance simulation.
if [[ "$A840_VARIANT" == "gen8-universal-plus" ]]; then
    HOST_NIR_TEST_BUILD_DIR="$WORK_ROOT/build-host-nir-tests"
    rm -rf "$HOST_NIR_TEST_BUILD_DIR"
    meson setup "$HOST_NIR_TEST_BUILD_DIR" "$MESA_SOURCE_DIR" \
        --wrap-mode=nofallback \
        --buildtype=debugoptimized \
        -Dbuild-tests=true \
        -Dgallium-drivers=softpipe \
        -Dvulkan-drivers= \
        -Dopengl=true \
        -Dplatforms= \
        -Dgles1=false \
        -Dgles2=false \
        -Dglx=disabled \
        -Degl=disabled \
        -Dgbm=disabled \
        -Dllvm=disabled \
        -Dzstd=disabled \
        -Dzlib=enabled
    meson test -C "$HOST_NIR_TEST_BUILD_DIR" nir_tests --print-errorlogs
fi

PATCH_SHA="$(python3 - "$ROOT" "$A840_VARIANT" "$A840_EXPERIMENT_PROFILE" <<'PY'
import hashlib
import json
import pathlib
import sys

root = pathlib.Path(sys.argv[1])
variant = sys.argv[2]
experiment_profile = sys.argv[3]
manifest = json.loads((root / "patches/a840/rebased/manifest.json").read_text())
entry = manifest["variants"][variant]
base_patch = root / entry["patch"]
base_bytes = base_patch.read_bytes()
if hashlib.sha256(base_bytes).hexdigest() != entry["sha256"]:
    raise SystemExit("manifest patch hash mismatch")

# Include every A840 source transformer and add-on patch in the cache/build
# identity. This prevents shader-cache reuse across different driver logic.
parts = [base_patch]
if variant == "gen8-universal-plus":
    relative = [
        "patches/a840/rebased/nir-if-store-forward.patch",
        "patches/a840/rebased/ir3-if-store-forward.patch",
        "patches/a840/rebased/a840-ubo-coalesce-64.patch",
        "patches/common/apply_common.sh",
        "performance/a840-forge/fix_concurrent_binning.py",
        "performance/a840-forge/apply_a840_workload_genome.py",
        "performance/a840-forge/apply_a840_telemetry.py",
        "performance/a840-forge/apply_a840_sage_policy.py",
        "performance/a840-forge/apply_a840_compute_store_forward.py",
        "performance/a840-forge/apply_a840_uniform_ssbo_ldib.py",
        "tests/test_a840_uniform_ssbo_ldib.py",
        "performance/a840-forge/apply_a840_loop_strength_reduce.py",
        "performance/a840-forge/nir_opt_loop_strength_reduce.c",
        "tests/test_a840_loop_strength_reduce.py",
        "performance/a840-forge/nir_loop_strength_reduce_tests.cpp",
        "performance/a840-forge/apply_a840_aggressive_unroll.py",
        "tests/test_a840_aggressive_unroll.py",
        "performance/a840-forge/apply_a840_shared_compute_order.py",
        "tests/test_a840_shared_compute_order.py",
        "performance/a840-forge/apply_a840_compute_candidates.py",
        "tests/test_a840_compute_candidates.py",
        "performance/a840-forge/apply_a840_sfu_branch.py",
        "tests/test_a840_sfu_branch.py",
        "performance/a840-forge/nir_opt_if_store_forward.c",
        "performance/a840-forge/nir_opt_if_store_forward_tests.cpp",
        "performance/a840-forge/apply_a840_graphics_state.py",
        "performance/a840-forge/apply_ubo_candidate.py",
        "performance/a840-forge/optimize_a840_gmem_alloc.py",
        "performance/a840-forge/optimize_a840_gmem_lifetime.py",
        "performance/a840-forge/apply_a840_gmem_packing.py",
        "a840/apply_variant.py",
        "patches/a840/apply_variant.py",
        "patches/a840/rebased/manifest.json",
    ]
    parts.extend(root / path for path in relative)

digest = hashlib.sha256()
digest.update(b"experiment-profile\\0")
digest.update(experiment_profile.encode("utf-8"))
digest.update(b"\\0")
for path in sorted(parts, key=lambda item: item.relative_to(root).as_posix()):
    if not path.is_file():
        raise SystemExit(f"missing A840 patch-bundle input: {path}")
    digest.update(path.relative_to(root).as_posix().encode("utf-8"))
    digest.update(b"\\0")
    digest.update(path.read_bytes())
    digest.update(b"\\0")
print(digest.hexdigest())
PY
)"

# Make Mesa build/cache identity specific to the source, patch set, and runtime build profile.

CACHE_FINGERPRINT="$(
    printf '%s:%s:%s:experiment=%s:zstd=%s:shader-cache=enabled:static-zstd=1:lto=disabled:programs=disabled:lz4=disabled' \
        "$MESA_COMMIT" "$PATCH_SHA" "$BUILD_PROFILE" "$A840_EXPERIMENT_PROFILE" "$ZSTD_VERSION" |
    sha256sum |
    cut -c1-10
)"

export MESA_GIT_SHA1_OVERRIDE="$CACHE_FINGERPRINT"

# Provide a target-specific zlib.pc. The Ubuntu runner's zlib.pc points at
# /usr/lib/x86_64-linux-gnu/libz.so and must never be used for this Android build.
mkdir -p "$TARGET_ZLIB_PC_DIR"
ZLIB_VERSION="$(awk -F'"' '/^[[:space:]]*#define[[:space:]]+ZLIB_VERSION[[:space:]]+"/ { print $2; exit }' \
    "$NDK_SYSROOT/usr/include/zlib.h")"
[[ -n "$ZLIB_VERSION" ]] || fail "Could not read ZLIB_VERSION from the NDK zlib.h"

cat > "$TARGET_ZLIB_PC_DIR/zlib.pc" <<EOF_ZLIB_PC
prefix=$NDK_SYSROOT
exec_prefix=\${prefix}
includedir=\${prefix}/usr/include
libdir=$TARGET_ZLIB_LIB_DIR

Name: zlib
Description: Android NDK AArch64 zlib (API $ANDROID_API)
Version: $ZLIB_VERSION
Libs: \${libdir}/libz.so
Cflags: -I\${includedir}
EOF_ZLIB_PC

TARGET_ZLIB_PKG_PROBE="$(PKG_CONFIG_PATH="$TARGET_ZLIB_PC_DIR" /usr/bin/pkg-config --cflags --libs zlib)"
echo "[A840v2] Target zlib pkg-config: $TARGET_ZLIB_PKG_PROBE"
grep -Fq "$TARGET_ZLIB_SO" <<< "$TARGET_ZLIB_PKG_PROBE" \
    || fail "pkg-config did not select the NDK AArch64 libz.so"
if grep -q '/usr/lib/x86_64-linux-gnu' <<< "$TARGET_ZLIB_PKG_PROBE"; then
    fail "Host x86_64 zlib leaked into the Android pkg-config probe"
fi

# Android AArch64 cross compilation file.

cat > "$WORK_ROOT/android-aarch64-a840.txt" <<EOF_CROSS
[binaries]
c = ['$NDK_BIN/clang', '--target=aarch64-linux-android$ANDROID_API', '--sysroot=$NDK_SYSROOT']
cpp = ['$NDK_BIN/clang++', '--target=aarch64-linux-android$ANDROID_API', '--sysroot=$NDK_SYSROOT', '-fno-exceptions', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables', '--start-no-unused-arguments', '-static-libstdc++', '--end-no-unused-arguments']
ar = '$NDK_BIN/llvm-ar'
strip = '$NDK_BIN/llvm-strip'
c_ld = '$NDK_BIN/ld.lld'
cpp_ld = '$NDK_BIN/ld.lld'
pkg-config = ['/usr/bin/pkg-config']

[built-in options]
pkg_config_path = ['$TARGET_ZLIB_PC_DIR']

[host_machine]
system = 'android'
cpu_family = 'aarch64'
cpu = 'armv8'
endian = 'little'

[properties]
needs_exe_wrapper = true
EOF_CROSS

echo "[A840v2] Variant: $A840_VARIANT"
echo "[A840v2] Experiment profile: $A840_EXPERIMENT_PROFILE"
echo "[A840v2] Mesa source commit: $MESA_COMMIT"
echo "[A840v2] Patch SHA-256: $PATCH_SHA"
echo "[A840v2] Cache fingerprint: $CACHE_FINGERPRINT"
echo "[A840v2] Android API: $ANDROID_API"
echo "[A840v2] Build jobs: $BUILD_JOBS"
echo "[A840v2] Build profile: $BUILD_PROFILE"
echo "[A840v2] ZSTD: enabled; pinned Mesa wrap; version $ZSTD_VERSION; static AArch64 subproject"
echo "[A840v2] Shader cache: explicitly enabled"
echo "[A840v2] Link-time optimization: explicitly disabled (pinned Mesa rejects LTO)"
echo "[A840v2] SPIRV-Tools: disabled (debug dumping only; not required by Turnip runtime)"
echo "[A840v2] ZLIB: NDK AArch64 API-$ANDROID_API ($ZLIB_VERSION), retained as fallback/other utility dependency"
echo "[A840v2] ZLIB library: $TARGET_ZLIB_SO"
echo "[A840v2] ZLIB pkg-config: $TARGET_ZLIB_PC_DIR/zlib.pc"

# Configure Mesa.
# Build Zstandard from Mesa's own hash-pinned wrap as an Android/AArch64 static
# subproject. --force-fallback-for prevents the runner's x86_64 libzstd from
# leaking into this cross-build. Mesa's compression implementation prefers
# ZSTD when HAVE_ZSTD is defined; the shader cache is explicitly enabled.
# ZLIB remains available through the verified NDK target stub for other users.

PKG_CONFIG_PATH="$TARGET_ZLIB_PC_DIR" meson setup "$BUILD_DIR" "$MESA_SOURCE_DIR" \
    --force-fallback-for=libzstd \
    --cross-file "$WORK_ROOT/android-aarch64-a840.txt" \
    --prefix "$STAGE_DIR" \
    --libdir lib \
    --buildtype release \
    -Dstrip=false \
    -Db_lto=false \
    -Dplatforms=android \
    -Dplatform-sdk-version="$ANDROID_PLATFORM_SDK" \
    -Dandroid-stub=true \
    -Dandroid-libbacktrace=disabled \
    -Dgallium-drivers= \
    -Dvulkan-drivers=freedreno \
    -Dvulkan-beta=true \
    -Dfreedreno-kmds=kgsl \
    -Degl=disabled \
    -Dvideo-codecs= \
    -Dshader-cache=enabled \
    -Dshader-cache-default=true \
    -Dzstd=enabled \
    -Dzstd:default_library=static \
    -Dzstd:bin_programs=false \
    -Dzstd:lz4=disabled \
    -Dspirv-tools=disabled \
    -Dzlib=enabled

# Verify the generated configuration before compiling anything.

if ! grep -q -- '-DHAVE_ZSTD' "$BUILD_DIR/build.ninja"; then
    fail "ZSTD is not enabled; refusing to build with the ZLIB-only cache path"
fi

if ! grep -Fq 'zstd-1.6.0' "$BUILD_DIR/build.ninja"; then
    fail "Meson did not select the pinned zstd-1.6.0 subproject"
fi

# Mesa only needs libzstd, not the upstream zstd command-line tools. Building
# those tools in an Android cross-build can accidentally enable optional host
# integrations (such as LZ4) whose headers are not part of the Android sysroot.
if grep -Fq 'zstd-1.6.0/build/meson/programs/' "$BUILD_DIR/build.ninja"; then
    fail "Zstandard CLI programs were enabled; only the static library is required"
fi
if grep -Eq -- '-DZSTD_LZ4(COMPRESS|DECOMPRESS)' "$BUILD_DIR/build.ninja"; then
    fail "Zstandard LZ4 integration is enabled despite the pinned Android-safe profile"
fi

if ! grep -q -- '-DENABLE_SHADER_CACHE' "$BUILD_DIR/build.ninja"; then
    fail "Mesa on-disk shader cache is not enabled"
fi

if grep -q -- '-flto' "$BUILD_DIR/build.ninja"; then
    fail "LTO flags were found in the generated Android build rules despite -Db_lto=false"
fi

if grep -q -- '-DHAVE_SPIRV_TOOLS' "$BUILD_DIR/build.ninja"; then
    fail "SPIRV-Tools is still enabled in the Android build configuration"
fi

if ! grep -q -- '-DHAVE_ZLIB' "$BUILD_DIR/build.ninja"; then
    fail "ZLIB is not enabled; refusing to build without compression"
fi

if ! grep -q -- '-DHAVE_COMPRESSION' "$BUILD_DIR/build.ninja"; then
    fail "Mesa compression support is missing"
fi

python3 - "$BUILD_DIR" "$TARGET_ZLIB_SO" <<'PY_ZLIB_CHECK'
import json
import subprocess
import sys

build_dir, expected_zlib = sys.argv[1:]
raw = subprocess.check_output(
    ["meson", "introspect", "--dependencies", build_dir], text=True
)
deps = json.loads(raw)
zlib_deps = [d for d in deps if str(d.get("name", "")).lower() == "zlib"]
if not zlib_deps:
    raise SystemExit("[A840v2][FATAL] Meson introspection did not report a zlib dependency")

args = []
for dep in zlib_deps:
    args.extend(dep.get("link_args") or [])
    args.extend(dep.get("compile_args") or [])
resolved = " ".join(str(arg) for arg in args)
if expected_zlib not in resolved:
    raise SystemExit(
        "[A840v2][FATAL] Mesa did not resolve zlib to the expected NDK library. "
        f"Expected {expected_zlib}; got: {resolved}"
    )
if "/usr/lib/x86_64-linux-gnu" in resolved:
    raise SystemExit("[A840v2][FATAL] Host x86_64 library leaked into Mesa zlib dependency")
print(f"[A840v2] Meson zlib dependency verified: {expected_zlib}")
PY_ZLIB_CHECK

echo "[A840v2] Feature configuration verified:"
echo "[A840v2] HAVE_ZSTD: present (pinned 1.6.0 AArch64 static subproject)"
echo "[A840v2] ENABLE_SHADER_CACHE: present"
echo "[A840v2] LTO: disabled and verified absent from Ninja build rules"
echo "[A840v2] HAVE_SPIRV_TOOLS: absent (not a runtime dependency)"
echo "[A840v2] HAVE_ZLIB: present (NDK AArch64 library verified)"
echo "[A840v2] HAVE_COMPRESSION: present"

# Compile and install.

ninja -C "$BUILD_DIR" -j "$BUILD_JOBS" install

# Confirm the forced fallback really produced an Android static archive.
ZSTD_ARCHIVE="$(find "$BUILD_DIR/subprojects" -type f -name 'libzstd.a' -print -quit)"
[[ -s "$ZSTD_ARCHIVE" ]] || fail "Android static libzstd.a was not produced by the pinned subproject"
ZSTD_ARCHIVE_ELF="$($NDK_BIN/llvm-readelf --file-header "$ZSTD_ARCHIVE")"
grep -q 'Machine:.*AArch64' <<< "$ZSTD_ARCHIVE_ELF" \
    || fail "Zstandard archive is not compiled for AArch64"

UNSTRIPPED="$STAGE_DIR/lib/libvulkan_freedreno.so"

[[ -s "$UNSTRIPPED" ]] \
    || fail "Mesa install completed without libvulkan_freedreno.so"

# Validate architecture and ELF output.

ELF_HEADER="$("$NDK_BIN/llvm-readelf" --file-header "$UNSTRIPPED")"

grep -q 'Class:.*ELF64' <<< "$ELF_HEADER" \
    || fail "Driver is not ELF64"

grep -q 'Machine:.*AArch64' <<< "$ELF_HEADER" \
    || fail "Driver is not AArch64"

# Package the driver and its verification manifest.

python3 "$ROOT/scripts/package_a840_driver.py" \
    --mesa-dir "$MESA_SOURCE_DIR" \
    --unstripped "$UNSTRIPPED" \
    --ndk-readelf "$NDK_BIN/llvm-readelf" \
    --ndk-strip "$NDK_BIN/llvm-strip" \
    --output-dir "$OUT_DIR" \
    --variant "$A840_VARIANT" \
    --build-number "$BUILD_VERSION-$A840_EXPERIMENT_PROFILE" \
    --mesa-commit "$MESA_COMMIT" \
    --source-sha256 "$(sha256sum "$ROOT/mesa-source.tar.gz" | awk '{print $1}')" \
    --patch-sha256 "$PATCH_SHA" \
    --cache-fingerprint "$CACHE_FINGERPRINT" \
    --build-profile "$BUILD_PROFILE" \
    --experiment-profile "$A840_EXPERIMENT_PROFILE" \
    --zstd-version "$ZSTD_VERSION" \
    --ndk-version "29.0.14206865" \
    --ndk-sha1 "$(awk '{print $1}' "$ROOT/NDK_R29_SHA1.txt")" \
    --android-api "$ANDROID_API" \
    --platform-sdk "$ANDROID_PLATFORM_SDK"

echo "[A840v2] Build and package validation completed."
echo "[A840v2] Artifacts in: $OUT_DIR"
