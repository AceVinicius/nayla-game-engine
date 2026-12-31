# GPU API library (abstract, implementable by Vulkan/D3D12/Metal)

add_library(engine_gpu_api INTERFACE)

target_include_directories(engine_gpu_api INTERFACE
  ${CMAKE_CURRENT_SOURCE_DIR}/../..
)

# No cmake/Common.cmake forbid_* check is attached here: a custom command cannot
# attach to an INTERFACE target. api.h is enforced by the rows in
# tests/architecture/test_core_invariants.c. GPU backend directories call
# forbid_gpu_backend_includes() from their own CMakeLists.txt.

# ADR-013 Decision 2: one backend per build, chosen at configure time.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  set(_nayla_gpu_default vulkan)
else()
  set(_nayla_gpu_default none)
endif()
set(_nayla_gpu_known none vulkan)
set(NAYLA_GPU_BACKEND "${_nayla_gpu_default}" CACHE STRING
    "GPU backend: none or vulkan (default: vulkan on Linux, none elsewhere)")
set_property(CACHE NAYLA_GPU_BACKEND PROPERTY STRINGS ${_nayla_gpu_known})
if(NOT NAYLA_GPU_BACKEND IN_LIST _nayla_gpu_known)
  list(JOIN _nayla_gpu_known ", " _nayla_gpu_valid)
  message(FATAL_ERROR "NAYLA_GPU_BACKEND='${NAYLA_GPU_BACKEND}' is not one of: ${_nayla_gpu_valid}")
endif()

# ADR-013 Decision 3: built whichever backend is selected.
add_library(engine_gpu_none STATIC none/instance.c none/device.c none/resource.c none/command.c none/surface.c
  none/gpu_none.c)
target_link_libraries(engine_gpu_none PUBLIC engine_gpu_api engine_foundation)
nayla_target_warnings(engine_gpu_none)

# No OS or SDK header at all, so no ADR-010 surface-file exemption.
include(${CMAKE_SOURCE_DIR}/cmake/Common.cmake)
forbid_os_gpu_includes(engine_gpu_none ${CMAKE_CURRENT_SOURCE_DIR}/none)
forbid_direct_allocation(engine_gpu_none ${CMAKE_CURRENT_SOURCE_DIR}/none)
forbid_direct_output(engine_gpu_none ${CMAKE_CURRENT_SOURCE_DIR}/none)

if(NAYLA_GPU_BACKEND STREQUAL "vulkan")
  add_subdirectory(vulkan)
endif()

# Only executables link this alias (ADR-013 Decision 4).
add_library(engine_gpu ALIAS engine_gpu_${NAYLA_GPU_BACKEND})
