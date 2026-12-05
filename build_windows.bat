@echo off
rem Build Evenkeel on Windows: the standalone app, the VST3 and the Claude extension (Evenkeel.mcpb).
rem Needs Visual Studio 2022 (the free Community edition, with "Desktop development with C++") and Git.
rem CMake comes with Visual Studio; run this from "x64 Native Tools Command Prompt for VS 2022".
cd /d "%~dp0"
where cmake >nul 2>nul || (echo CMake wasn't found. Open "x64 Native Tools Command Prompt for VS 2022" and run this again. & exit /b 1)
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 || exit /b 1
cmake --build build --config Release --target Evenkeel_Standalone Evenkeel_VST3 evenkeel_mcp --parallel || exit /b 1
echo.
echo Done.
echo   App:   build\Evenkeel_artefacts\Release\Standalone\Evenkeel.exe
echo   VST3:  build\Evenkeel_artefacts\Release\VST3\Evenkeel.vst3  (copy it to C:\Program Files\Common Files\VST3)
echo   Claude: build\Evenkeel.mcpb  (the AI assistant: double-click it with the Claude desktop app open, and switch on
echo           Display ^> Allow AI assistants in Evenkeel)
