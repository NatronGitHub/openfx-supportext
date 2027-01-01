# The CUDA kernels' PTX alone (functional_gpu_ptx, check.cmake): one program of Transform3x3, with LLVM libc's math,
# built by the component GPU_CUDA with SUPPORTEXT_CUDA_CLANG; the target ptx_only compiles no C++
cmake_minimum_required(VERSION 3.16)
project(SupportExtPTXTest CXX)
include("${CMAKE_CURRENT_SOURCE_DIR}/../../../cmake/SupportExt.cmake")
add_library(ptx MODULE "${CMAKE_CURRENT_SOURCE_DIR}/../functional/component_only.cpp")
supportext_add_sources(ptx COMPONENTS GPU GPU_CUDA)
supportext_gpu_kernels(ptx kernels SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/../../../gpu/ofxsGPUTransformExact.h")
add_custom_target(ptx_only DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/supportext_gpu_kernels/ptx_kernels.ptx")
