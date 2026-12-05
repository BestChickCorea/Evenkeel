cmake_minimum_required(VERSION 3.22)
project(Evenkeel VERSION 0.28.2 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(APPLE)
  # Build for both Apple Silicon and Intel Macs
  set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "")
  set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")
endif()

if(MSVC)
  # M_PI and friends (glibc and Apple's headers have them by default) and UTF-8 sources
  add_compile_definitions(_USE_MATH_DEFINES _CRT_SECURE_NO_WARNINGS)
  add_compile_options(/utf-8)
endif()

# ---- core engine (plain C++, no dependencies) ----
add_library(evk_core STATIC core/VoiceFileDisk.cpp core/FmEngine.cpp core/NoteFx.cpp core/SongPlayer.cpp core/PartRack.cpp core/Modulation.cpp core/VoiceParams.cpp core/Pan.cpp core/PresetData.cpp core/Effects.cpp core/WmWaves.cpp core/SysEx.cpp core/Sequence.cpp core/WaveRom.cpp core/WaveShape.cpp core/PerformRig.cpp core/EvenkeelBank.cpp core/FmAlgorithms.cpp core/VoiceJobs.cpp core/MatrixPresets.cpp core/Space.cpp core/Echo.cpp core/FxRack.cpp core/SongGen.cpp core/Clockwork.cpp core/DawExport.cpp core/Dynamics.cpp core/Mastering.cpp core/Models.cpp)
target_include_directories(evk_core PUBLIC core)
set_target_properties(evk_core PROPERTIES POSITION_INDEPENDENT_CODE ON)

# ---- command-line renderer for testing ----
add_executable(evk_render tools/evk_render.cpp)
target_link_libraries(evk_render PRIVATE evk_core)
add_executable(notefx_test tools/notefx_test.cpp)
add_executable(evk_song tools/evk_song.cpp)
add_executable(mod_test tools/mod_test.cpp)
add_executable(ctrl_test tools/ctrl_test.cpp)
add_executable(param_test tools/param_test.cpp)
add_executable(fidelity_test tools/fidelity_test.cpp)
add_executable(wm_test tools/wm_test.cpp)
add_executable(syx_test tools/syx_test.cpp)
add_executable(multi_test tools/multi_test.cpp)
add_executable(seq_test tools/seq_test.cpp)
target_link_libraries(seq_test PRIVATE evk_core)
target_link_libraries(multi_test PRIVATE evk_core)
target_link_libraries(syx_test PRIVATE evk_core)
target_link_libraries(wm_test PRIVATE evk_core)
add_executable(effects_test tools/effects_test.cpp)
target_link_libraries(effects_test PRIVATE evk_core)
target_link_libraries(fidelity_test PRIVATE evk_core)
target_link_libraries(param_test PRIVATE evk_core)
target_link_libraries(ctrl_test PRIVATE evk_core)
target_link_libraries(mod_test PRIVATE evk_core)
target_link_libraries(evk_song PRIVATE evk_core)
target_link_libraries(notefx_test PRIVATE evk_core)
add_executable(evk_makerom tools/evk_makerom.cpp)
target_link_libraries(evk_makerom PRIVATE evk_core)
add_executable(rom_test tools/rom_test.cpp)
add_executable(route_test tools/route_test.cpp)
target_link_libraries(route_test PRIVATE evk_core)
add_executable(bank_test tools/bank_test.cpp)
target_link_libraries(bank_test PRIVATE evk_core)
add_executable(alg_test tools/alg_test.cpp)
target_link_libraries(alg_test PRIVATE evk_core)
add_executable(jobs_test tools/jobs_test.cpp)
target_link_libraries(jobs_test PRIVATE evk_core)
add_executable(matrix_test tools/matrix_test.cpp)
add_executable(clock_test tools/clock_test.cpp)
target_link_libraries(clock_test PRIVATE evk_core)
target_link_libraries(matrix_test PRIVATE evk_core)
add_executable(space_test tools/space_test.cpp)
target_link_libraries(space_test PRIVATE evk_core)
add_executable(echo_test tools/echo_test.cpp)
target_link_libraries(echo_test PRIVATE evk_core)
add_executable(fx_test tools/fx_test.cpp)
target_link_libraries(fx_test PRIVATE evk_core)
add_executable(model_test tools/model_test.cpp)
target_link_libraries(model_test PRIVATE evk_core)
add_executable(gen_test tools/gen_test.cpp)
target_link_libraries(gen_test PRIVATE evk_core)
target_link_libraries(rom_test PRIVATE evk_core)

