# functional_vector_identity*: runs the vector build (VECTOR) and the scalar build (SCALAR, OFXS_FILTER_NO_D4) of
# vector_identity.cpp, each writing its renders into WORK, and fails unless they render the same cases (their
# output lines) and the vector build's "compare" finds every render within a few ulp of the scalar one; it then
# deletes the renders. With REQUIRE_VECTOR (CI's GCC and clang jobs, SX_REQUIRE_VECTOR_KERNEL), the vector build
# must have the vector type (its first line, "vector 1"), so that a target where it is off can't pass by comparing
# the scalar path with itself.
# (a script run by cmake -P: the policies of the project's minimum CMake version)
cmake_policy(VERSION 3.16)
file(MAKE_DIRECTORY "${WORK}")
execute_process(COMMAND "${VECTOR}" "${WORK}/vector.bin" OUTPUT_VARIABLE _v RESULT_VARIABLE _rv)
execute_process(COMMAND "${SCALAR}" "${WORK}/scalar.bin" OUTPUT_VARIABLE _s RESULT_VARIABLE _rs)
if(NOT _rv EQUAL 0 OR NOT _rs EQUAL 0)
  message(FATAL_ERROR "a program failed: vector ${_rv}, scalar ${_rs}")
endif()
string(REGEX MATCH "^vector [01]" _vk "${_v}")
string(REGEX MATCH "^vector [01]" _sk "${_s}")
if(NOT _sk STREQUAL "vector 0")
  message(FATAL_ERROR "the scalar build has the vector type (${_sk})")
endif()
if(REQUIRE_VECTOR AND NOT _vk STREQUAL "vector 1")
  message(FATAL_ERROR "the vector type is off in this build (${_vk}), but SX_REQUIRE_VECTOR_KERNEL is on")
endif()
string(REGEX REPLACE "^vector [01]\n" "" _v "${_v}")
string(REGEX REPLACE "^vector [01]\n" "" _s "${_s}")
if(NOT _v STREQUAL _s)
  message(FATAL_ERROR "the vector and the scalar builds render different cases")
endif()
execute_process(COMMAND "${VECTOR}" compare "${WORK}/vector.bin" "${WORK}/scalar.bin" OUTPUT_VARIABLE _c RESULT_VARIABLE _rc)
if(NOT _rc EQUAL 0)
  message(FATAL_ERROR "${_c}the vector kernel differs from the per-channel doubles beyond the tolerance")
endif()
# (the renders are kept for a failure only: about 60 MB each)
file(REMOVE "${WORK}/vector.bin" "${WORK}/scalar.bin")
message("${_vk}: ${_c}")
