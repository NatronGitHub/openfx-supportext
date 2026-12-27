# The last step of the clang build of the CUDA kernels (cmake/SupportExt.cmake, _supportext_cuda_ptx(); doc/gpu-layer.md,
# Section 6.5), run as
#   cmake -DINPUT=<file.ptx.raw> -DOUTPUT=<file.ptx> -P SupportExtPTXCheck.cmake
# It checks the PTX that clang wrote, then copies it to OUTPUT, which the kernels' embedding reads. It fails if the
# PTX declares an external symbol (.extern: a function or variable that the module uses and doesn't define, which
# cuModuleLoadData would not find, since the layer links nothing else in), or if its ISA version (.version) is newer
# than 8.0, the newest that the oldest driver the layer supports loads (CUDA 12.0, driver r525), or if it uses an
# instruction or directive newer than its own ISA version: a jump table (brx.idx, .branchtargets), "introduced in PTX
# ISA version 6.0" (PTX ISA, Section 9.7.14.4), which a driver refuses in older PTX (CUDA_ERROR_INVALID_PTX).
cmake_minimum_required(VERSION 3.16)

foreach(_v INPUT OUTPUT)
  if(NOT DEFINED ${_v} OR "${${_v}}" STREQUAL "")
    message(FATAL_ERROR "SupportExtPTXCheck.cmake: -D${_v}=... is missing")
  endif()
endforeach()

file(STRINGS "${INPUT}" _externs REGEX "^[ \t]*\\.extern[ \t]")
if(_externs)
  string(REPLACE ";" "\n  " _list "${_externs}")
  message(FATAL_ERROR "${INPUT}: the PTX declares external symbols, which nothing defines:\n  ${_list}")
endif()
file(STRINGS "${INPUT}" _version REGEX "^[ \t]*\\.version[ \t]" LIMIT_COUNT 1)
if(NOT _version MATCHES "\\.version[ \t]+([0-9]+)\\.([0-9]+)")
  message(FATAL_ERROR "${INPUT}: no .version directive: not PTX")
endif()
if(CMAKE_MATCH_1 GREATER 8 OR (CMAKE_MATCH_1 EQUAL 8 AND CMAKE_MATCH_2 GREATER 0))
  message(FATAL_ERROR "${INPUT}: PTX ISA ${CMAKE_MATCH_1}.${CMAKE_MATCH_2}, newer than 8.0, which a CUDA 12.0 driver "
    "(r525), the oldest that the layer supports, can't load: lower SUPPORTEXT_CUDA_PTX_ARCHITECTURE")
endif()
set(_isa "${CMAKE_MATCH_1}.${CMAKE_MATCH_2}")
if(_isa VERSION_LESS 6.0)
  file(STRINGS "${INPUT}" _tables REGEX "(^|[ \t:])(brx\\.idx|\\.branchtargets)[ \t]" LIMIT_COUNT 1)
  if(_tables)
    message(FATAL_ERROR "${INPUT}: a jump table (brx.idx, .branchtargets) in PTX ISA ${_isa}, older than the 6.0 that "
      "it needs, which the driver refuses: compile with -fno-jump-tables")
  endif()
endif()
configure_file("${INPUT}" "${OUTPUT}" COPYONLY)
