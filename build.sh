#!/bin/bash
set -euo pipefail

SDK="${MACKERNELSDK:-./MacKernelSDK}"
if [ ! -d "$SDK/Headers" ]; then
  echo "error: MacKernelSDK not found at '$SDK'" >&2
  echo "Clone https://github.com/acidanthera/MacKernelSDK and run: MACKERNELSDK=/path/to/MacKernelSDK ./build.sh" >&2
  exit 1
fi

OUT="build"
KEXT="$OUT/LidWakeFix.kext"
rm -rf "$OUT"
mkdir -p "$KEXT/Contents/MacOS"

COMMON_FLAGS=(
  -target x86_64-apple-macos10.11
  -mkernel
  -fno-builtin
  -fno-common
  -fno-stack-protector
  -DKERNEL
  -DKERNEL_PRIVATE
  -DDRIVER_PRIVATE
  -DAPPLE
  -DNeXT
  -I"$SDK/Headers"
  -O2
  -Wall
  -Wextra
  -Wno-unused-parameter
)

clang++ "${COMMON_FLAGS[@]}" -fapple-kext -std=c++14 -fno-rtti -fno-exceptions -fcheck-new \
  -c src/LidWakeFix.cpp -o "$OUT/LidWakeFix.o"

clang "${COMMON_FLAGS[@]}" \
  -c src/kmod_info.c -o "$OUT/kmod_info.o"

clang++ -target x86_64-apple-macos10.11 \
  -mkernel -nostdlib -Xlinker -kext \
  -L"$SDK/Library/x86_64" \
  "$OUT/LidWakeFix.o" "$OUT/kmod_info.o" \
  -lkmod -lcc_kext \
  -o "$KEXT/Contents/MacOS/LidWakeFix"

cp Info.plist "$KEXT/Contents/Info.plist"
chmod 755 "$KEXT/Contents/MacOS/LidWakeFix"

echo "Built: $KEXT"
