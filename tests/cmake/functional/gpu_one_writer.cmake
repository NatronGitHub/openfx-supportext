# The one-writer rule of the GPU "supported" properties and of setGPUPreference() (doc/gpu-filters.md, Section 9.4):
# only ofxsGPUDescribe and ofxsGPUDescribeOnlyInChain write the descriptor's, and only GPUInstanceDecision an
# instance's. No source writes or names them outside the GPU layer's ofxsGPU.h and ofxsGPU.cpp, where every use writes a
# descriptor (desc.set..., desc.getPropertySet().propSet...) or is a comment, ofxsGPUProvisional.h, which
# defines the provisional HIP and SYCL names, and ofxsGPUDecision.h and ofxsGPUDecision.cpp, which write the
# instance's.
#     cmake -DROOT=<dir> -P gpu_one_writer.cmake
# scans the C, C++ and Objective-C++ sources under <dir>, leaving out the directories named openfx, SupportExt (a
# plug-in repository's submodules), tests, build* and .git, for the Support library's setters of those properties and
# their names, and stops with one "file: line" line per use, and "uses of the GPU supported properties outside
# the GPU layer". SupportExt's tests run it on SupportExt (functional_gpu_one_writer) and on copies with one planted
# use (functional_gpu_one_writer_planted, and functional_gpu_one_writer_planted_layer for an instance's write in
# ofxsGPU.cpp); its CI runs it on openfx-misc, as a plug-in repository's CI may.
if(NOT ROOT)
  message(FATAL_ERROR "usage: cmake -DROOT=<dir> -P gpu_one_writer.cmake")
endif()
set(_pattern "setSupports(OpenCL|OpenCLImages|OpenCLBuffers|Metal|MetalTexture|Cuda)Render|setSupportsCudaStream|setGPUPreference|kOfxImageEffectProp(OpenCLRender|OpenCL|MetalRender|MetalTexture|CudaRender|CudaStream|HIPRender|SYCLRender)Supported")
file(GLOB_RECURSE _files RELATIVE "${ROOT}" "${ROOT}/*.h" "${ROOT}/*.hpp" "${ROOT}/*.c" "${ROOT}/*.cpp" "${ROOT}/*.cxx"
     "${ROOT}/*.mm")
set(_uses "")
foreach(_f IN LISTS _files)
  if(_f MATCHES "(^|/)(openfx|SupportExt|tests|build[^/]*|\\.git)/")
    continue()
  endif()
  get_filename_component(_name "${_f}" NAME)
  if(_name MATCHES "^ofxsGPU(Decision|Provisional)\\.(h|cpp)$")
    continue()
  endif()
  # ofxsGPU.h and ofxsGPU.cpp: ofxsGPUDescribe's writes to the descriptor, and comments
  set(_layer OFF)
  if(_name MATCHES "^ofxsGPU\\.(h|cpp)$")
    set(_layer ON)
  endif()
  file(READ "${ROOT}/${_f}" _text)
  if(NOT _text MATCHES "${_pattern}")
    continue()
  endif()
  # the lines that match, with their semicolons out of the way of CMake's lists
  string(REPLACE ";" "<sx-semicolon>" _text "${_text}")
  string(REGEX MATCHALL "[^\n]*(${_pattern})[^\n]*" _lines "${_text}")
  foreach(_l IN LISTS _lines)
    string(STRIP "${_l}" _l)
    string(REPLACE "<sx-semicolon>" ";" _l "${_l}")
    if(_layer AND (_l MATCHES "^//" OR _l MATCHES "(^|[^A-Za-z0-9_.>])desc\\.(set|getPropertySet\\(\\)\\.propSet)"))
      continue()
    endif()
    string(APPEND _uses "${_f}: ${_l}\n")
  endforeach()
endforeach()
if(_uses)
  message(FATAL_ERROR "${_uses}uses of the GPU supported properties outside the GPU layer")
endif()
list(LENGTH _files _n)
message(STATUS "gpu_one_writer: ${_n} sources under ${ROOT}, no use outside the GPU layer")
