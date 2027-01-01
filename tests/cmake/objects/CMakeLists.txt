# The errors of supportext_object_library() and of supportext_add_sources(OBJECTS), one per CASE
# (tests/cmake/CMakeLists.txt: functional_objects_<case>). Configure only.
#   cmake -S tests/cmake/objects -B build -DCASE=<case>
# - twice: OBJECTS on a target that already compiles one of the object library's components, whose symbols would be
#   defined twice;
# - refused: a component that also sets up the target that compiles it (GRAINFIT), refused before its setup (pocketfft's
#   download) runs;
# - static: OBJECTS on a STATIC library, which would pass the objects on to its own consumers;
# - noname: OBJECTS with no name after it;
# - notobjects: OBJECTS naming a target that supportext_object_library() didn't make;
# - gpustatic: TRANSFORM3X3_GPU on a STATIC library, whose link would leave out the object that registers the GPU render;
# - cudalate: GPU_CUDA after TRANSFORM3X3_GPU has embedded its kernels, which would declare CUDA with no kernel for it
#   (on Apple's platforms, GPU_CUDA itself is refused).
cmake_minimum_required(VERSION 3.16)
project(SupportExtObjectsTest CXX)
include("${CMAKE_CURRENT_SOURCE_DIR}/../../../cmake/SupportExt.cmake")
set(_src "${CMAKE_CURRENT_SOURCE_DIR}/../functional/component_only.cpp")
add_library(objects_like MODULE "${_src}")
if(CASE STREQUAL "refused")
  # GRAINFIT's setup, which must not run (tests/cmake/CMakeLists.txt fails on this message)
  function(supportext_pocketfft)
    message(FATAL_ERROR "supportext_pocketfft ran before the refusal")
  endfunction()
  supportext_object_library(objects_grainfit LIKE objects_like COMPONENTS GRAINFIT)
  return()
endif()
supportext_object_library(objects_t3x3 LIKE objects_like COMPONENTS TRANSFORM3X3)
if(CASE STREQUAL "twice")
  add_library(objects_twice MODULE "${_src}")
  supportext_add_sources(objects_twice COMPONENTS SHUTTER)
  supportext_add_sources(objects_twice OBJECTS objects_t3x3)
elseif(CASE STREQUAL "static")
  add_library(objects_static STATIC "${_src}")
  supportext_add_sources(objects_static OBJECTS objects_t3x3)
elseif(CASE STREQUAL "noname")
  add_library(objects_noname MODULE "${_src}")
  supportext_add_sources(objects_noname COMPONENTS THREADS OBJECTS)
elseif(CASE STREQUAL "gpustatic")
  add_library(objects_gpustatic STATIC "${_src}")
  supportext_add_sources(objects_gpustatic COMPONENTS TRANSFORM3X3_GPU)
elseif(CASE STREQUAL "cudalate")
  add_library(objects_cudalate MODULE "${_src}")
  supportext_add_sources(objects_cudalate COMPONENTS TRANSFORM3X3_GPU)
  supportext_add_sources(objects_cudalate COMPONENTS GPU_CUDA)
elseif(CASE STREQUAL "notobjects")
  add_library(objects_other MODULE "${_src}")
  supportext_add_sources(objects_other OBJECTS objects_like)
else()
  message(FATAL_ERROR "unknown CASE ${CASE}")
endif()
