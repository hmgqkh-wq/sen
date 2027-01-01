
#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
LIB="${1:?Usage: package-peanuts-android.sh <libvulkan_rift.so> <output-directory>}"
OUT="${2:?Usage: package-peanuts-android.sh <libvulkan_rift.so> <output-directory>}"
test -s "${LIB}"
test -s "${OUT}/libc++_shared.so"
test -d "${OUT}"
command -v zip >/dev/null
command -v unzip >/dev/null
WORK="$(mktemp -d)"
trap 'rm -rf "${WORK}"' EXIT
cp "${LIB}" "${WORK}/libvulkan_rift.so"
cp "${OUT}/libc++_shared.so" "${WORK}/libc++_shared.so"
cp "${ROOT}/packaging/peanuts/meta.json" "${WORK}/meta.json"
python3 - "${WORK}/meta.json" "${WORK}/libvulkan_rift.so" <<'PY'
import json
import pathlib
import sys
meta_path = pathlib.Path(sys.argv[1])
library_path = pathlib.Path(sys.argv[2])
data = json.loads(meta_path.read_text(encoding="utf-8"))
assert data.get("schemaVersion") == 1
assert data.get("libraryName") == library_path.name
assert library_path.is_file() and library_path.stat().st_size > 0
assert data.get("minApi", 0) >= 28
PY
PACKAGE="${OUT}/RIFT-A840-Peanuts-Android-ARM64-v0.1.0.zip"
rm -f "${PACKAGE}"
(cd "${WORK}" && zip -q -X "${PACKAGE}" meta.json libvulkan_rift.so libc++_shared.so)
unzip -t "${PACKAGE}" >/dev/null
unzip -Z1 "${PACKAGE}" | sort | diff -u <(printf 'libc++_shared.so\nlibvulkan_rift.so\nmeta.json\n') -
printf '%s\n' "${PACKAGE}"
sha256sum "${PACKAGE}"
