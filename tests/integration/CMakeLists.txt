# Integration tests: verify subsystems work together

# Integration test for allocator leak tracking (ALLOC-INV-12)
add_executable(test_allocator_leaktrack test_allocator_leaktrack.c)
nayla_target_warnings(test_allocator_leaktrack)
target_link_libraries(test_allocator_leaktrack PRIVATE engine_core)
add_test(NAME integration/allocator_leaktrack COMMAND test_allocator_leaktrack)

# Integration test for compile-time log gate (LOG-INV-13)
# Two executables from the same source, with different ENGINE_LOG_COMPILE_MIN_LEVEL values.
# This proves the compile-time gate *removes* call sites rather than filtering at runtime.

# Build 1: COMPILE_MIN_LEVEL=4 (ERROR level) — ENGINE_LOG_TRACE is compiled out entirely
add_executable(test_log_compile_gate_level4 test_log_compile_gate.c)
nayla_target_warnings(test_log_compile_gate_level4)
target_link_libraries(test_log_compile_gate_level4 PRIVATE engine_core)
target_compile_definitions(test_log_compile_gate_level4 PRIVATE ENGINE_LOG_COMPILE_MIN_LEVEL=4)
add_test(NAME integration/log_compile_gate_level4 COMMAND test_log_compile_gate_level4)

# Build 2: COMPILE_MIN_LEVEL=0 (TRACE level) — ENGINE_LOG_TRACE is compiled in
add_executable(test_log_compile_gate_level0 test_log_compile_gate.c)
nayla_target_warnings(test_log_compile_gate_level0)
target_link_libraries(test_log_compile_gate_level0 PRIVATE engine_core)
target_compile_definitions(test_log_compile_gate_level0 PRIVATE ENGINE_LOG_COMPILE_MIN_LEVEL=0)
add_test(NAME integration/log_compile_gate_level0 COMMAND test_log_compile_gate_level0)

# TASK-114: the application itself, for a bounded run. It presents only with a
# GPU backend (Vulkan has a surface type on every system); without one it keeps
# its window.
if(NAYLA_GPU_BACKEND STREQUAL "vulkan")
  set(_report "Presented 60 frames; 0 frames ran without a GPU")
else()
  set(_report "Presented 0 frames; 60 frames ran without a GPU")
endif()
# 60 is above any swapchain's image count, so a broken present cannot reach it.
# A driver present skipped but reported as successful: on lavapipe (Windows) the
# images run out and the run ends in the TIMEOUT; on MoltenVK (macOS) the device
# is lost. gpu_swapchain_present returning READY at once: on both, the next
# frame fails with INVALID_STATE.
function(nayla_add_app_test name limit expect pattern)
  add_test(NAME ${name} COMMAND "${CMAKE_COMMAND}" "-DTEST_BINARY=$<TARGET_FILE:nayla_game_engine>"
    "-DEXPECT=${expect}" "-DPATTERN=${pattern}" ${ARGN}
    -P "${PROJECT_SOURCE_DIR}/tests/gpu/expect_run.cmake")
  # The loader variable: see tests/gpu/CMakeLists.txt.
  set_tests_properties(${name} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60
    ENVIRONMENT "NAYLA_FRAME_LIMIT=${limit};VK_LOADER_DISABLE_DYNAMIC_LIBRARY_UNLOADING=1")
endfunction()

# An ERROR record, a validation error included, fails a run that exits 0.
nayla_add_app_test(integration/app_triangle 60 0 "${_report}" -DDECLARABLE=ON "-DREJECT=.ERROR. |.FATAL. ")
set_tests_properties(integration/app_triangle PROPERTIES RESOURCE_LOCK window_session)

# An invalid limit ends the program before it opens anything, so these need no
# display.
function(nayla_add_limit_test case limit)
  nayla_add_app_test(integration/app_frame_limit_${case} "${limit}" 1 "NAYLA_FRAME_LIMIT must be")
endfunction()
nayla_add_limit_test(negative -1)
nayla_add_limit_test(text 60x)
nayla_add_limit_test(zero 0)
nayla_add_limit_test(too_large 1000001)
nayla_add_limit_test(overflow 99999999999999999999)
# Windows: `_putenv` with an empty value removes the variable:
# https://learn.microsoft.com/en-us/cpp/c-runtime-library/reference/putenv-wputenv
if(NOT CMAKE_HOST_WIN32)
  nayla_add_limit_test(empty "")
endif()
