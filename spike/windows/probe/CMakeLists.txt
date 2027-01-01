# THROWAWAY (issue #167): built by the spike workflow only.
cmake_minimum_required(VERSION 4.3)
project(probe C)
set(CMAKE_C_STANDARD 17)
find_package(Vulkan REQUIRED)
add_executable(probe probe.c)
target_compile_options(probe PRIVATE /W4)
target_link_libraries(probe PRIVATE Vulkan::Vulkan user32 gdi32 dwmapi advapi32)
