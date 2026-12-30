# Runs TEST_BINARY and passes only if it exits with EXPECT and its output
# matches PATTERN: how the GPU test policy's own FAIL and skip are tested.
# A skip (77) that was not expected stays a skip.
# usage: cmake -DTEST_BINARY=... -DEXPECT=... -DPATTERN=... -P expect_run.cmake
execute_process(COMMAND "${TEST_BINARY}"
  RESULT_VARIABLE _status OUTPUT_VARIABLE _output ERROR_VARIABLE _output)
message("${_output}")
if(_status STREQUAL "77" AND NOT EXPECT STREQUAL "77")
  cmake_language(EXIT 77)
endif()
if(NOT _status STREQUAL EXPECT)
  message(FATAL_ERROR "exit status '${_status}', expected ${EXPECT}")
endif()
if(NOT _output MATCHES "${PATTERN}")
  message(FATAL_ERROR "the output does not match '${PATTERN}'")
endif()
