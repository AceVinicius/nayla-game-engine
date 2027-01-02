# MSVC deprecates getenv (C4996, which /sdl makes an error) for a
# Microsoft-only _s function. gpu_test.h uses the ISO C one correctly.
add_compile_definitions($<$<C_COMPILER_ID:MSVC>:_CRT_SECURE_NO_WARNINGS>)

# GPU header checks: gpu/api.h compiles on its own, as C17 and as C23.
foreach(_std IN ITEMS 17 23)
  set(_name test_gpu_header_c${_std})
  add_executable(${_name} header_api.c)
  set_target_properties(${_name} PROPERTIES C_STANDARD ${_std} C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
  target_link_libraries(${_name} PRIVATE engine_gpu_api)
  nayla_target_warnings(${_name} PEDANTIC_ERRORS)
  add_test(NAME architecture/gpu_header_c${_std} COMMAND ${_name})
endforeach()

# ADR-013 Decision 5: a test that needs a GPU is registered only when
# NAYLA_GPU_BACKEND is a real backend, so a none build has nothing to skip.
if(NOT NAYLA_GPU_BACKEND STREQUAL "none")
  foreach(_name IN ITEMS instance device resources offscreen triangle)
    add_executable(test_gpu_${_name} ${_name}.c)
    nayla_target_warnings(test_gpu_${_name})
    target_link_libraries(test_gpu_${_name} PRIVATE engine_gpu)
    add_test(NAME contract/gpu_${_name} COMMAND test_gpu_${_name})
    set_tests_properties(contract/gpu_${_name} PROPERTIES SKIP_RETURN_CODE 77)
  endforeach()
  target_sources(test_gpu_triangle PRIVATE ${CMAKE_SOURCE_DIR}/shaders/triangle_spv.c)
  # A wait that never returns is a failure, not a stuck run.
  set_tests_properties(contract/gpu_offscreen contract/gpu_triangle PROPERTIES TIMEOUT 120)
endif()

if(NAYLA_GPU_BACKEND STREQUAL "vulkan")
  # The test policy itself: each run must end as named, with that output.
  function(nayla_add_policy_test name binary expect pattern)
    add_test(NAME ${name} ${ARGN} COMMAND "${CMAKE_COMMAND}" "-DTEST_BINARY=$<TARGET_FILE:${binary}>"
      "-DEXPECT=${expect}" "-DPATTERN=${pattern}" -P "${CMAKE_CURRENT_SOURCE_DIR}/expect_run.cmake")
    set_tests_properties(${name} PROPERTIES SKIP_RETURN_CODE 77)
  endfunction()

  # What needs the backend's private objects: forced states, and what a device
  # is made with.
  find_package(Vulkan REQUIRED)
  add_executable(test_gpu_device_loss vulkan_device_loss.c)
  nayla_target_warnings(test_gpu_device_loss)
  target_link_libraries(test_gpu_device_loss PRIVATE engine_gpu Vulkan::Vulkan)
  add_test(NAME contract/gpu_device_loss COMMAND test_gpu_device_loss)
  set_tests_properties(contract/gpu_device_loss PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)

  add_executable(test_gpu_resources_memory vulkan_resources.c ${CMAKE_SOURCE_DIR}/shaders/triangle_spv.c)
  nayla_target_warnings(test_gpu_resources_memory)
  target_link_libraries(test_gpu_resources_memory PRIVATE engine_gpu Vulkan::Vulkan)
  add_test(NAME contract/gpu_resources_memory COMMAND test_gpu_resources_memory)
  set_tests_properties(contract/gpu_resources_memory PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)

  add_executable(test_gpu_commands_driver vulkan_commands.c)
  nayla_target_warnings(test_gpu_commands_driver)
  target_link_libraries(test_gpu_commands_driver PRIVATE engine_gpu Vulkan::Vulkan)
  add_test(NAME contract/gpu_commands_driver COMMAND test_gpu_commands_driver)
  set_tests_properties(contract/gpu_commands_driver PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)

  # A real window of the session (GPU-070). Each program is its portable file and
  # the window system's. Linux's also reaches the private pacing functions, with
  # wayland-client's headers.
  set(_surface_test_sources "")
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(_surface_test_sources vulkan_surface_linux.c)
    set(_present_test_sources vulkan_present_linux.c)
    set(_window_libraries PkgConfig::NAYLA_GPU_VK_WSI)
  elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    set(_surface_test_sources vulkan_surface_cocoa.c)
    set(_present_test_sources vulkan_present_cocoa.m)
    set(_window_libraries "-framework AppKit")
  elseif(CMAKE_SYSTEM_NAME STREQUAL "Windows")
    set(_surface_test_sources vulkan_surface_win32.c)
    set(_present_test_sources vulkan_present_win32.c)
    set(_window_libraries "") # user32 is linked by default
  endif()
  if(_surface_test_sources)
    add_executable(test_gpu_surface vulkan_surface.c ${_surface_test_sources})
    nayla_target_warnings(test_gpu_surface)
    target_link_libraries(test_gpu_surface PRIVATE engine_gpu engine_platform Vulkan::Vulkan ${_window_libraries})
    add_test(NAME contract/gpu_surface COMMAND test_gpu_surface)
    # TIMEOUT: a frame wait that never returns fails. RESOURCE_LOCK: one
    # desktop session, as for the window tests of tests/platform/.
    set_tests_properties(contract/gpu_surface PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60
      RESOURCE_LOCK window_session)

    # Clear and present on that window; on Wayland it starts its own Weston.
    # TIMEOUT: an acquire that never returns fails.
    add_executable(test_gpu_present vulkan_present.c ${_present_test_sources})
    nayla_target_warnings(test_gpu_present)
    target_compile_options(test_gpu_present PRIVATE $<$<COMPILE_LANGUAGE:OBJC>:-fno-objc-arc>)
    target_link_libraries(test_gpu_present PRIVATE engine_gpu engine_platform Vulkan::Vulkan
      ${_window_libraries} ${CMAKE_DL_LIBS})
    add_test(NAME contract/gpu_present COMMAND test_gpu_present)
    set_tests_properties(contract/gpu_present PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120
      RESOURCE_LOCK window_session)
  endif()

  # ADR-013 Decision 5: the Windows loader ignores VK_DRIVER_FILES and
  # VK_LAYER_PATH at High integrity, as CI runs. Medium lets the three policy
  # tests below hide the driver and the layer; without it they fail.
  if(WIN32)
    add_custom_command(TARGET test_gpu_instance POST_BUILD
      COMMAND icacls "$<TARGET_FILE:test_gpu_instance>" /setintegritylevel Medium VERBATIM)
  endif()

  # No driver is a failure, and a skip only when declared. The declaration here
  # is the test's subject; CI never makes one for its own GPU tests.
  nayla_add_policy_test(contract/gpu_no_driver test_gpu_instance 1 "FAIL: no adapter was obtained")
  set_tests_properties(contract/gpu_no_driver PROPERTIES
    ENVIRONMENT "VK_DRIVER_FILES=${CMAKE_CURRENT_BINARY_DIR}/no-such-driver.json"
    ENVIRONMENT_MODIFICATION "NAYLA_TEST_NO_GPU=unset:")
  nayla_add_policy_test(contract/gpu_no_driver_declared test_gpu_instance 77
    "skip: no adapter was obtained")
  set_tests_properties(contract/gpu_no_driver_declared PROPERTIES
    ENVIRONMENT "VK_DRIVER_FILES=${CMAKE_CURRENT_BINARY_DIR}/no-such-driver.json;NAYLA_TEST_NO_GPU=1")

  # No validation layer is a failure in Debug, and only there (GPU-022).
  nayla_add_policy_test(contract/gpu_no_validation test_gpu_instance
    "$<IF:$<CONFIG:Debug>,1,0>"
    "$<IF:$<CONFIG:Debug>,FAIL: validation is not active,validation: not active>")
  set_tests_properties(contract/gpu_no_validation PROPERTIES
    ENVIRONMENT "VK_LAYER_PATH=${CMAKE_CURRENT_BINARY_DIR}/no-such-layers")

  # A validation error fails the test and prints the message. Debug only: that
  # is where the layer is required.
  # A multi-config generator picks the configuration when the test runs. A
  # single-config one does not: ctest without -C would leave out a test limited
  # to CONFIGURATIONS, so there the build type decides.
  get_property(_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
  if(_multi_config OR CMAKE_BUILD_TYPE STREQUAL "Debug")
    add_executable(test_gpu_validation_error vulkan_validation_error.c)
    nayla_target_warnings(test_gpu_validation_error)
    target_link_libraries(test_gpu_validation_error PRIVATE engine_gpu Vulkan::Vulkan)
    set(_only_debug "")
    if(_multi_config)
      set(_only_debug CONFIGURATIONS Debug)
    endif()
    nayla_add_policy_test(contract/gpu_validation_error test_gpu_validation_error 1
      "VUID-vkGetPhysicalDeviceImageFormatProperties-usage-(requiredbitmask|parameter)" ${_only_debug})
  endif()

  # The loader unloads the driver and the layers on vkDestroyInstance, and
  # LeakSanitizer then reports what they kept, with no module to name. Keeping
  # them loaded is the loader's own switch:
  # https://github.com/KhronosGroup/Vulkan-Loader/blob/vulkan-sdk-1.4.341.0/docs/LoaderInterfaceArchitecture.md
  get_property(_gpu_tests DIRECTORY PROPERTY TESTS)
  list(FILTER _gpu_tests INCLUDE REGEX "^contract/gpu_")
  set_property(TEST ${_gpu_tests} APPEND PROPERTY ENVIRONMENT
    "VK_LOADER_DISABLE_DYNAMIC_LIBRARY_UNLOADING=1")
endif()