# ---- plugin + standalone app (JUCE) ----
option(EVK_BUILD_PLUGIN "Build the JUCE plugin and standalone app" ON)
if(EVK_BUILD_PLUGIN)
  include(FetchContent)
  FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.4
    GIT_SHALLOW ON)
  FetchContent_MakeAvailable(JUCE)

  # (cross-compiling, the VST3's manifest can't be made: it runs the plugin; hosts don't need it)
  # (EVK_NO_COPY: leave the plugins in the build folder rather than installing them, as the release builds do)
  option(EVK_NO_COPY "Don't copy the plugins into the system's plug-in folders after building" OFF)
  if(CMAKE_CROSSCOMPILING)
    set(EVK_VST3_MANIFEST FALSE)
    set(EVK_COPY_PLUGIN FALSE)
  else()
    set(EVK_VST3_MANIFEST TRUE)
    set(EVK_COPY_PLUGIN TRUE)
  endif()
  if(EVK_NO_COPY)
    set(EVK_COPY_PLUGIN FALSE)
  endif()
  if(APPLE)
    set(EVK_FORMATS AU VST3 Standalone)
  else()
    set(EVK_FORMATS VST3 Standalone)
  endif()

  juce_add_plugin(Evenkeel
    COMPANY_NAME "Evenkeel"
    BUNDLE_ID "com.evenkeel.instrument"
    PRODUCT_NAME "Evenkeel"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    COPY_PLUGIN_AFTER_BUILD ${EVK_COPY_PLUGIN}
    PLUGIN_MANUFACTURER_CODE Evkl
    PLUGIN_CODE Ek77
    AU_MAIN_TYPE kAudioUnitType_MusicDevice
    VST3_CATEGORIES Instrument Synth
    VST3_AUTO_MANIFEST ${EVK_VST3_MANIFEST}
    FORMATS ${EVK_FORMATS})

  target_sources(Evenkeel PRIVATE plugin/PluginProcessor.cpp plugin/PluginEditor.cpp plugin/Theme.cpp plugin/VoiceViews.cpp plugin/SongView.cpp plugin/SeqViews.cpp plugin/ParamControls.cpp plugin/EditView.cpp plugin/MatrixPanel.cpp plugin/PerformView.cpp plugin/ModelsView.cpp plugin/PanelView.cpp plugin/LiveControls.cpp plugin/ExportView.cpp plugin/MasterView.cpp plugin/MixerView.cpp plugin/FxView.cpp plugin/GenerateView.cpp plugin/PatternGrid.cpp plugin/WelcomeView.cpp plugin/ClockworkView.cpp
                 plugin/AiTools.cpp plugin/AiServer.cpp plugin/AiToolDefs.cpp)
  target_compile_definitions(Evenkeel PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0)
  target_link_libraries(Evenkeel
    PRIVATE evk_core juce::juce_audio_utils juce::juce_audio_processors
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags juce::juce_recommended_warning_flags)
  if(MINGW)   # (Visual Studio takes these from JUCE's #pragma comment(lib, ...); MinGW needs them named)
    target_link_libraries(Evenkeel PUBLIC version ws2_32 winmm shlwapi wininet dbghelp imm32 comdlg32 comctl32 ole32
      oleaut32 uuid rpcrt4 shell32 user32 gdi32 advapi32 d2d1 dwrite d3d11 dxgi dxguid dcomp ksguid sapi setupapi uxtheme dwmapi)
    target_sources(Evenkeel PRIVATE cmake/mingw/evk_mingw_compat.cpp)
    # the Windows manifest (common controls 6) that Visual Studio's linker adds by itself: see cmake/mingw/evk.manifest
    target_sources(Evenkeel_Standalone PRIVATE cmake/mingw/evk_app.rc)
    target_sources(Evenkeel_VST3 PRIVATE cmake/mingw/evk_plugin.rc)
  endif()
endif()

