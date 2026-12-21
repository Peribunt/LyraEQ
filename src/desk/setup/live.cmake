# The helper installs the branch's release DLLs, not the test build.
set(driver "${root}/build/optimized")
set(engine_files "")
set(manifest "")
foreach(name EqualizerAPO.dll fftw3f.dll fftw3f_threads.dll sndfile.dll)
    set(file "${driver}/${name}")
    list(APPEND engine_files "${file}")
    file(SHA256 "${file}" hash)
    file(SIZE "${file}" size)
    string(APPEND manifest "{L\"${name}\", ${size}, \"${hash}\"},\n")
endforeach()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${engine_files})
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/engine_files.inc" CONTENT "${manifest}")
target_include_directories(DeskCircuit PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
file(GLOB live_sources CONFIGURE_DEPENDS "${root}/installer/src/live/*.rs")
list(APPEND live_sources "${root}/installer/src/live.rs" "${root}/installer/src/win.rs"
    "${CMAKE_CURRENT_SOURCE_DIR}/dialog.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/dialog.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/desk.rc" "${root}/assets/lyra-eq.ico"
    "${root}/tools/build_live.cmd" "${apo}/License.txt" ${engine_files})
add_custom_command(OUTPUT "${dist}/LyraLive.exe"
    COMMAND cmd /d /c call "${root}/tools/build_live.cmd" "${dist}"
    DEPENDS ${live_sources}
    COMMENT "Packaging Equalizer APO in the Lyra Live endpoint helper" VERBATIM)
add_custom_target(LyraLive DEPENDS "${dist}/LyraLive.exe")
add_dependencies(LyraDesk LyraLive)
if(BUILD_TESTING)
    add_executable(setup_playback_test setup/playback_test.cpp)
    target_include_directories(setup_playback_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_options(setup_playback_test PRIVATE /UNDEBUG)
    target_link_libraries(setup_playback_test PRIVATE DeskRouting DeskCircuit)
    add_test(NAME live_setup_playback COMMAND setup_playback_test)
    add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/live_test.exe"
        COMMAND cmd /d /c call "${root}/tools/build_live.cmd" "${CMAKE_CURRENT_BINARY_DIR}" --test
        DEPENDS ${live_sources} VERBATIM)
    add_custom_target(LyraLiveTests ALL DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/live_test.exe")
    add_test(NAME live_engine_setup COMMAND "${CMAKE_CURRENT_BINARY_DIR}/live_test.exe")
endif()
