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
  # `factory claim|release|ready`, and tools/queue with several sessions.
  add_test(NAME architecture/factory_claim
    COMMAND "${NAYLA_BASH}" "${CMAKE_CURRENT_SOURCE_DIR}/factory_claim.sh")
  add_test(NAME architecture/parallel_queue
    COMMAND "${NAYLA_BASH}" "${CMAKE_CURRENT_SOURCE_DIR}/parallel_queue.sh")
  # They test shell scripts against stubs, so `factory check` runs them in one
  # build only.
  set_tests_properties(architecture/factory_pr architecture/merge_gate architecture/factory_cleanup
    architecture/factory_claim architecture/parallel_queue PROPERTIES LABELS host_only)
endif()

# The CI gate script and its wiring in ci.yml; Unix hosts.
if(UNIX)
  add_test(NAME architecture/ci_ok
    COMMAND "${NAYLA_BASH}" "${CMAKE_CURRENT_SOURCE_DIR}/ci_ok.sh")
endif()
