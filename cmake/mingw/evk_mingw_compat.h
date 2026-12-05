// Evenkeel - what the MinGW cross-build needs that JUCE 8 takes for granted from Visual Studio's headers
// (force-included by cmake/windows-llvm-mingw.cmake; Visual Studio builds don't use it).
#pragma once
#ifdef __cplusplus
 #include <type_traits>
 #include <algorithm>
 #include <cstring>
 // UI Automation's caret positions (in the Windows SDK's UIAutomationCore.h; MinGW's lacks them)
 enum CaretPosition { CaretPosition_Unknown = 0, CaretPosition_EndOfLine = 1, CaretPosition_BeginningOfLine = 2 };
#endif
