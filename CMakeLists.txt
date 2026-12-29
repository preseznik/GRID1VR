cmake_minimum_required(VERSION 3.24)
project(GRID1VR LANGUAGES C CXX RC)

if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
  message(FATAL_ERROR "GRID1VR native components require MSVC Win32 (grid.exe is 32-bit)")
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
# A development build is a release with debug information, so what is tested runs like what is packaged.
set(CMAKE_C_FLAGS_RELWITHDEBINFO "${CMAKE_C_FLAGS_RELEASE} /Zi")
set(CMAKE_CXX_FLAGS_RELWITHDEBINFO "${CMAKE_CXX_FLAGS_RELEASE} /Zi")
set(CMAKE_SHARED_LINKER_FLAGS_RELWITHDEBINFO "${CMAKE_SHARED_LINKER_FLAGS_RELEASE} /DEBUG /OPT:REF /OPT:ICF")
set(CMAKE_EXE_LINKER_FLAGS_RELWITHDEBINFO "${CMAKE_EXE_LINKER_FLAGS_RELEASE} /DEBUG /OPT:REF /OPT:ICF")
# The launcher's version and the source commit (tools/build.ps1 passes them): in the renderer's log and its file details.
set(RENDERER_VERSION "0.0.0" CACHE STRING "Version, major.minor.patch")
set(RENDERER_COMMIT "" CACHE STRING "Source commit, with + when the sources differ from it")
string(REPLACE "." "," RENDERER_VERSION_NUMBERS "${RENDERER_VERSION}.0")
set(RENDERER_VERSION_FULL "${RENDERER_VERSION}")
if(RENDERER_COMMIT)
  set(RENDERER_VERSION_FULL "${RENDERER_VERSION} (${RENDERER_COMMIT})")
endif()
file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/renderer_version.h" CONTENT "#define RENDERER_VERSION \"@RENDERER_VERSION@\"
#define RENDERER_VERSION_FULL \"@RENDERER_VERSION_FULL@\"
#define RENDERER_VERSION_NUMBERS @RENDERER_VERSION_NUMBERS@
" @ONLY)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_subdirectory(.deps/minhook EXCLUDE_FROM_ALL)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(BUILD_API_LAYERS OFF CACHE BOOL "" FORCE)
set(BUILD_CONFORMANCE_TESTS OFF CACHE BOOL "" FORCE)
set(BUILD_LOADER ON CACHE BOOL "" FORCE)
set(DYNAMIC_LOADER OFF CACHE BOOL "" FORCE)
add_subdirectory(.deps/OpenXR-SDK EXCLUDE_FROM_ALL)
set_property(TARGET openxr_loader PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# Forwarders for every export of the 32-bit system d3d9.dll, by name or by ordinal.
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/generate_exports.py"
  "$ENV{WINDIR}/SysWOW64/d3d9.dll" "${CMAKE_BINARY_DIR}"
  COMMAND_ERROR_IS_FATAL ANY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS tools/generate_exports.py)

# The proxy must never import from d3d9.dll itself (it *is* d3d9.dll): no d3d9.lib.
add_library(d3d9 SHARED
  src/proxy.cpp src/host.cpp src/game_code.cpp src/log.cpp src/session_file.cpp src/table_hook.cpp src/device_hooks.cpp src/display_modes.cpp src/crash_watch.cpp src/code_check.cpp src/quit_watch.cpp src/diagnostics.cpp src/memory_watch.cpp src/game_memory.cpp src/graphics_memory.cpp src/desktop_change.cpp src/driver_cache.cpp
  src/vr_screen.cpp src/game_window.cpp src/window_present.cpp src/settings_panel.cpp src/player_files.cpp src/panel_picture.cpp src/letters.cpp
  src/stereo.cpp src/scene.cpp src/front_end.cpp src/steady_cockpit.cpp src/car_forces.cpp src/view_detail.cpp src/eye_resolution.cpp
  src/wheel_rotation.cpp src/race_task.cpp src/race_camera.cpp src/track_ground.cpp src/track_road.cpp src/race_pause.cpp src/cockpit_start.cpp
  src/eye_shaders.cpp src/shader_rewrite.cpp src/eye_motion.cpp src/game_files.cpp src/picture_effects.cpp src/hud_parts.cpp src/hud_blend.cpp src/cockpit_panels.cpp src/mirror_picture.cpp src/particles.cpp src/exposure.cpp
  src/perf_display.cpp src/perf_summary.cpp src/screenshot.cpp
  src/input_filter.cpp src/device_buttons.cpp src/stay_awake.cpp src/ffb_scale.cpp src/pad_rumble.cpp
  src/startup_movies.cpp src/background_play.cpp src/menu_flow.cpp src/own_controls.cpp src/wheel_input.cpp src/name_tags.cpp src/race_start.cpp src/head_sound.cpp
  src/vtable_slots.c src/version.rc "${CMAKE_BINARY_DIR}/exports.def")
# Test-only hooks (virtual gamepad and keyboard, frame traces): tools\build.ps1 -TestHooks, never a release.
option(GRID1VR_TEST_HOOKS "Build the test-only hooks into d3d9.dll" OFF)
if(GRID1VR_TEST_HOOKS)
  target_sources(d3d9 PRIVATE src/test_pad.cpp src/test_driver.cpp src/test_wheel.cpp src/test_sandbox.cpp src/test_career.cpp src/game_probe.cpp src/call_watch.cpp)
  target_compile_definitions(d3d9 PRIVATE GRID1VR_TEST_HOOKS=1)
  if(EXISTS "${CMAKE_SOURCE_DIR}/tests/native/CMakeLists.txt")
    add_subdirectory(tests/native)
  endif()
endif()
target_include_directories(d3d9 PRIVATE src "${CMAKE_BINARY_DIR}")
target_compile_definitions(d3d9 PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(d3d9 PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/W4 /EHsc>)
target_link_libraries(d3d9 PRIVATE minhook bcrypt shell32 ole32 winmm openxr_loader d3d12.lib d3d11.lib dxgi.lib dxguid.lib d3dcompiler.lib gdiplus.lib pdh.lib dinput8.lib windowscodecs.lib delayimp.lib)
# Only VR sessions use these. Ordinary desktop runs do not load them.
target_link_options(d3d9 PRIVATE /DELAYLOAD:d3d12.dll /DELAYLOAD:d3d11.dll /DELAYLOAD:dxgi.dll /DELAYLOAD:d3dcompiler_47.dll /DELAYLOAD:gdiplus.dll /DELAYLOAD:pdh.dll /DELAYLOAD:dinput8.dll)
