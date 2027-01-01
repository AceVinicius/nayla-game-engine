# Runs TEST_BINARY and passes only if it exits with EXPECT and its output
# matches PATTERN: how the GPU test policy's own FAIL and skip are tested.
# A skip (77) that was not expected stays a skip.
# REJECT: a pattern the output must not match. DECLARABLE: the binary is the
# application, which cannot skip itself; a run that misses EXPECT or PATTERN for
# lack of a display or GPU skips, if that was declared (PLATFORM-101, ADR-013
# Decision 5).
# usage: cmake -DTEST_BINARY=... -DEXPECT=... -DPATTERN=... -P expect_run.cmake
execute_process(COMMAND "${TEST_BINARY}"
  RESULT_VARIABLE _status OUTPUT_VARIABLE _output ERROR_VARIABLE _output)
message("${_output}")
if(_status STREQUAL "77" AND NOT EXPECT STREQUAL "77")
  cmake_language(EXIT 77)
endif()
if(NOT _status STREQUAL EXPECT OR NOT _output MATCHES "${PATTERN}")
  if(DECLARABLE AND (("$ENV{NAYLA_TEST_NO_DISPLAY}" STREQUAL "1" AND _output MATCHES "No window system")
      OR ("$ENV{NAYLA_TEST_NO_GPU}" STREQUAL "1" AND _output MATCHES "running without a GPU")))
    cmake_language(EXIT 77)
  endif()
  message(FATAL_ERROR "exit status '${_status}', expected ${EXPECT} and output matching '${PATTERN}'")
endif()
if(DEFINED REJECT AND _output MATCHES "${REJECT}")
  message(FATAL_ERROR "the output matches '${REJECT}'")
endif()
