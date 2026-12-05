# Packs the Claude desktop extension for Evenkeel (Evenkeel.mcpb) after the bridge (evenkeel-mcp) is built: the same
# step on every platform (build.sh on a Mac, build_windows.bat, the cross build), so each build carries its own.
# The manifest's tool list is read from plugin/AiToolDefs.cpp, so it always matches what the bridge offers.
# cmake -DBRIDGE=<built evenkeel-mcp> -DDEFS=<AiToolDefs.cpp> -DICON=<icon.png> -DVERSION=<x.y.z> -DPLATFORM=<darwin|win32|linux>
#       -DOUT=<Evenkeel.mcpb> -P make_mcpb.cmake
cmake_minimum_required(VERSION 3.22)
foreach(v BRIDGE DEFS ICON VERSION PLATFORM OUT)
  if(NOT DEFINED ${v})
    message(FATAL_ERROR "make_mcpb.cmake needs -D${v}=...")
  endif()
endforeach()

file(READ "${DEFS}" defs)
string(FIND "${defs}" "R\"JSON(" a)
string(FIND "${defs}" ")JSON\"" b)
if(a LESS 0 OR b LESS 0)
  message(FATAL_ERROR "the tool list wasn't found in ${DEFS}")
endif()
math(EXPR a "${a} + 7")
math(EXPR len "${b} - ${a}")
string(SUBSTRING "${defs}" ${a} ${len} tools)

# each tool as the manifest lists it: its name and description
string(JSON n LENGTH "${tools}")
set(list "[]")
math(EXPR last "${n} - 1")
foreach(i RANGE ${last})
  string(JSON t GET "${tools}" ${i})
  foreach(k inputSchema title annotations)
    string(JSON t REMOVE "${t}" ${k})
  endforeach()
  string(JSON list SET "${list}" ${i} "${t}")
endforeach()

get_filename_component(exe "${BRIDGE}" NAME)
set(manifest [=[{
  "manifest_version": "0.3",
  "name": "evenkeel",
  "display_name": "Evenkeel",
  "version": "@VERSION@",
  "description": "Lets Claude work the Evenkeel synthesizer open on this computer: read and change voices, play and measure them, make songs.",
  "long_description": "Evenkeel is an FM and sample synthesizer that reads SY77 voice files, with a sequencer, effects and a song generator. With this extension Claude can see the voice you're editing, change its settings, play notes and measure them (Claude can't hear, so it measures), and generate songs, when you ask it to.\n\nIn Evenkeel, switch on **Allow AI assistants** (the Display tab beside the keyboard). Only programs on this computer can connect, every change shows in Evenkeel's window as it happens, and Undo takes it back. Nothing is saved to a file unless you save it.",
  "author": { "name": "Evenkeel" },
  "icon": "icon.png",
  "server": {
    "type": "binary",
    "entry_point": "server/@EXE@",
    "mcp_config": { "command": "${__dirname}/server/@EXE@", "args": [], "env": {} }
  },
  "tools": [],
  "keywords": ["synthesizer", "music", "sound design", "FM synthesis"],
  "compatibility": { "platforms": ["@PLATFORM@"] }
}]=])
string(REPLACE "@VERSION@" "${VERSION}" manifest "${manifest}")
string(REPLACE "@EXE@" "${exe}" manifest "${manifest}")
string(REPLACE "@PLATFORM@" "${PLATFORM}" manifest "${manifest}")
string(JSON manifest SET "${manifest}" tools "${list}")

get_filename_component(outDir "${OUT}" DIRECTORY)
set(stage "${outDir}/mcpb-staging")
file(REMOVE_RECURSE "${stage}")
file(MAKE_DIRECTORY "${stage}/server")
file(WRITE "${stage}/manifest.json" "${manifest}\n")
file(COPY "${ICON}" DESTINATION "${stage}")
file(COPY "${BRIDGE}" DESTINATION "${stage}/server" FILE_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
file(REMOVE "${OUT}")
execute_process(COMMAND "${CMAKE_COMMAND}" -E tar cf "${OUT}" --format=zip manifest.json icon.png server
                WORKING_DIRECTORY "${stage}" RESULT_VARIABLE r)
if(NOT r EQUAL 0)
  message(FATAL_ERROR "packing ${OUT} failed")
endif()
file(REMOVE_RECURSE "${stage}")
message(STATUS "Evenkeel.mcpb: ${n} tools, for ${PLATFORM}")
