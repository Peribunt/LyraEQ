# The helper installs the branch's release DLLs, not the test build.
set(driver "${root}/build/optimized")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${driver}/EqualizerAPO.dll")
file(SHA256 "${driver}/EqualizerAPO.dll" driver_hash)
file(SIZE "${driver}/EqualizerAPO.dll" driver_size)
set_source_files_properties(live_config.cpp PROPERTIES COMPILE_DEFINITIONS
    "LYRA_DRIVER_HASH=\"${driver_hash}\";LYRA_DRIVER_SIZE=${driver_size}")
file(GLOB live_sources CONFIGURE_DEPENDS "${root}/installer/src/live/*.rs")
add_custom_command(OUTPUT "${dist}/LyraLive.exe"
    COMMAND cmd /d /c call "${root}/tools/build_live.cmd" "${dist}"
    DEPENDS ${live_sources} "${root}/installer/src/live.rs" "${root}/installer/src/win.rs"
        "${root}/tools/build_live.cmd" "${apo}/License.txt"
        "${driver}/EqualizerAPO.dll" "${driver}/fftw3f.dll" "${driver}/fftw3f_threads.dll" "${driver}/sndfile.dll"
    COMMENT "Packaging Equalizer APO in the Lyra Live endpoint helper" VERBATIM)
add_custom_target(LyraLive DEPENDS "${dist}/LyraLive.exe")
add_dependencies(LyraDesk LyraLive)
