# Platform header checks: each public platform header compiles on its own,
# as C17 and as C23 (PLATFORM-094). tests/platform/ is the only test directory
# allowed to include native.h (PLAT-INV-2), which is why these live here.
foreach(_std IN ITEMS 17 23)
  foreach(_hdr IN ITEMS api native)
    set(_name test_platform_header_${_hdr}_c${_std})
    add_executable(${_name} header_${_hdr}.c)
    set_target_properties(${_name} PROPERTIES C_STANDARD ${_std} C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
    target_link_libraries(${_name} PRIVATE engine_platform_api)
    nayla_target_warnings(${_name} PEDANTIC_ERRORS)
    add_test(NAME architecture/platform_header_${_hdr}_c${_std} COMMAND ${_name})
  endforeach()
endforeach()

# Smoke test: links the selected backend (PLATFORM-092) so it is compiled and
# exercised. The full conformance suite is a separate task.
add_executable(test_platform_smoke test_platform_smoke.c)
target_link_libraries(test_platform_smoke PRIVATE engine_platform)
nayla_target_warnings(test_platform_smoke)
add_test(NAME unit/platform_smoke COMMAND test_platform_smoke)

# Win32 only: a launcher that hides or minimizes the first window (PLATFORM-041), and the
# end-of-session query (PLATFORM-043).
if(NAYLA_PLATFORM_BACKEND STREQUAL "win32")
  foreach(case show session)
    add_executable(test_platform_win32_${case} test_platform_win32_${case}.c)
    target_link_libraries(test_platform_win32_${case} PRIVATE engine_platform)
    nayla_target_warnings(test_platform_win32_${case})
    add_test(NAME unit/platform_win32_${case} COMMAND test_platform_win32_${case})
    set_tests_properties(unit/platform_win32_${case} PROPERTIES TIMEOUT 60)
  endforeach()
endif()

# Stateless conformance (PLATFORM-100..102; PLAT-INV-6, -7, -8, -13). Never
# skips (PLATFORM-101). The helper thread needs pthreads on POSIX hosts.
find_package(Threads REQUIRED)
add_executable(test_platform_stateless test_platform_stateless.c)
target_link_libraries(test_platform_stateless PRIVATE engine_platform Threads::Threads)
nayla_target_warnings(test_platform_stateless)
# MSVC ships <stdatomic.h> behind this switch.
target_compile_options(test_platform_stateless PRIVATE $<$<C_COMPILER_ID:MSVC>:/experimental:c11atomics>)
add_test(NAME contract/platform_stateless COMMAND test_platform_stateless)
# A wait(NULL, t) that sleeps must fail in bounded time, not hang CI (PLAT-INV-13).
set_tests_properties(contract/platform_stateless PROPERTIES TIMEOUT 60)

# Window conformance (PLATFORM-100..102; PLAT-INV-9..12). The test exits with
# the CTest skip code only when platform_init reports NOT_SUPPORTED and
# NAYLA_TEST_NO_DISPLAY=1 (PLATFORM-101); every other failure is a FAIL.
add_executable(test_platform_window test_platform_window.c)
target_link_libraries(test_platform_window PRIVATE engine_platform)
nayla_target_warnings(test_platform_window)
# MSVC deprecates getenv and tmpfile (C4996) for Microsoft-only *_s functions.
# The test uses the ISO C ones correctly, so it keeps them.
target_compile_definitions(test_platform_window PRIVATE $<$<C_COMPILER_ID:MSVC>:_CRT_SECURE_NO_WARNINGS>)
add_test(NAME contract/platform_window COMMAND test_platform_window)
set_tests_properties(contract/platform_window PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)

# These open windows in the one desktop session, where they can take each other's
# focus and events; `ctest --parallel` runs them one at a time.
set(_windowed unit/platform_smoke contract/platform_window)
if(NAYLA_PLATFORM_BACKEND STREQUAL "win32")
  list(APPEND _windowed unit/platform_win32_show unit/platform_win32_session)
endif()
set_tests_properties(${_windowed} PROPERTIES RESOURCE_LOCK window_session)

# Connection loss (ADR-012 follow-up 7): each run starts and kills a private
# display server, Xvfb or headless Weston. Linux only. The test names the skips.
if(NAYLA_PLATFORM_BACKEND STREQUAL "linux")
  add_executable(test_platform_loss test_platform_loss.c)
  target_link_libraries(test_platform_loss PRIVATE engine_platform)
  nayla_target_warnings(test_platform_loss)
  foreach(_system IN ITEMS x11 wayland)
    add_test(NAME integration/platform_loss_${_system} COMMAND test_platform_loss ${_system})
    set_tests_properties(integration/platform_loss_${_system} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
  endforeach()
endif()

# GPU-070's malformed records: the test supplies platform_window_get_native, so it
# links no platform backend. Vulkan only (ADR-013 Decision 5).
if(NAYLA_GPU_BACKEND STREQUAL "vulkan")
  add_executable(test_gpu_surface_native test_gpu_surface_native.c)
  nayla_target_warnings(test_gpu_surface_native)
  # MSVC deprecates getenv (C4996); tests/gpu/gpu_test.h uses the ISO C one.
  target_compile_definitions(test_gpu_surface_native PRIVATE $<$<C_COMPILER_ID:MSVC>:_CRT_SECURE_NO_WARNINGS>)
  find_package(Vulkan REQUIRED)
  target_link_libraries(test_gpu_surface_native PRIVATE engine_gpu engine_platform_api Vulkan::Vulkan)
  # GPU-073's cases, on a window of the test's own.
  if(APPLE)
    target_sources(test_gpu_surface_native PRIVATE test_gpu_surface_native_cocoa.m)
    target_compile_options(test_gpu_surface_native PRIVATE $<$<COMPILE_LANGUAGE:OBJC>:-fno-objc-arc>)
    target_link_libraries(test_gpu_surface_native PRIVATE "-framework AppKit" "-framework QuartzCore")
  endif()
  add_test(NAME contract/gpu_surface_native COMMAND test_gpu_surface_native)
  # The environment: see tests/gpu/CMakeLists.txt.
  set_tests_properties(contract/gpu_surface_native PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60
    RESOURCE_LOCK window_session ENVIRONMENT "VK_LOADER_DISABLE_DYNAMIC_LIBRARY_UNLOADING=1")
endif()
