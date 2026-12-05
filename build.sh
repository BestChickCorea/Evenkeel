#!/bin/bash
# Build Evenkeel on macOS: standalone app + AU + VST3, the Claude extension (Evenkeel.mcpb), and the evk_render test tool.
set -euo pipefail
cd "$(dirname "$0")"

if ! xcode-select -p >/dev/null 2>&1; then
  echo "Apple's command line tools aren't installed. Run:  xcode-select --install   then run this script again."
  exit 1
fi
if ! command -v cmake >/dev/null 2>&1; then
  echo "CMake isn't installed. With Homebrew:  brew install cmake   (or download it from cmake.org), then run this script again."
  exit 1
fi

GEN=()
command -v ninja >/dev/null 2>&1 && GEN=(-G Ninja)

cmake -S . -B build "${GEN[@]}" -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel

APP="build/Evenkeel_artefacts/Release/Standalone/Evenkeel.app"
echo
echo "Done."
echo "  App:     $APP"
echo "  AU:      ~/Library/Audio/Plug-Ins/Components/Evenkeel.component"
echo "  VST3:    ~/Library/Audio/Plug-Ins/VST3/Evenkeel.vst3"
echo "  Claude:  build/Evenkeel.mcpb  (the AI assistant: double-click it with the Claude desktop app open, and switch on"
echo "           Display > Allow AI assistants in Evenkeel)"
echo "  Tester:  build/evk_render"
[ -d "$APP" ] && open "$APP"
