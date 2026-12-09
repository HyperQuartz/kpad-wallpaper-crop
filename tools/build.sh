#!/usr/bin/env bash
set -euo pipefail

export MSYS_NO_PATHCONV=1
ROOT="$(cd "$(dirname "$0")/.." && pwd)"

to_host_path() {
  if command -v cygpath >/dev/null 2>&1; then
    cygpath -w "$1"
  else
    echo "$1"
  fi
}

detect_ndk() {
  if [ -n "${ANDROID_NDK_HOME:-}" ] && [ -d "$ANDROID_NDK_HOME" ]; then
    echo "$ANDROID_NDK_HOME"
    return 0
  fi
  for base in "${ANDROID_HOME:-}/ndk" "${ANDROID_SDK_ROOT:-}/ndk" "/d/Harness/Android/Sdk/ndk" "$HOME/Android/Sdk/ndk"; do
    [ -d "$base" ] || continue
    local cand
    cand="$(ls -1d "$base"/* 2>/dev/null | sort -V | tail -n 1 || true)"
    if [ -n "$cand" ] && [ -d "$cand" ]; then
      echo "$cand"
      return 0
    fi
  done
  return 1
}

NDK="$(detect_ndk || true)"
[ -n "$NDK" ] || { echo "ANDROID_NDK_HOME not set and NDK not found" >&2; exit 1; }

NDKBIN=""
for tag in windows-x86_64 linux-x86_64 darwin-arm64 darwin-x86_64; do
  if [ -d "$NDK/toolchains/llvm/prebuilt/$tag/bin" ]; then
    NDKBIN="$NDK/toolchains/llvm/prebuilt/$tag/bin"
    break
  fi
done
[ -n "$NDKBIN" ] || { echo "LLVM prebuilt toolchain not found under $NDK" >&2; exit 1; }

if [ -x "$NDKBIN/clang++.exe" ]; then
  CXX="$NDKBIN/clang++.exe"
  STRIP="$NDKBIN/llvm-strip.exe"
else
  CXX="$NDKBIN/clang++"
  STRIP="$NDKBIN/llvm-strip"
fi

mkdir -p "$ROOT/build/zygisk" "$ROOT/dist"
cd "$ROOT"

"$CXX" \
  --target=aarch64-linux-android26 \
  -shared -fPIC -O2 -std=c++17 \
  -ffunction-sections -fdata-sections \
  -Wall -Wextra \
  -I"src" \
  "src/wallpaper_crop.cpp" \
  -o "build/zygisk/arm64-v8a.so" \
  -llog -static-libstdc++ \
  -Wl,--gc-sections -Wl,--no-undefined

"$STRIP" --strip-unneeded "build/zygisk/arm64-v8a.so"
echo "built: $ROOT/build/zygisk/arm64-v8a.so ($(stat -c %s "$ROOT/build/zygisk/arm64-v8a.so") bytes)"

PROP_VER="$(sed -n 's/^version=//p' "$ROOT/module/module.prop" | head -n 1 || echo "v2.0.0")"
OUT_ZIP="$ROOT/dist/kpad-wallpaper-crop-${PROP_VER}.zip"
rm -f "$OUT_ZIP"

PY_CMD="python"
command -v python >/dev/null 2>&1 || PY_CMD="python3"
ROOT_W="$(to_host_path "$ROOT")"
OUT_ZIP_W="$(to_host_path "$OUT_ZIP")"

"$PY_CMD" - "$ROOT_W" "$OUT_ZIP_W" <<'PY'
import os
import sys
import zipfile

root, out_zip = sys.argv[1], sys.argv[2]

def add_file(zf, src_path, arcname, mode=0o644):
    data = open(src_path, "rb").read()
    if arcname.endswith(".sh"):
        data = data.replace(b"\r\n", b"\n")
    zi = zipfile.ZipInfo(arcname)
    zi.external_attr = (mode & 0xFFFF) << 16
    zf.writestr(zi, data)

with zipfile.ZipFile(out_zip, "w", compression=zipfile.ZIP_DEFLATED) as zf:
    add_file(zf, os.path.join(root, "module", "module.prop"), "module.prop", 0o644)
    add_file(zf, os.path.join(root, "module", "customize.sh"), "customize.sh", 0o644)
    add_file(zf, os.path.join(root, "build", "zygisk", "arm64-v8a.so"), "zygisk/arm64-v8a.so", 0o644)
print(f"packaged: {out_zip} ({os.path.getsize(out_zip)} bytes)")
PY
