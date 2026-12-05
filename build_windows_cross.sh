#!/bin/bash
# Build the Windows app and VST3 on a Mac or Linux, with llvm-mingw (https://github.com/mstorsjo/llvm-mingw/releases:
# unpack the build for your machine, then)   LLVM_MINGW=/path/to/llvm-mingw ./build_windows_cross.sh
# Makes evenkeel-windows.zip: Evenkeel.exe and Evenkeel.vst3, with nothing else to install.
set -euo pipefail
cd "$(dirname "$0")"
: "${LLVM_MINGW:?Set LLVM_MINGW to where llvm-mingw is unpacked}"
GEN=(); command -v ninja >/dev/null 2>&1 && GEN=(-G Ninja)
# (juceaide, JUCE's helper, is built for this machine first; on Linux it doesn't need the X11 extras)
export CXXFLAGS="-DJUCE_USE_XRANDR=0 -DJUCE_USE_XINERAMA=0 -DJUCE_USE_XCURSOR=0 -DJUCE_USE_XRENDER=0 -DJUCE_ALSA=0 -DJUCE_JACK=0"
cmake -S . -B build-windows "${GEN[@]}" -DCMAKE_TOOLCHAIN_FILE=cmake/windows-llvm-mingw.cmake -DLLVM_MINGW="$LLVM_MINGW" -DCMAKE_BUILD_TYPE=Release
cmake --build build-windows --target Evenkeel_Standalone Evenkeel_VST3 evenkeel_mcp --parallel
OUT=build-windows/Evenkeel_artefacts/Release
rm -f evenkeel-windows.zip
(cd "$OUT" && zip -qr "$OLDPWD/evenkeel-windows.zip" Standalone/Evenkeel.exe VST3/Evenkeel.vst3)
echo "Done: evenkeel-windows.zip"
