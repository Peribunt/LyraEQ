cmake_minimum_required(VERSION 3.22)
project(LyraDesk LANGUAGES CXX)
if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR NOT MSVC)
    message(FATAL_ERROR "Use x64 clang-cl and the Windows SDK (tools/build_engine.cmd)")
endif()
get_filename_component(root "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(apo "${root}/src/EqualizerAPO")
set(deps "${root}/deps")
set(dist "${CMAKE_BINARY_DIR}/dist")
configure_file("${root}/LyraEQBackend.dll" "${dist}/LyraEQBackend.dll" COPYONLY)
configure_file("${apo}/License.txt" "${dist}/License.txt" COPYONLY)

# Cargo's import library references lyra_eq_backend.dll, not the shipped name.
find_program(LIB_TOOL lib REQUIRED)
add_custom_command(OUTPUT LyraEQBackend.lib
    COMMAND "${LIB_TOOL}" /nologo /machine:x64 "/def:${CMAKE_CURRENT_SOURCE_DIR}/backend.def" /out:LyraEQBackend.lib
    DEPENDS backend.def VERBATIM)
add_custom_target(BackendImports DEPENDS LyraEQBackend.lib)
add_library(Backend SHARED IMPORTED GLOBAL)
set_target_properties(Backend PROPERTIES IMPORTED_IMPLIB "${CMAKE_BINARY_DIR}/LyraEQBackend.lib"
    IMPORTED_LOCATION "${dist}/LyraEQBackend.dll" INTERFACE_INCLUDE_DIRECTORIES "${root}/backend/include")
add_dependencies(Backend BackendImports)

include(CTest)
option(LYRA_SETUP "Package the per-user Windows installer for Desk" OFF)
add_subdirectory(../desk desk)
