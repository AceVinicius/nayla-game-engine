# ADR-013 Decisions 1 and 2: the loader is linked at build time, and a missing
# Vulkan stops configure instead of falling back.
find_package(Vulkan)
if(NOT Vulkan_FOUND)
  message(FATAL_ERROR "NAYLA_GPU_BACKEND=vulkan, but Vulkan was not found. Install the "
    "Vulkan development package (Debian and Ubuntu: libvulkan-dev; macOS with Homebrew: "
    "vulkan-headers, vulkan-loader and vulkan-validationlayers; Windows: the LunarG "
    "Vulkan SDK), or configure with "
    "NAYLA_GPU_BACKEND=none to build without a GPU backend.")
endif()

# ADR-010: the window-system files, each the only one with its OS headers.
# Elsewhere than Linux, macOS and Windows the backend has no surface type. GLOBAL:
# the C17 check in tests/architecture links the same package.
set(_surface_types "")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(NAYLA_GPU_VK_WSI REQUIRED IMPORTED_TARGET GLOBAL wayland-client x11)
  set(_surface_types x11 wayland)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
  # The root CMakeLists.txt enables OBJC for the macOS platform backend.
  set(_surface_types cocoa)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Windows")
  set(_surface_types win32)
endif()
# Each type: its file, and an entry of the list instance.c expands.
set(_surface_sources "")
set(_surface_list "")
foreach(_type IN LISTS _surface_types)
  set(_extension c)
  if(_type STREQUAL "cocoa")
    set(_extension m)
  endif()
  list(APPEND _surface_sources surface_${_type}.${_extension})
  string(APPEND _surface_list "SURFACE(${_type})")
endforeach()

add_library(engine_gpu_vulkan STATIC instance.c device.c resource.c command.c pipeline.c spirv.c surface.c
  ${_surface_sources} swapchain.c swapchain_select.c select.c convert.c messages.c)
# engine_platform_api: native.h only. The executable links engine_platform, which
# resolves platform_window_get_native (PLATFORM-093).
target_link_libraries(engine_gpu_vulkan
  PUBLIC engine_gpu_api engine_foundation
  PRIVATE Vulkan::Vulkan engine_platform_api)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  target_compile_definitions(engine_gpu_vulkan PRIVATE NAYLA_GPU_VK_LINUX_SURFACES)
  target_link_libraries(engine_gpu_vulkan PRIVATE PkgConfig::NAYLA_GPU_VK_WSI)
endif()
target_compile_definitions(engine_gpu_vulkan PRIVATE "NAYLA_GPU_VK_SURFACES=${_surface_list}")
# Homebrew's validation layer manifest names its library by file name only, which
# the loader leaves to the system's library search, and that does not include
# Homebrew's directory (ADR-013 Decision 5, #166). So whatever links the backend
# gets the loader's directory in its run path.
if(APPLE)
  cmake_path(GET Vulkan_LIBRARY PARENT_PATH _vulkan_library_dir)
  target_link_options(engine_gpu_vulkan INTERFACE "LINKER:-rpath,${_vulkan_library_dir}")
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
  # Manual retain/release, as the platform backend (ADR-011 Decision 1).
  target_compile_options(engine_gpu_vulkan PRIVATE $<$<COMPILE_LANGUAGE:OBJC>:-fno-objc-arc>)
  target_link_libraries(engine_gpu_vulkan PRIVATE "-framework AppKit" "-framework QuartzCore")
endif()
nayla_target_warnings(engine_gpu_vulkan)
# <stdatomic.h> (messages.h) needs this from MSVC.
target_compile_options(engine_gpu_vulkan PUBLIC "$<$<COMPILE_LANG_AND_ID:C,MSVC>:/experimental:c11atomics>")

include(${CMAKE_SOURCE_DIR}/cmake/Common.cmake)
forbid_gpu_backend_includes(engine_gpu_vulkan ${CMAKE_CURRENT_SOURCE_DIR})
forbid_direct_allocation(engine_gpu_vulkan ${CMAKE_CURRENT_SOURCE_DIR})
forbid_direct_output(engine_gpu_vulkan ${CMAKE_CURRENT_SOURCE_DIR})
