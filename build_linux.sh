#!/usr/bin/env bash
set -euo pipefail
: "${PICO_SDK_PATH:?Set PICO_SDK_PATH to your pico-sdk directory}"
command -v arm-none-eabi-gcc >/dev/null || { echo "arm-none-eabi-gcc not found" >&2; exit 1; }
command -v cl65 >/dev/null || { echo "cl65 not found" >&2; exit 1; }
command -v cmake >/dev/null || { echo "cmake not found" >&2; exit 1; }
command -v ninja >/dev/null || { echo "ninja not found" >&2; exit 1; }
cmake -S . -B build -G Ninja -DPICO_BOARD=a2pico2
cmake --build build
if [[ ! -f build/AppleSoftAccel.uf2 ]]; then
  echo "Build completed without UF2." >&2
  exit 2
fi
echo "SUCCESS: build/AppleSoftAccel.uf2"
