# openfx-supportext is compiled into each plug-in target, with the plug-in's own
# compile definitions: see cmake/SupportExt.cmake (supportext_add_sources).
#
#   add_subdirectory(SupportExt)                  # or
#   include(SupportExt/cmake/SupportExt.cmake)
#   supportext_add_sources(MyPlugin COMPONENTS THREADS TRANSFORM3X3 TRANSFORM_INTERACT)
#
# Used as the top-level project, it builds a compile check of every source and every header
# (requires -DOPENFX_DIR=<openfx checkout>; C++17, and warnings as errors with GCC and clang,
# by default), which the CI's "Compile" steps run; the consumer tests are in tests/cmake.
cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  # standalone compile check: the CMake range of openfx's cmake/OpenFX.cmake (openfx#196);
  # add_subdirectory(SupportExt) from a consumer keeps 3.16
  cmake_minimum_required(VERSION 3.21...3.31)
  # macOS 14.0 deployment target, as the plug-in repositories (VFX Reference Platform CY2027,
  # openfx#160); a toolchain file, a cross build or MACOSX_DEPLOYMENT_TARGET take precedence
  if(CMAKE_HOST_APPLE AND NOT CMAKE_TOOLCHAIN_FILE AND (NOT CMAKE_SYSTEM_NAME OR CMAKE_SYSTEM_NAME STREQUAL "Darwin") AND NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET AND "$ENV{MACOSX_DEPLOYMENT_TARGET}" STREQUAL "")
    set(CMAKE_OSX_DEPLOYMENT_TARGET 14.0 CACHE STRING "Minimum macOS version")
  endif()
  project(SupportExt CXX)
  if(APPLE)
    enable_language(OBJCXX) # the Metal backend of the component GPU (ofxsGPUMetal.mm)
  endif()
