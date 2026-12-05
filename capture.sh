#!/bin/bash
# Builds (if needed) and runs evk_capture, the tool that records the original synth for comparison with Evenkeel.
# See CAPTURE.md. Any options are passed on (for example: ./capture.sh --only calibration).
set -euo pipefail
cd "$(dirname "$0")"

if ! command -v cmake >/dev/null 2>&1; then
  echo "CMake isn't installed. With Homebrew:  brew install cmake   then run this script again."
  exit 1
fi
GEN=()
command -v ninja >/dev/null 2>&1 && GEN=(-G Ninja)
[ -f build/CMakeCache.txt ] || cmake -S . -B build "${GEN[@]}" -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --target evk_capture --parallel

TOOL=$(find build -name evk_capture -type f -perm -u+x | head -1)
[ -n "$TOOL" ] || { echo "Couldn't find the built evk_capture."; exit 1; }
exec "$TOOL" "$@"
