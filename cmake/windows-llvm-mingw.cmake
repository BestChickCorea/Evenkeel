# Cross-compiling Evenkeel for Windows (64-bit) from Linux or a Mac, with llvm-mingw
# (https://github.com/mstorsjo/llvm-mingw: a free clang toolchain for Windows). Point LLVM_MINGW at where you unpacked it:
#   cmake -S . -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/windows-llvm-mingw.cmake -DLLVM_MINGW=/path/to/llvm-mingw -DCMAKE_BUILD_TYPE=Release
# The programs it makes link everything in (no DLLs to carry around). On Windows itself, Visual Studio builds it as is.
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
if(NOT LLVM_MINGW)
  set(LLVM_MINGW "$ENV{LLVM_MINGW}")
endif()
set(LLVM_MINGW "${LLVM_MINGW}" CACHE PATH "Where llvm-mingw is unpacked")
set(CMAKE_C_COMPILER   "${LLVM_MINGW}/bin/x86_64-w64-mingw32-clang")
set(CMAKE_CXX_COMPILER "${LLVM_MINGW}/bin/x86_64-w64-mingw32-clang++")
set(CMAKE_RC_COMPILER  "${LLVM_MINGW}/bin/x86_64-w64-mingw32-windres")
set(CMAKE_AR           "${LLVM_MINGW}/bin/llvm-ar" CACHE FILEPATH "")
set(CMAKE_RANLIB       "${LLVM_MINGW}/bin/llvm-ranlib" CACHE FILEPATH "")
set(CMAKE_FIND_ROOT_PATH "${LLVM_MINGW}/x86_64-w64-mingw32")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
# JUCE 8 no longer looks after MinGW: a few headers and defines make up the difference (see cmake/mingw)
set(CMAKE_CXX_FLAGS_INIT "-isystem ${CMAKE_CURRENT_LIST_DIR}/mingw -include ${CMAKE_CURRENT_LIST_DIR}/mingw/evk_mingw_compat.h -DJUCE_USE_WINDOWS_MEDIA_FORMAT=0 -fdelayed-template-parsing -Wno-#warnings")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-static")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-static")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "-static")
