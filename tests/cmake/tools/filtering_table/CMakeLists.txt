# filtering_table: the measurements of doc/filtering.md's "Choosing an option" (filtering_table.cpp), built
# against this SupportExt tree and an openfx checkout, as tests/cmake's test programs (MockHost.h,
# supportext_add_sources TRANSFORM3X3). filtering_table.sh configures, builds and runs it.
cmake_minimum_required(VERSION 3.16)
project(filtering_table CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(OPENFX_DIR "" CACHE PATH "openfx checkout (NatronGitHub/openfx)")
if(NOT OPENFX_DIR)
  message(FATAL_ERROR "set -DOPENFX_DIR=<openfx checkout>")
endif()
get_filename_component(_sx_dir "${CMAKE_CURRENT_SOURCE_DIR}/../../../.." ABSOLUTE)
add_subdirectory("${OPENFX_DIR}" openfx EXCLUDE_FROM_ALL)
add_subdirectory("${_sx_dir}" supportext)
add_executable(filtering_table filtering_table.cpp)
target_include_directories(filtering_table PRIVATE "${OPENFX_DIR}/Support/Library" "${_sx_dir}/tests/cmake/common")
ofx_target_optflag(filtering_table)
supportext_add_sources(filtering_table COMPONENTS TRANSFORM3X3)