endif()
include("${CMAKE_CURRENT_LIST_DIR}/cmake/SupportExt.cmake")

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  set(OPENFX_DIR "" CACHE PATH "openfx checkout (NatronGitHub/openfx), for the compile check")
  if(NOT OPENFX_DIR)
    message(FATAL_ERROR "Building SupportExt on its own is a compile check: set -DOPENFX_DIR=<openfx checkout>")
  endif()
  if(NOT DEFINED CMAKE_CXX_STANDARD)
    set(CMAKE_CXX_STANDARD 17)
  endif()
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  # the defaults of the CI's compile check: standard C++, and with GCC and clang, these warnings
  # as errors (CMake 3.24 or later), unused parameters included, which the consumers' -Wextra
  # builds report (the test builds, tests/cmake, leave them out). -D overrides the extensions
  # and the warnings-as-errors, but the warning flags are always added. The MSVC CI job gives
  # its own flags.
  if(NOT DEFINED CMAKE_CXX_EXTENSIONS)
    set(CMAKE_CXX_EXTENSIONS OFF)
  endif()
  if(NOT MSVC)
    add_compile_options(-Wall -Wextra)
    if(NOT DEFINED CMAKE_COMPILE_WARNING_AS_ERROR)
      set(CMAKE_COMPILE_WARNING_AS_ERROR ON)
    endif()
  endif()
  # SupportExtCheck builds as the consumers do, the device layer (GPU) included; SupportExtGPUReferenceCheck, with
  # GPU_REFERENCE (OFXS_GPU_BACKEND_CPP and gpu/ on the include path, which no plug-in has), compiles the C++
  # reference headers
  foreach(_check SupportExtCheck SupportExtGPUReferenceCheck)
    add_library(${_check} OBJECT)
    target_include_directories(${_check} PRIVATE
      "${OPENFX_DIR}/include" "${OPENFX_DIR}/Support/include" "${OPENFX_DIR}/Support/Plugins/include")
    target_compile_definitions(${_check} PRIVATE
      OFX_EXTENSIONS_VEGAS OFX_EXTENSIONS_NUKE OFX_EXTENSIONS_NATRON OFX_EXTENSIONS_TUTTLE
      OFX_SUPPORTS_OPENGLRENDER $<$<BOOL:${APPLE}>:GL_SILENCE_DEPRECATION>)
  endforeach()
  supportext_add_sources(SupportExtCheck ALL COMPONENTS GPU)
  supportext_add_sources(SupportExtGPUReferenceCheck COMPONENTS GPU_REFERENCE)
  # every public header on its own, in one generated source each, so that each is self-contained and
  # compiled in the standard of this check, also the header-only ones that no SupportExt source
  # includes (ofxsMerging.h, ofxsCopier.h...); ofxsOGLDebug.h after the OpenGL header it requires.
  # file(GENERATE) (CMake 3.16) writes a source only when its content changes.
  file(GLOB _sx_headers RELATIVE "${CMAKE_CURRENT_LIST_DIR}" CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/*.h")
  foreach(_h IN LISTS _sx_headers)
    get_filename_component(_n "${_h}" NAME_WE)
    set(_content "#include \"${_h}\"\n")
    if(_h STREQUAL "ofxsOGLDebug.h")
      set(_content "#include \"ofxsOGLFunctions.h\"\n${_content}")
    endif()
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/headers/${_n}.cpp" CONTENT "${_content}")
    if(_h STREQUAL "ofxsGPUReference.h")
      target_sources(SupportExtGPUReferenceCheck PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/headers/${_n}.cpp")
    else()
      target_sources(SupportExtCheck PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/headers/${_n}.cpp")
    endif()
  endforeach()
  # the GPU kernel headers (gpu/, doc/gpu-layer.md), which are not ordinary headers, each on its own as the C++ reference
  # build compiles them (ofxsGPUReference.h): inside namespace OFX::GPUReference, unsuffixed float literals as errors
  # (-Wdouble-promotion); the OpenCL and Metal compatibility headers are compiled by tests/cmake's
  # functional_gpu_dialect instead, and those of the CUDA family with the kernels of their backends. ofxsGPU.h and the component GPU also without the OFX extensions, since the GPU API is
  # standard OFX 1.5.
  file(GLOB _sx_gpu_headers RELATIVE "${CMAKE_CURRENT_LIST_DIR}" CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/gpu/*.h")
  foreach(_h IN LISTS _sx_gpu_headers)
    get_filename_component(_n "${_h}" NAME_WE)
    if(NOT _n MATCHES "^ofxsGPU(Compat(OpenCL|Metal|CUDA|HIP|SYCL)|CUDAClang)$")
      file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/headers/gpu_${_n}.cpp" CONTENT
           "#include \"ofxsGPUReference.h\"\nOFXS_GPU_REFERENCE_BEGIN\n#include \"${_h}\"\nOFXS_GPU_REFERENCE_END\n")
      target_sources(SupportExtGPUReferenceCheck PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/headers/gpu_${_n}.cpp")
    endif()
  endforeach()
  add_library(SupportExtGPUStandardCheck OBJECT "${CMAKE_CURRENT_BINARY_DIR}/headers/ofxsGPU.cpp")
  target_include_directories(SupportExtGPUStandardCheck PRIVATE "${OPENFX_DIR}/include" "${OPENFX_DIR}/Support/include")
  supportext_add_sources(SupportExtGPUStandardCheck COMPONENTS GPU)
  # the CUDA backend's host code (GPU_CUDA), which needs no CUDA SDK: compiled on every platform, the kernels only in
  # tests/cmake where their compiler is found
  add_library(SupportExtCUDAHostCheck OBJECT "${CMAKE_CURRENT_LIST_DIR}/ofxsGPUCUDA.cpp")
  target_include_directories(SupportExtCUDAHostCheck PRIVATE "${CMAKE_CURRENT_LIST_DIR}" "${OPENFX_DIR}/include" "${OPENFX_DIR}/Support/include")
  target_compile_definitions(SupportExtCUDAHostCheck PRIVATE OFXS_GPU_HAVE_CUDA=1)
  # the same for the HIP backend's (GPU_HIP), with the provisional HIP properties that it needs, and ofxsGPU.cpp with
  # every backend of the CUDA family and SYCL's (ofxsGPUSYCL.cpp, compiled by AdaptiveCpp, only in tests/cmake where
  # SX_GPU_SYCL is on)
  add_library(SupportExtHIPHostCheck OBJECT "${CMAKE_CURRENT_LIST_DIR}/ofxsGPUHIP.cpp" "${CMAKE_CURRENT_LIST_DIR}/ofxsGPU.cpp")
  target_include_directories(SupportExtHIPHostCheck PRIVATE "${CMAKE_CURRENT_LIST_DIR}" "${OPENFX_DIR}/include" "${OPENFX_DIR}/Support/include")
  target_compile_definitions(SupportExtHIPHostCheck PRIVATE OFXS_GPU_HAVE_CUDA=1 OFXS_GPU_HAVE_HIP=1 OFXS_GPU_HAVE_SYCL=1
                             OFXS_GPU_PROVISIONAL_APIS=1)
  # ofxsOGLFunctions_mesa.cpp (the OSMESA option) needs an OSMesa::OSMesa target:
  # compile it without HAVE_OSMESA, which at least checks it is a valid file
  target_sources(SupportExtCheck PRIVATE "${CMAKE_CURRENT_LIST_DIR}/ofxsOGLFunctions_mesa.cpp")
  # ofxsOpenMP.cpp only does something with OpenMP: compile it with OpenMP where CMake finds it
  find_package(OpenMP COMPONENTS CXX QUIET)
  if(OpenMP_CXX_FOUND)
    add_library(SupportExtOpenMPCheck OBJECT "${CMAKE_CURRENT_LIST_DIR}/ofxsOpenMP.cpp")
    target_include_directories(SupportExtOpenMPCheck PRIVATE "${CMAKE_CURRENT_LIST_DIR}")
    target_link_libraries(SupportExtOpenMPCheck PRIVATE OpenMP::OpenMP_CXX)
  endif()
endif()
