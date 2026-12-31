# ADR-013 Decisions 1 and 2: the loader is linked at build time, and a missing
# Vulkan stops configure instead of falling back.
find_package(Vulkan)
if(NOT Vulkan_FOUND)
  message(FATAL_ERROR "NAYLA_GPU_BACKEND=vulkan, but Vulkan was not found. Install the "
    "Vulkan development package (Debian and Ubuntu: libvulkan-dev), or configure with "
    "NAYLA_GPU_BACKEND=none to build without a GPU backend.")
endif()

# gpu_none.c: the entry points not implemented here yet.
add_library(engine_gpu_vulkan STATIC instance.c device.c resource.c command.c pipeline.c spirv.c select.c convert.c messages.c
  ../none/gpu_none.c)
target_link_libraries(engine_gpu_vulkan
  PUBLIC engine_gpu_api engine_foundation
  PRIVATE Vulkan::Vulkan)
nayla_target_warnings(engine_gpu_vulkan)
# <stdatomic.h> (messages.h) needs this from MSVC.
target_compile_options(engine_gpu_vulkan PUBLIC "$<$<COMPILE_LANG_AND_ID:C,MSVC>:/experimental:c11atomics>")

include(${CMAKE_SOURCE_DIR}/cmake/Common.cmake)
forbid_gpu_backend_includes(engine_gpu_vulkan ${CMAKE_CURRENT_SOURCE_DIR})
forbid_direct_allocation(engine_gpu_vulkan ${CMAKE_CURRENT_SOURCE_DIR})
forbid_direct_output(engine_gpu_vulkan ${CMAKE_CURRENT_SOURCE_DIR})
