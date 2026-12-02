cmake_minimum_required(VERSION 3.25)
project(halowall_m0_spikes LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_compile_definitions(UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
add_compile_options(/W4 /permissive- /utf-8)

add_executable(spike_wallpaper spike_wallpaper.cpp)
target_link_libraries(spike_wallpaper PRIVATE d3d11 dxgi user32 gdi32)

add_executable(spike_capture spike_capture.cpp)
target_link_libraries(spike_capture PRIVATE d3d11 dxgi windowscodecs ole32 user32)
