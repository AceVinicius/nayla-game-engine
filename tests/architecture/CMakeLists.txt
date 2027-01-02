# Architecture tests: verify invariants

add_executable(test_core_invariants test_core_invariants.c)
nayla_target_warnings(test_core_invariants)
target_link_libraries(test_core_invariants PRIVATE engine_core)
target_compile_definitions(test_core_invariants PRIVATE
  NAYLA_CORE_SRC_DIR="${CMAKE_SOURCE_DIR}/src/core"
  NAYLA_RENDERER_SRC_DIR="${CMAKE_SOURCE_DIR}/src/renderer"
  NAYLA_PLATFORM_SRC_DIR="${CMAKE_SOURCE_DIR}/src/platform"
  NAYLA_GPU_SRC_DIR="${CMAKE_SOURCE_DIR}/src/gpu"
  NAYLA_REPO_ROOT="${CMAKE_SOURCE_DIR}"
  NAYLA_C_SCAN="${CMAKE_CURRENT_SOURCE_DIR}/c_scan.awk"
  NAYLA_FORBIDDEN_INCLUDES="${CMAKE_SOURCE_DIR}/cmake/forbidden-includes.txt"
  NAYLA_FORBIDDEN_GPU_SDK_INCLUDES="${CMAKE_SOURCE_DIR}/cmake/forbidden-gpu-sdk-includes.txt"
  NAYLA_PLATFORM_SDK_INCLUDES="${CMAKE_SOURCE_DIR}/cmake/forbidden-platform-sdk-includes.txt"
  NAYLA_PLATFORM_SDK_IMPORTS="${CMAKE_SOURCE_DIR}/cmake/forbidden-platform-sdk-imports.txt"
)

# Its rows are shell commands; system() would run them under cmd.exe on Windows.
if(WIN32)
  target_compile_definitions(test_core_invariants PRIVATE NAYLA_BASH="${NAYLA_BASH}")
endif()

add_test(NAME architecture/core_invariants COMMAND test_core_invariants)

# cmake/Common.cmake's hardening reaches a build: the compile is the check.
add_executable(test_hardening test_hardening.c)
nayla_target_warnings(test_hardening)
# Asked here, not read from the target: the expectation must survive the target
# losing its hardening.
nayla_hardening_options()
foreach(_flag IN LISTS NAYLA_HARDENING_COMPILE)
  string(MAKE_C_IDENTIFIER "NAYLA_EXPECT${_flag}" _expect)
  target_compile_definitions(test_hardening PRIVATE ${_expect})
endforeach()
target_compile_definitions(test_hardening PRIVATE
  "$<${NAYLA_HARDENING_FORTIFY}:NAYLA_EXPECT_FORTIFY=${NAYLA_HARDENING_FORTIFY_LEVEL}>")
add_test(NAME architecture/hardening COMMAND test_hardening)

# C17 build check: recompile every engine library source as C17. The source
# list is read from the targets, so a new file is covered automatically.
set(_c17_sources test_c17_build.c)
foreach(_lib IN ITEMS engine_foundation engine_core engine_renderer engine_gpu_none)
  get_target_property(_dir ${_lib} SOURCE_DIR)
  get_target_property(_srcs ${_lib} SOURCES)
  foreach(_src IN LISTS _srcs)
    if(_src MATCHES "\\.c$")
      cmake_path(ABSOLUTE_PATH _src BASE_DIRECTORY "${_dir}")
      list(APPEND _c17_sources "${_src}")
    endif()
  endforeach()
endforeach()

