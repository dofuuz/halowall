cmake_minimum_required(VERSION 3.25)
project(halowall VERSION 0.2.1 LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Static CRT: the exe runs without the Visual C++ Redistributable.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# HLSL -> headers with embedded bytecode (fxc ships with the Windows SDK).
find_program(FXC fxc REQUIRED)
set(SHADER_DIR ${CMAKE_SOURCE_DIR}/shaders)
set(SHADER_OUT ${CMAKE_BINARY_DIR}/shaders)
file(MAKE_DIRECTORY ${SHADER_OUT})
set(SHADER_HEADERS)
foreach(entry fullscreen_vs:vs_5_0 content_ps:ps_5_0 content_ema_ps:ps_5_0 content_diff_ps:ps_5_0 emit_ps:ps_5_0
              blur_ps:ps_5_0 down_ps:ps_5_0 glow_ps:ps_5_0 composite_ps:ps_5_0)
  string(REPLACE ":" ";" entry ${entry})
  list(GET entry 0 name)
  list(GET entry 1 profile)
  add_custom_command(
    OUTPUT ${SHADER_OUT}/${name}.h
    COMMAND ${FXC} /nologo /O3 /T ${profile} /E main /Vn g_${name} /Fh ${SHADER_OUT}/${name}.h ${SHADER_DIR}/${name}.hlsl
    DEPENDS ${SHADER_DIR}/${name}.hlsl ${SHADER_DIR}/common.hlsli ${SHADER_DIR}/capture.hlsli ${SHADER_DIR}/shared.h
    VERBATIM)
  list(APPEND SHADER_HEADERS ${SHADER_OUT}/${name}.h)
endforeach()

# Version info and icon.
configure_file(res/version.h.in ${CMAKE_BINARY_DIR}/version.h @ONLY)
configure_file(res/app.rc.in ${CMAKE_BINARY_DIR}/app.rc @ONLY)

add_executable(halowall WIN32
  src/main.cpp
  src/about.cpp
  src/display_worker.cpp
  src/gpu_load.cpp
  src/autostart.cpp
  src/config.cpp
  src/nvidia_overlay.cpp
  src/settings_window.cpp
  src/wallpaper_host.cpp
  src/window_tracker.cpp
  src/desktop_capture.cpp
  src/renderer.cpp
  res/app.manifest
  ${CMAKE_BINARY_DIR}/app.rc
  ${SHADER_HEADERS})
target_include_directories(halowall PRIVATE src shaders ${SHADER_OUT} ${CMAKE_BINARY_DIR})
target_compile_definitions(halowall PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(halowall PRIVATE /W4 /permissive- /utf-8)
target_link_libraries(halowall PRIVATE d3d11 dxgi dwmapi shcore user32 shell32 gdi32 ole32 wtsapi32 advapi32 comctl32 runtimeobject pdh)

# Portable zip: cmake --build <dir> --target dist  ->  dist/halowall-<version>-win64.zip (exe + README + LICENSE)
set(DIST_NAME halowall-${PROJECT_VERSION}-win64)
set(DIST_DIR ${CMAKE_SOURCE_DIR}/dist)
file(MAKE_DIRECTORY ${DIST_DIR})
add_custom_target(dist
  COMMAND ${CMAKE_COMMAND} -E rm -rf ${DIST_NAME} ${DIST_NAME}.zip
  COMMAND ${CMAKE_COMMAND} -E make_directory ${DIST_NAME}
  COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:halowall> ${DIST_NAME}/
  COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_SOURCE_DIR}/res/README.txt ${DIST_NAME}/
  COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_SOURCE_DIR}/LICENSE ${DIST_NAME}/LICENSE.txt
  COMMAND ${CMAKE_COMMAND} -E tar cf ${DIST_NAME}.zip --format=zip ${DIST_NAME}
  WORKING_DIRECTORY ${DIST_DIR}
  DEPENDS halowall
  COMMENT "Packaging ${DIST_DIR}/${DIST_NAME}.zip"
  VERBATIM)

# Microsoft Store: cmake --build <dir> --target package  ->  <dir>/package/ (loose layout, for
# Add-AppxPackage -Register) and an unsigned dist/halowall-<version>-x64.msix (the Store signs it).
# Package identity, as Partner Center gives it.
set(PKG_NAME "KEUMMyungchul.HaloWall")
set(PKG_PUBLISHER "CN=FB69CC5C-406B-44DE-8E50-EC2F83D0D0A7")
set(PKG_PUBLISHER_NAME "KEUM Myungchul")
find_program(MAKEAPPX makeappx)
find_program(MAKEPRI makepri)
if(MAKEAPPX AND MAKEPRI)
  configure_file(res/AppxManifest.xml.in ${CMAKE_BINARY_DIR}/AppxManifest.xml @ONLY)
  set(PKG_DIR ${CMAKE_BINARY_DIR}/package)
  set(MSIX ${DIST_DIR}/halowall-${PROJECT_VERSION}-x64.msix)
  add_custom_target(package
    COMMAND ${CMAKE_COMMAND} -E rm -rf ${PKG_DIR} ${MSIX}
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/res/package ${PKG_DIR}
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:halowall> ${CMAKE_BINARY_DIR}/AppxManifest.xml
            ${CMAKE_SOURCE_DIR}/res/README.txt ${PKG_DIR}/
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_SOURCE_DIR}/LICENSE ${PKG_DIR}/LICENSE.txt
    COMMAND ${MAKEPRI} new /pr ${PKG_DIR} /cf ${CMAKE_SOURCE_DIR}/res/priconfig.xml /mn ${PKG_DIR}/AppxManifest.xml
            /of ${PKG_DIR}/resources.pri /o
    COMMAND ${MAKEAPPX} pack /d ${PKG_DIR} /p ${MSIX} /o
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
    DEPENDS halowall ${CMAKE_SOURCE_DIR}/res/AppxManifest.xml.in
    COMMENT "Packaging ${MSIX}"
    VERBATIM)
endif()
