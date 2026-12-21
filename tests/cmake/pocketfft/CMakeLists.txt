# supportext_pocketfft()'s threading modes (tests/cmake/CMakeLists.txt: functional_pocketfft_modes and
# functional_pocketfft_mixed). Configure and generate only, offline: SUPPORTEXT_POCKETFFT names the
# unpatched header at the pinned commit.
#   cmake -S tests/cmake/pocketfft -B build -DSUPPORTEXT_POCKETFFT=<pocketfft_hdronly.h> [-DSX_POCKETFFT_MIXED=ON]
# Each target gets its mode's compile definition and link libraries; with SX_POCKETFFT_MIXED, one
# target asks for both modes, which is an error.
cmake_minimum_required(VERSION 3.16)
project(SupportExtPocketfftTest CXX)
include("${CMAKE_CURRENT_SOURCE_DIR}/../../../cmake/SupportExt.cmake")
set(_src "${CMAKE_CURRENT_SOURCE_DIR}/fft.cpp")

if(SX_POCKETFFT_MIXED)
  add_library(pocketfft_mixed STATIC "${_src}")
  supportext_pocketfft(pocketfft_mixed)
  supportext_pocketfft(pocketfft_mixed MULTITHREADING)
  return()
endif()

# <target> has pocketfft's include directory, the thread pool iff THREADS, and the public property
# SUPPORTEXT_POCKETFFT_THREADS at THREADS
function(sx_expect_pocketfft TARGET THREADS)
  get_property(_threads TARGET ${TARGET} PROPERTY SUPPORTEXT_POCKETFFT_THREADS)
  if(NOT _threads STREQUAL "${THREADS}")
    message(FATAL_ERROR "${TARGET}: SUPPORTEXT_POCKETFFT_THREADS is '${_threads}', not ${THREADS}")
  endif()
  get_property(_include GLOBAL PROPERTY SUPPORTEXT_POCKETFFT_INCLUDE_DIR)
  get_property(_dirs TARGET ${TARGET} PROPERTY INCLUDE_DIRECTORIES)
  get_property(_defs TARGET ${TARGET} PROPERTY COMPILE_DEFINITIONS)
  get_property(_libs TARGET ${TARGET} PROPERTY LINK_LIBRARIES)
  if(NOT EXISTS "${_include}/pocketfft_hdronly.h" OR NOT _include IN_LIST _dirs)
    message(FATAL_ERROR "${TARGET}: no pocketfft include directory (${_dirs})")
  endif()
  if(THREADS AND ("POCKETFFT_NO_MULTITHREADING" IN_LIST _defs OR NOT "Threads::Threads" IN_LIST _libs))
    message(FATAL_ERROR "${TARGET}: not MULTITHREADING (definitions ${_defs}, libraries ${_libs})")
  endif()
  if(NOT THREADS AND (NOT "POCKETFFT_NO_MULTITHREADING" IN_LIST _defs OR "Threads::Threads" IN_LIST _libs))
    message(FATAL_ERROR "${TARGET}: not NO_MULTITHREADING (definitions ${_defs}, libraries ${_libs})")
  endif()
endfunction()

add_library(pocketfft_default STATIC "${_src}")
supportext_pocketfft(pocketfft_default)
sx_expect_pocketfft(pocketfft_default OFF)

add_library(pocketfft_single STATIC "${_src}")
supportext_pocketfft(pocketfft_single NO_MULTITHREADING)
# the same mode again is accepted
supportext_pocketfft(pocketfft_single)
sx_expect_pocketfft(pocketfft_single OFF)

add_library(pocketfft_pool STATIC "${_src}")
supportext_pocketfft(pocketfft_pool MULTITHREADING)
sx_expect_pocketfft(pocketfft_pool ON)
