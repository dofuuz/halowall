cmake_minimum_required(VERSION 3.25)
project(ambi_lightin LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# HLSL -> headers with embedded bytecode (fxc ships with the Windows SDK).
find_program(FXC fxc REQUIRED)
set(SHADER_DIR ${CMAKE_SOURCE_DIR}/shaders)
set(SHADER_OUT ${CMAKE_BINARY_DIR}/shaders)
file(MAKE_DIRECTORY ${SHADER_OUT})
set(SHADER_HEADERS)
foreach(entry fullscreen_vs:vs_5_0 downsample_ps:ps_5_0 edge_sample_ps:ps_5_0 glow_ps:ps_5_0 composite_ps:ps_5_0
              diff_ps:ps_5_0 emit_ps:ps_5_0 blur_ps:ps_5_0)
  string(REPLACE ":" ";" entry ${entry})
  list(GET entry 0 name)
  list(GET entry 1 profile)
  add_custom_command(
    OUTPUT ${SHADER_OUT}/${name}.h
    COMMAND ${FXC} /nologo /O3 /T ${profile} /E main /Vn g_${name} /Fh ${SHADER_OUT}/${name}.h ${SHADER_DIR}/${name}.hlsl
    DEPENDS ${SHADER_DIR}/${name}.hlsl ${SHADER_DIR}/common.hlsli ${SHADER_DIR}/shared.h
    VERBATIM)
  list(APPEND SHADER_HEADERS ${SHADER_OUT}/${name}.h)
endforeach()

add_executable(ambi-lightin WIN32
  src/main.cpp
  src/display_worker.cpp
  src/config.cpp
  src/wallpaper_host.cpp
  src/window_tracker.cpp
  src/desktop_capture.cpp
  src/renderer.cpp
  res/app.manifest
  ${SHADER_HEADERS})
target_include_directories(ambi-lightin PRIVATE src shaders ${SHADER_OUT})
target_compile_definitions(ambi-lightin PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(ambi-lightin PRIVATE /W4 /permissive- /utf-8)
target_link_libraries(ambi-lightin PRIVATE d3d11 dxgi dwmapi shcore user32 shell32 gdi32 ole32 wtsapi32 advapi32)
