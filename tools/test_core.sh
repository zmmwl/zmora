#!/usr/bin/env bash
# Builds and runs the zmora core tests with the host toolchain (Linux/macOS).
# Sources are copied to a scratch directory first so the Linux compiler never
# has to read them through a slow mounted Windows drive.
#
# Usage: tools/test_core.sh [case-name-filter]
#   CFG=Debug tools/test_core.sh      build without optimisation
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SCRATCH="${ZMORA_SCRATCH:-$HOME/.cache/zmora/test}"
SRC="$SCRATCH/src"
BUILD="$SCRATCH/build"

rm -rf "$SRC"
mkdir -p "$SRC"
cp -r "$ROOT/core" "$ROOT/tests" "$ROOT/CMakeLists.txt" "$SRC/"

cmake -S "$SRC" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE="${CFG:-Release}" -DZMORA_BUILD_APP=OFF >/dev/null
cmake --build "$BUILD" --target zmora_tests -- --quiet

"$SRC/bin/zmora_tests" "$ROOT/tests/data" "${1:-}"
