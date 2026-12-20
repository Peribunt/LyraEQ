enable_language(RC)
find_program(FXC fxc REQUIRED)
foreach(stage IN ITEMS cover matte)
    if(stage STREQUAL "cover")
        set(profile vs_4_0)
    else()
        set(profile ps_4_0)
    endif()
    add_custom_command(OUTPUT ${stage}.h
        COMMAND "${FXC}" /nologo /O3 /T ${profile} /E ${stage} /Vn ${stage}Shader
                /Fh ${stage}.h "${CMAKE_CURRENT_SOURCE_DIR}/matte.hlsl"
        DEPENDS matte.hlsl VERBATIM)
endforeach()
add_library(DeskCircuit STATIC circuit.cpp live_config.cpp ../engine/room.cpp)
target_compile_features(DeskCircuit PUBLIC cxx_std_17)
target_compile_definitions(DeskCircuit PUBLIC UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_include_directories(DeskCircuit PUBLIC "${root}/src/engine" "${apo}")
target_link_libraries(DeskCircuit PUBLIC Backend ole32 advapi32 shell32 windowsapp bcrypt)
add_executable(LyraDesk WIN32 main.cpp interaction.cpp dimension.cpp view.cpp room_view.cpp room_state.cpp
    scene.cpp models.cpp listener.cpp materials.cpp canvas.cpp audio.cpp equalizer.cpp endpoints.cpp input_monitor.cpp session.cpp output_view.cpp
    advanced.cpp correction.cpp tracking.cpp camera.cpp analysis.cpp
    "${apo}/filters/BiQuad.cpp" cover.h matte.h desk.rc listener.rc)
set_source_files_properties(listener.rc PROPERTIES OBJECT_DEPENDS "${root}/assets/david.mesh")
# Clang needs standard coroutines for the SDK's Windows.Data.Json projection.
set_source_files_properties(session.cpp circuit.cpp advanced.cpp correction.cpp tracking.cpp camera.cpp analysis.cpp
    PROPERTIES COMPILE_OPTIONS "/std:c++20;/Zc:char8_t-")
target_include_directories(LyraDesk PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${root}/assets")
target_link_libraries(LyraDesk PRIVATE DeskCircuit d3d11 dxgi d2d1 dwrite dwmapi uuid winmm comdlg32 mfplat mf mfuuid)
include(setup/live.cmake)
if(BUILD_TESTING)
    # The real APO's Common.lib contains MSVC /GL objects, not LLVM bitcode.
    find_program(MSVC_LINK link.exe REQUIRED)
    set(CMAKE_LINKER "${MSVC_LINK}")
    add_executable(circuit_test circuit_test.cpp "${apo}/helpers/MemoryHelper.cpp")
    set_source_files_properties("${apo}/helpers/MemoryHelper.cpp" PROPERTIES COMPILE_OPTIONS "/UWIN32_LEAN_AND_MEAN")
    target_link_options(circuit_test PRIVATE /LTCG)
    # Compile the current branch's filters for the impulse test without changing the release artifacts.
    set(test_apo "${CMAKE_BINARY_DIR}/apo")
    find_program(MSBUILD MSBuild.exe REQUIRED)
    add_custom_target(TestFilters
        COMMAND "${MSBUILD}" "${apo}/Common.vcxproj" /m /t:Build /nologo /verbosity:minimal
            /p:Configuration=Release /p:Platform=x64 "/p:SolutionDir=${apo}/"
            "/p:OutDir=${test_apo}/" "/p:IntDir=${test_apo}/obj/Common/"
        BYPRODUCTS "${test_apo}/Common.lib" VERBATIM)
    add_dependencies(circuit_test TestFilters)
    target_link_libraries(circuit_test PRIVATE DeskCircuit "${test_apo}/Common.lib" version shlwapi authz crypt32 dbghelp
        "${deps}/libsndfile/lib/sndfile.lib" "${deps}/fftw/lib/fftw3f.lib" "${deps}/muparserx_v3_0_1/lib64/muparserx.lib")
    add_test(NAME live_routing COMMAND circuit_test "${driver}/EqualizerAPO.dll")
    set_tests_properties(live_routing PROPERTIES ENVIRONMENT_MODIFICATION
        "PATH=path_list_prepend:${dist};PATH=path_list_prepend:${driver}")
    add_executable(curve_test tests/equalizer_test.cpp equalizer.cpp)
    target_include_directories(curve_test PRIVATE "${apo}")
    target_compile_features(curve_test PRIVATE cxx_std_17)
    target_compile_options(curve_test PRIVATE /UNDEBUG)
    target_compile_definitions(curve_test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    add_test(NAME live_curves COMMAND curve_test)
    add_executable(waves_test tests/waves_test.cpp)
    target_compile_features(waves_test PRIVATE cxx_std_17)
    target_compile_options(waves_test PRIVATE /UNDEBUG)
    add_test(NAME live_waves COMMAND waves_test)
endif()
set_target_properties(LyraDesk PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${dist}")

if(LYRA_SETUP)
    include(setup/package.cmake)
endif()