add_executable(test_c17_build ${_c17_sources})
set_target_properties(test_c17_build PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_include_directories(test_c17_build PRIVATE ${CMAKE_SOURCE_DIR})
nayla_target_warnings(test_c17_build PEDANTIC_ERRORS)
add_test(NAME architecture/c17_build COMMAND test_c17_build)

# The Vulkan library cannot join it (it defines the same functions as none), so
# its sources are compiled as C17 on their own.
if(TARGET engine_gpu_vulkan)
  get_target_property(_dir engine_gpu_vulkan SOURCE_DIR)
  get_target_property(_srcs engine_gpu_vulkan SOURCES)
  list(FILTER _srcs INCLUDE REGEX "\\.c$") # surface_cocoa.m is Objective-C
  list(TRANSFORM _srcs PREPEND "${_dir}/")
  find_package(Vulkan REQUIRED)
  add_library(test_c17_vulkan OBJECT ${_srcs})
  set_target_properties(test_c17_vulkan PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
  target_link_libraries(test_c17_vulkan PRIVATE engine_gpu_api engine_platform_api Vulkan::Vulkan)
  if(TARGET PkgConfig::NAYLA_GPU_VK_WSI)
    target_link_libraries(test_c17_vulkan PRIVATE PkgConfig::NAYLA_GPU_VK_WSI)
  endif()
  # The same sources need the same switches as in the library (surfaces, MSVC
  # atomics).
  target_compile_definitions(test_c17_vulkan PRIVATE
    "$<TARGET_PROPERTY:engine_gpu_vulkan,COMPILE_DEFINITIONS>")
  target_compile_options(test_c17_vulkan PRIVATE
    "$<TARGET_PROPERTY:engine_gpu_vulkan,INTERFACE_COMPILE_OPTIONS>")
  nayla_target_warnings(test_c17_vulkan PEDANTIC_ERRORS)
endif()

# PR commands of tools/factory against a stub gh; Unix hosts with jq.
find_program(NAYLA_JQ jq)
if(UNIX AND NAYLA_JQ)
  add_test(NAME architecture/factory_pr
    COMMAND "${NAYLA_BASH}" "${CMAKE_CURRENT_SOURCE_DIR}/factory_pr.sh")
  # What may merge without the owner: `factory gate`/`attest` and tools/queue.
  add_test(NAME architecture/merge_gate
    COMMAND "${NAYLA_BASH}" "${CMAKE_CURRENT_SOURCE_DIR}/merge_gate.sh")
  # `factory cleanup`: which local branches may be deleted.
  add_test(NAME architecture/factory_cleanup
    COMMAND "${NAYLA_BASH}" "${CMAKE_CURRENT_SOURCE_DIR}/factory_cleanup.sh")
  # `factory check|build|test`: which GPU backend is built, and that it says so.
  add_test(NAME architecture/factory_backend
    COMMAND "${NAYLA_BASH}" "${CMAKE_CURRENT_SOURCE_DIR}/factory_backend.sh")
  # `factory claim|release|ready`, and tools/queue with several sessions.
  add_test(NAME architecture/factory_claim
    COMMAND "${NAYLA_BASH}" "${CMAKE_CURRENT_SOURCE_DIR}/factory_claim.sh")
  add_test(NAME architecture/parallel_queue
    COMMAND "${NAYLA_BASH}" "${CMAKE_CURRENT_SOURCE_DIR}/parallel_queue.sh")
  # `factory issues|propose` and tools/audit: what a scheduled agent may do.
  add_test(NAME architecture/audit
    COMMAND "${NAYLA_BASH}" "${CMAKE_CURRENT_SOURCE_DIR}/audit.sh")
  # They test shell scripts against stubs, so `factory check` runs them in one
  # build only.
  set_tests_properties(architecture/factory_pr architecture/merge_gate architecture/factory_cleanup
    architecture/factory_backend architecture/factory_claim architecture/parallel_queue
    architecture/audit
    PROPERTIES LABELS host_only)
endif()

# Every `pip install` of the workflows checks digests; Unix hosts.
if(UNIX)
  add_test(NAME architecture/pip_hashes
    COMMAND "${NAYLA_BASH}" "${CMAKE_CURRENT_SOURCE_DIR}/pip_hashes.sh")
endif()

# `factory usage` against fixture transcripts; Unix hosts with python3.
find_program(NAYLA_PYTHON3 python3)
if(UNIX AND NAYLA_PYTHON3)
  add_test(NAME architecture/factory_usage
    COMMAND "${NAYLA_BASH}" "${CMAKE_CURRENT_SOURCE_DIR}/factory_usage.sh")
  set_tests_properties(architecture/factory_usage PROPERTIES LABELS host_only)
endif()

# The CI gate script and its wiring in ci.yml; Unix hosts.
if(UNIX)
  add_test(NAME architecture/ci_ok
    COMMAND "${NAYLA_BASH}" "${CMAKE_CURRENT_SOURCE_DIR}/ci_ok.sh")
endif()