# evk_capture: records the original synth for comparison (a separate tool, not part of Evenkeel; see CAPTURE.md)
if(TARGET Evenkeel)
  juce_add_console_app(evk_capture PRODUCT_NAME "evk_capture")
  target_sources(evk_capture PRIVATE tools/capture/evk_capture.cpp)
  target_compile_definitions(evk_capture PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_USE_FLAC=1)
  target_link_libraries(evk_capture PRIVATE evk_core juce::juce_audio_devices juce::juce_audio_formats juce::juce_events juce::juce_core
                        juce::juce_recommended_config_flags)
endif()

# evenkeel-mcp: the bridge an AI app starts (the Claude extension runs it): it speaks MCP on its standard input and output
# and passes each action on to the Evenkeel that's open (AiServer). Small: JUCE's core only.
if(TARGET Evenkeel)
  juce_add_console_app(evenkeel_mcp PRODUCT_NAME "evenkeel-mcp")
  set_target_properties(evenkeel_mcp PROPERTIES OUTPUT_NAME "evenkeel-mcp")
  # ...and packs the Claude extension around it (Evenkeel.mcpb in the build folder), the same on every platform
  if(WIN32)
    set(EVK_MCPB_PLATFORM win32)
  elseif(APPLE)
    set(EVK_MCPB_PLATFORM darwin)
  else()
    set(EVK_MCPB_PLATFORM linux)
  endif()
  add_custom_command(TARGET evenkeel_mcp POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -DBRIDGE=$<TARGET_FILE:evenkeel_mcp> -DDEFS=${CMAKE_CURRENT_SOURCE_DIR}/plugin/AiToolDefs.cpp
            -DICON=${CMAKE_CURRENT_SOURCE_DIR}/ai/icon.png -DVERSION=${PROJECT_VERSION} -DPLATFORM=${EVK_MCPB_PLATFORM}
            -DOUT=${CMAKE_BINARY_DIR}/Evenkeel.mcpb -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/make_mcpb.cmake
    VERBATIM)
  target_sources(evenkeel_mcp PRIVATE tools/evenkeel_mcp.cpp plugin/AiToolDefs.cpp)
  target_compile_definitions(evenkeel_mcp PRIVATE JucePlugin_VersionString="${PROJECT_VERSION}" JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
  target_link_libraries(evenkeel_mcp PRIVATE juce::juce_core juce::juce_recommended_config_flags)
  if(MINGW)
    target_link_libraries(evenkeel_mcp PRIVATE ws2_32 shlwapi version winmm ole32 oleaut32 uuid rpcrt4 shell32 user32 advapi32 dbghelp wininet)
  endif()
endif()

# Processor test (no host): cmake -DEVK_PROC_TEST=ON, target proc_test
option(EVK_PROC_TEST "Build the processor test (needs JUCE)" OFF)
if(EVK_PROC_TEST AND TARGET Evenkeel)
  juce_add_console_app(proc_test PRODUCT_NAME "proc_test")
  target_sources(proc_test PRIVATE tools/proc_test.cpp plugin/PluginProcessor.cpp plugin/PluginEditor.cpp plugin/Theme.cpp plugin/VoiceViews.cpp
                 plugin/SongView.cpp plugin/SeqViews.cpp plugin/ParamControls.cpp plugin/EditView.cpp plugin/MatrixPanel.cpp plugin/PerformView.cpp plugin/ModelsView.cpp plugin/PanelView.cpp plugin/LiveControls.cpp plugin/ExportView.cpp plugin/MasterView.cpp plugin/MixerView.cpp plugin/FxView.cpp plugin/GenerateView.cpp plugin/PatternGrid.cpp plugin/WelcomeView.cpp plugin/ClockworkView.cpp
                 plugin/AiTools.cpp plugin/AiServer.cpp plugin/AiToolDefs.cpp)
  target_compile_definitions(proc_test PRIVATE JucePlugin_VersionString="${PROJECT_VERSION}" JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_MODAL_LOOPS_PERMITTED=1)   # (the AI tests run the message loop)
  target_link_libraries(proc_test PRIVATE evk_core juce::juce_audio_utils juce::juce_audio_processors juce::juce_recommended_config_flags)
endif()
