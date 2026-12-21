# The launcher must run even on machines without the VC++ redistributable.
add_library(DeskSetupUI STATIC live_config.cpp endpoints.cpp cable.cpp mixer.cpp dialog.cpp setup/window.cpp setup/deploy.cpp)
target_compile_features(DeskSetupUI PUBLIC cxx_std_17)
target_compile_definitions(DeskSetupUI PUBLIC UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_include_directories(DeskSetupUI PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}" "${root}/assets")
target_link_libraries(DeskSetupUI PUBLIC LyraUIStaticCRT shell32 ole32 uuid advapi32 bcrypt runtimeobject comctl32 cfgmgr32)
add_executable(Uninstall WIN32 setup/main.cpp desk.rc)
target_compile_definitions(Uninstall PRIVATE LYRA_REMOVE)
add_executable(LyraDesk-Setup WIN32 setup/main.cpp desk.rc "${CMAKE_CURRENT_BINARY_DIR}/payload.rc")
foreach(target Uninstall LyraDesk-Setup)
    target_link_libraries(${target} PRIVATE DeskSetupUI)
    target_link_options(${target} PRIVATE /MANIFESTUAC:level='asInvoker')
endforeach()
set_target_properties(DeskSetupUI Uninstall LyraDesk-Setup PROPERTIES MSVC_RUNTIME_LIBRARY MultiThreaded)
set_target_properties(LyraDesk-Setup PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# Generate extraction and removal names and RCDATA entries from the same list.
# Track the actual release artifacts so a Desk rebuild also refreshes the package.
file(TO_CMAKE_PATH "$ENV{VCToolsRedistDir}" redist)
file(GLOB crt LIST_DIRECTORIES true "${redist}/x64/Microsoft.VC*.CRT")
if(NOT crt)
    message(FATAL_ERROR "Missing x64 VC++ runtime. Use tools/build_engine.cmd --setup from Visual Studio C++ tools.")
endif()
set(payload "${dist}/LyraDesk.exe" "${dist}/LyraEQBackend.dll" "${dist}/License.txt"
    "${dist}/LyraLive.exe" "${dist}/VBCABLE_Driver_Pack46.zip"
    "${root}/studio/Models/argus_face_detector.agn" "${root}/studio/Models/argus_face_mesh.agn"
    "${crt}/msvcp140.dll" "${crt}/msvcp140_2.dll" "${crt}/vcruntime140.dll" "${crt}/vcruntime140_1.dll"
    "${CMAKE_CURRENT_BINARY_DIR}/Uninstall.exe")
set(index 100)
set(resources "")
set(names "")
foreach(file IN LISTS payload)
    get_filename_component(name "${file}" NAME)
    if(name MATCHES "[.]agn$")
        set(name "Models/${name}")
    endif()
    string(APPEND resources "${index} RCDATA \"${file}\"\n")
    string(APPEND names "{${index}, L\"${name}\"},\n")
    math(EXPR index "${index}+1")
endforeach()
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/payload.inc" CONTENT "${names}")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/payload.rc" CONTENT "${resources}")
set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/payload.rc" PROPERTIES OBJECT_DEPENDS "${payload}")
add_dependencies(LyraDesk-Setup Uninstall LyraDesk)
