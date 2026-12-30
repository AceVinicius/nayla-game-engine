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
  add_executable(test_gpu_link link.c)
  nayla_target_warnings(test_gpu_link)
  target_link_libraries(test_gpu_link PRIVATE engine_gpu)
  add_test(NAME contract/gpu_link COMMAND test_gpu_link)
endif()
