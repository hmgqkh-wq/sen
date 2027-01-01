#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
: "${ANDROID_NDK_HOME:?Set ANDROID_NDK_HOME to an installed Android NDK}"

cmake -S "${ROOT}" -B "${ROOT}/build-android" -G Ninja -DCMAKE_TOOLCHAIN_FILE="${ANDROID_NDK_HOME}/build/cmake/android.toolchain.cmake" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-28 -DANDROID_STL=c++_shared -DRIFT_BUILD_TESTS=OFF -DRIFT_BUILD_TOOLS=OFF -DRIFT_BUILD_ANDROID_ICD=ON -DCMAKE_BUILD_TYPE=Release
cmake --build "${ROOT}/build-android" --target rift_spirv rift_android_icd

DIST="${ROOT}/build-android/dist"
mkdir -p "${DIST}/include"
test -s "${ROOT}/build-android/libvulkan_rift.so"
cp "${ROOT}/build-android/libvulkan_rift.so" "${DIST}/"
CXX_SHARED_LIB="$(find "${ANDROID_NDK_HOME}/toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/lib/aarch64-linux-android" -type f -name libc++_shared.so -print -quit)"
test -s "${CXX_SHARED_LIB}"
cp "${CXX_SHARED_LIB}" "${DIST}/libc++_shared.so"
for archive in librift_core.a librift_spirv.a; do
  test -s "${ROOT}/build-android/${archive}"
  cp "${ROOT}/build-android/${archive}" "${DIST}/"
done

SPIRV_TOOLS_ARCHIVE="$(find "${ROOT}/build-android" -type f -name 'libSPIRV-Tools.a' -print -quit)"
test -n "${SPIRV_TOOLS_ARCHIVE}"
test -s "${SPIRV_TOOLS_ARCHIVE}"
cp "${SPIRV_TOOLS_ARCHIVE}" "${DIST}/"

cp -R "${ROOT}/include/rift" "${DIST}/include/"
bash "${ROOT}/scripts/package-peanuts-android.sh" "${DIST}/libvulkan_rift.so" "${DIST}"
cat > "${DIST}/RIFT-ANDROID-LINK.txt" <<'EOF'
Target: arm64-v8a
Link order: librift_spirv.a librift_core.a libSPIRV-Tools.a
Language runtime: Android NDK libc++_shared
CMake imported target: RIFT::Spirv (transitively links RIFT::Core and SPIRV-Tools-static)
SPIR-V validation environment: Vulkan 1.4
SPIRV-Tools and SPIRV-Headers revisions are pinned in the root CMakeLists.txt.
EOF
