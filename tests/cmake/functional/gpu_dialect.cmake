# functional_gpu_dialect_opencl and functional_gpu_dialect_metal: the basic kernels (gpu/ofxsGPUBasics.h), the
# resampling functions (gpu/ofxsGPUResample.h, with program-scope tables) and kernels (gpu/ofxsGPUTransformNone.h to
# ofxsGPUTransformRows.h), Transform3x3's (gpu/ofxsGPUTransform3x3.h, ofxsGPUTransformMotionBlurNone.h and
# the other paths', ofxsGPUTransformPixelMap.h) and the test kernels (gpu_test_kernels.h)
# compile as OpenCL C 1.2 (with a clang that compiles OpenCL C: -x cl -cl-std=CL1.2, warnings as errors, so that an
# unsuffixed floating literal, a double constant in OpenCL C, fails, and -pedantic, so
# that a clang extension such as a variadic macro, which other OpenCL compilers reject, fails) and as MSL 3.0
# (xcrun metal, warnings as errors), as the run-time compilers will (doc/gpu-layer.md, Section 11). The test is
# defined only where CMake found the compiler (tests/cmake/functional/CMakeLists.txt); where that compiler can't compile
# a trivial kernel, the test prints "SKIPPED: <why>", which ctest reports as skipped.
#   cmake -DBACKEND=opencl|metal -DCOMPILER=<clang or xcrun> -DSUPPORTEXT=<dir> -DTESTS=<dir> -DWORK=<dir> -P gpu_dialect.cmake
if(NOT COMPILER)
  message(FATAL_ERROR "COMPILER is the clang or xcrun to use")
endif()
file(MAKE_DIRECTORY "${WORK}")
set(_src "${WORK}/kernels_${BACKEND}.src")
set(_headers ofxsGPUBasics.h ofxsGPUResample.h ofxsGPUTransformNone.h ofxsGPUTransformSuper.h ofxsGPUTransformExact.h
             ofxsGPUTransformFeline.h ofxsGPUTransformRows.h ofxsGPUTransform3x3.h ofxsGPUTransformMotionBlurNone.h
             ofxsGPUTransformMotionBlurSuper.h ofxsGPUTransformMotionBlurExact.h ofxsGPUTransformMotionBlurFeline.h
             ofxsGPUTransformPixelMap.h gpu_test_kernels.h)
set(_text "")
foreach(_h ${_headers})
  string(APPEND _text "#include \"${_h}\"\n")
endforeach()
file(WRITE "${_src}" "${_text}")
set(_includes "-I${SUPPORTEXT}/gpu" "-I${TESTS}")
if(BACKEND STREQUAL "opencl")
  set(_cmd "${COMPILER}" -x cl -cl-std=CL1.2 -Xclang -finclude-default-header -fsyntax-only -Wall -pedantic -Werror
           -DOFXS_GPU_BACKEND_OPENCL=1 ${_includes})
  file(WRITE "${WORK}/probe.cl" "__kernel void k(__global float* p) { p[get_global_id(0)] = fabs(p[0]); }\n")
  execute_process(COMMAND ${_cmd} "${WORK}/probe.cl" RESULT_VARIABLE _r OUTPUT_QUIET ERROR_QUIET)
  if(NOT _r EQUAL 0)
    message("SKIPPED: ${COMPILER} doesn't compile OpenCL C 1.2")
    return()
  endif()
elseif(BACKEND STREQUAL "metal")
  set(_cmd "${COMPILER}" -sdk macosx metal -std=metal3.0 -x metal -fsyntax-only -Wall -Werror
           -DOFXS_GPU_BACKEND_METAL=1 ${_includes})
  # a trivial kernel, since xcrun finds the metal driver even where Xcode's Metal toolchain component is missing
  file(WRITE "${WORK}/probe.metal" "#include <metal_stdlib>\nkernel void k(device float* p [[buffer(0)]]) { p[0] = metal::fabs(p[0]); }\n")
  execute_process(COMMAND ${_cmd} "${WORK}/probe.metal" RESULT_VARIABLE _r OUTPUT_QUIET ERROR_QUIET)
  if(NOT _r EQUAL 0)
    message("SKIPPED: ${COMPILER} doesn't compile MSL 3.0 (is Xcode's Metal toolchain installed?)")
    return()
  endif()
else()
  message(FATAL_ERROR "BACKEND is opencl or metal")
endif()
execute_process(COMMAND ${_cmd} "${_src}" RESULT_VARIABLE _r)
if(NOT _r EQUAL 0)
  message(FATAL_ERROR "the kernels don't compile as ${BACKEND}")
endif()
message("the kernels compile as ${BACKEND}")
