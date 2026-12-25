# functional_gpu_dialect_opencl and functional_gpu_dialect_metal: the basic kernels (gpu/ofxsGPUBasics.h) and the
# test kernels (gpu_test_kernels.h) compile as OpenCL C 1.2 (with a clang that compiles OpenCL C: -x cl -cl-std=CL1.2,
# warnings as errors, so that an unsuffixed floating literal, a double constant in OpenCL C, fails, and -pedantic, so
# that a clang extension such as a variadic macro, which other OpenCL compilers reject, fails) and as MSL 3.0
# (xcrun metal, warnings as errors), as the run-time compilers will (doc/gpu-layer.md, Section 11). Without such a
# compiler, the test prints "SKIPPED: <why>", which ctest reports as skipped.
#   cmake -DBACKEND=opencl|metal -DCOMPILER=<clang or xcrun> -DSUPPORTEXT=<dir> -DTESTS=<dir> -DWORK=<dir> -P gpu_dialect.cmake
file(MAKE_DIRECTORY "${WORK}")
set(_src "${WORK}/kernels_${BACKEND}.src")
file(WRITE "${_src}" "#include \"ofxsGPUBasics.h\"\n#include \"gpu_test_kernels.h\"\n")
set(_includes "-I${SUPPORTEXT}/gpu" "-I${TESTS}")
if(BACKEND STREQUAL "opencl")
  if(NOT COMPILER)
    message("SKIPPED: no clang to compile OpenCL C")
    return()
  endif()
  set(_cmd "${COMPILER}" -x cl -cl-std=CL1.2 -Xclang -finclude-default-header -fsyntax-only -Wall -pedantic -Werror
           -DOFXS_GPU_BACKEND_OPENCL=1 ${_includes})
  file(WRITE "${WORK}/probe.cl" "__kernel void k(__global float* p) { p[get_global_id(0)] = fabs(p[0]); }\n")
  execute_process(COMMAND ${_cmd} "${WORK}/probe.cl" RESULT_VARIABLE _r OUTPUT_QUIET ERROR_QUIET)
  if(NOT _r EQUAL 0)
    message("SKIPPED: ${COMPILER} doesn't compile OpenCL C 1.2")
    return()
  endif()
elseif(BACKEND STREQUAL "metal")
  execute_process(COMMAND "${COMPILER}" -sdk macosx -f metal RESULT_VARIABLE _r OUTPUT_QUIET ERROR_QUIET)
  if(NOT COMPILER OR NOT _r EQUAL 0)
    message("SKIPPED: no Metal compiler (xcrun -sdk macosx -f metal)")
    return()
  endif()
  set(_cmd "${COMPILER}" -sdk macosx metal -std=metal3.0 -x metal -fsyntax-only -Wall -Werror
           -DOFXS_GPU_BACKEND_METAL=1 ${_includes})
else()
  message(FATAL_ERROR "BACKEND is opencl or metal")
endif()
execute_process(COMMAND ${_cmd} "${_src}" RESULT_VARIABLE _r)
if(NOT _r EQUAL 0)
  message(FATAL_ERROR "the kernels don't compile as ${BACKEND}")
endif()
message("the kernels compile as ${BACKEND}")
