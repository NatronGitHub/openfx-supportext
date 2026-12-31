# The kernel headers of gpu/ (doc/gpu-layer.md, Section 5): a program builds every kernel of its sources, so each
# header of <dir> defines either no kernel (the headers of functions, such as ofxsGPUResample.h) or one, named after
# the header (ofxsGPUTransformNone.h defines ofxsGPUTransformNone), except ofxsGPUBasics.h, which defines exactly its
# four small kernels; and no header of <dir> includes one that defines a kernel (ofxsGPUBasics.h included), which would put
# that kernel in the program of every source that includes it.
#     cmake -DDIR=<dir> -P gpu_kernel_headers.cmake
# stops with one "file: kernels" or "file: includes header" line per header that breaks the rule, and on a <dir>
# without headers. The kernels are found as SupportExtGPUKernels.cmake finds them for the SYCL table: the lines that
# begin with OFXS_GPU_KERNEL(name), blanks allowed. SupportExt's tests run it on gpu/ (functional_gpu_kernel_headers)
# and on planted copies (functional_gpu_kernel_headers_planted and the others, tests/cmake/functional/CMakeLists.txt).
if(NOT DIR)
  message(FATAL_ERROR "usage: cmake -DDIR=<dir> -P gpu_kernel_headers.cmake")
endif()
file(GLOB _files RELATIVE "${DIR}" "${DIR}/*.h")
if(NOT _files)
  message(FATAL_ERROR "${DIR}: no header")
endif()
set(_kernel_re "^[ \t]*OFXS_GPU_KERNEL[ \t]*\\([ \t]*([A-Za-z_][A-Za-z0-9_]*)[ \t]*\\)")
set(_bad "")
set(_defines "") # the headers that define a kernel
foreach(_f IN LISTS _files)
  file(STRINGS "${DIR}/${_f}" _lines REGEX "${_kernel_re}")
  if(_lines)
    list(APPEND _defines "${_f}")
  endif()
  set(_names "")
  foreach(_l IN LISTS _lines)
    string(REGEX MATCH "${_kernel_re}" _m "${_l}")
    list(APPEND _names "${CMAKE_MATCH_1}")
  endforeach()
  if(_f STREQUAL "ofxsGPUBasics.h")
    # exactly its four small kernels: a slow one added there would be in every program that includes it
    list(SORT _names)
    if(NOT _names STREQUAL "ofxsGPUCopyMaskMix;ofxsGPUFilter1D;ofxsGPUGather2D;ofxsGPUProbeSubnormals")
      string(APPEND _bad "${_f}: ${_names}\n")
    endif()
    continue()
  endif()
  get_filename_component(_stem "${_f}" NAME_WE)
  list(LENGTH _names _count)
  if(_count GREATER 1 OR (_count EQUAL 1 AND NOT _names STREQUAL _stem))
    string(APPEND _bad "${_f}: ${_names}\n")
  endif()
endforeach()
foreach(_f IN LISTS _files)
  file(STRINGS "${DIR}/${_f}" _lines REGEX "^[ \t]*#[ \t]*include[ \t]*\"")
  foreach(_l IN LISTS _lines)
    string(REGEX MATCH "\"([^\"]+)\"" _m "${_l}")
    get_filename_component(_inc "${CMAKE_MATCH_1}" NAME) # "./x.h" and "../gpu/x.h" are x.h of <dir>
    list(FIND _defines "${_inc}" _i)
    if(_i GREATER -1)
      string(APPEND _bad "${_f}: includes ${_inc}\n")
    endif()
  endforeach()
endforeach()
if(_bad)
  message(FATAL_ERROR "${_bad}headers of gpu/ that define more than one kernel, or one not named after the header, or "
                      "include a header that defines a kernel")
endif()
