# CMake helper to compile openfx-supportext into an OpenFX plug-in target.
#
#   include(<SupportExt dir>/cmake/SupportExt.cmake)   # or add_subdirectory(<SupportExt dir>)
#   supportext_add_sources(<target> [ALL] [OPENGL] [OSMESA] [EGL]
#                          [OBJECTS <object library>]... [COMPONENTS <name>...])
#
# The arguments may come in any order, and OPENGL, OSMESA and EGL may also be
# listed among the COMPONENTS.
#
# The selected SupportExt sources are added to <target> (target_sources PRIVATE),
# so they are compiled with the target's own compile definitions. This matters:
# OFX_EXTENSIONS_*, OFX_SUPPORTS_OPENGLRENDER and the DrawSuite support
# (OFXS_HAVE_DRAWSUITE) change class layouts, so
# SupportExt must not be compiled separately with other values (One Definition
# Rule). Set those definitions on <target>, as for the plug-in's own sources (or
# link openfx::Support, whose usage requirements carry them).
#
# They are compiled with <target>'s compile options too. A plug-in of openfx's add_ofx_plugin()
# (cmake/OpenFX.cmake) has OFX_OPTFLAG and, with OFX_X86_64_V2 on, the x86-64-v2 flag
# (-march=x86-64-v2, or /arch:SSE4.2 with MSVC); give them to another target, such as a static
# library linked into plug-ins, with openfx's ofx_target_optflag(<target>).
#
# Components (dependencies are added automatically):
#   THREADS             ofxsThreadSuite.cpp, OFX::ofxsThreadSuiteCheck() of ofxsThreadSuite.h
#                       (links Threads::Threads)
#   FILEOPEN            ofxsFileOpen.cpp
#   LUT                 ofxsLut.cpp
#   MULTIPLANE          ofxsMultiPlane.cpp ofxsMaskFromInput.cpp
#   SHUTTER             ofxsShutter.cpp (the shutter functions of ofxsTime.h)
#   GPU_DECISION        ofxsGPUDecision.cpp, OFX::GPUInstanceDecision (the instance's GPU "supported" properties
#                       and the render's check, doc/gpu-filters.md Section 9; needs no GPU backend)
#   TRANSFORM3X3        ofxsTransform3x3.cpp ofxsTransform3x3Describe.cpp ofxsTransform3x3Render1.cpp to
#                       ofxsTransform3x3Render4.cpp ofxsTransform3x3Placement.cpp, Transform3x3Plugin, its
#                       render (one source per number of components, compiled in parallel), its describe
#                       helpers and where it is worth the GPU (+ SHUTTER, GPU_DECISION;
#                       adds /bigobj with MSVC, -Wa,-mbig-obj with MinGW GCC); several plug-in targets can
#                       share one compilation of it (supportext_object_library(), below)
#   TEXT                ofxsOGLTextRenderer.cpp ofxsOGLFontData.cpp (ofxsOGLTextRenderer.h)
#   OVERLAY             no source, for plug-ins whose own code draws text with the
#                       header-only overlay code (OverlayDraw::bitmapString,
#                       ofxsPositionInteract.h): links OpenGL::GL (+ TEXT)
#   POSITION_INTERACT   same as OVERLAY, for plug-ins using ofxsPositionInteract.h
#                       (PositionInteract, PointsInteract)
#   TRANSFORM_INTERACT  ofxsTransformInteract.cpp (+ OVERLAY: its header includes ofxsOverlayDraw.h)
#   RECTANGLE_INTERACT  ofxsRectangleInteract.cpp (+ OVERLAY: its header includes ofxsOverlayDraw.h)
#   GENERATOR           ofxsGenerator.cpp (+ RECTANGLE_INTERACT)
#   RAMP                ofxsRamp.cpp (+ OVERLAY: its header includes ofxsOverlayDraw.h)
#   TRACKING            ofxsTracking.cpp (+ OVERLAY: its header includes ofxsOverlayDraw.h)
#   OGL_FUNCTIONS       ofxsOGLFunctions_gl.cpp (the GL_GPU function table, + glad)
#   EGL                 glad/gladegl.cpp, the EGL loader (links ${CMAKE_DL_LIBS}); it is
#                       an empty file on Windows, Cygwin, macOS and Haiku. Elsewhere, it needs EGL/egl.h at build time:
#                       libegl-dev on Ubuntu, libglvnd-devel (which mesa-libGL-devel brings in) on Rocky Linux 9
#   PIN_LIBRARY         ofxsPinLibrary.cpp, OFX::ofxsPinLibraryOf() of ofxsPinLibrary.h, which keeps a shared
#                       library loaded after the plug-in is unloaded (links ${CMAKE_DL_LIBS})
#   OPENMP              ofxsOpenMP.cpp, OFX::ofxsPinOpenMPRuntime() of ofxsThreadSuite.h (+ PIN_LIBRARY);
#                       compiled with <target>'s OpenMP flags, a no-op without OpenMP
#   GRAINFIT            ofxsGrainFit.cpp (grain parameter fitting, OFX::GrainFit; no OFX dependency),
#                       with pocketfft (supportext_pocketfft() below, NO_MULTITHREADING); its OFX side,
#                       the header-only ofxsGrainAnalyze.h (analyzeSample(), describeFit()...), needs openfx::Support
#   OGL_RENDER          ofxsOGLRender.cpp, OpenGL renders in the kind of context that the plug-in asks for, 2.1 or core
#                       profile: the host's, or on macOS a core-profile one that shares images with it in GPU memory;
#                       brings in OPENGL, and on macOS links the IOSurface and CoreFoundation frameworks; not in ALL
#   GPU                 ofxsGPU.cpp and its backend, the GPU layer's device interface (ofxsGPU.h, doc/gpu-layer.md),
#                       and ofxsGPUKernelSource.cpp, which decompresses the embedded kernels (with puff, of zlib,
#                       third_party/puff: compiled in, with no symbol of its own, and no zlib linked):
#                       ofxsGPUMetal.cpp on Apple's platforms (C++ over the Objective-C runtime's C API, with no
#                       Objective-C metadata, so that macOS can unload the plug-in; links the Metal, Foundation and
#                       CoreFoundation frameworks and libobjc; no OBJCXX language), ofxsGPUOpenCL.cpp
#                       elsewhere (OpenCL loaded at run time: links ${CMAKE_DL_LIBS}); not in ALL
#   GPU_REFERENCE       no source: the C++ reference build of the GPU kernels (ofxsGPUReference.h, doc/gpu-layer.md),
#                       for test targets: the include directory gpu/ (the kernel dialect and the basic kernels),
#                       and OFXS_GPU_BACKEND_CPP; the compiler's default contraction (no -ffp-contract option, as
#                       for the plug-ins); not in ALL
#   GPU_CUDA            ofxsGPUCUDA.cpp, the CUDA backend (+ GPU; the CUDA driver loaded at run time), and the kernels
#                       of supportext_gpu_kernels() compiled ahead of time, embedded, compressed, next to their
#                       text: by default by clang into PTX for SUPPORTEXT_CUDA_PTX_ARCHITECTURE, with no file of
#                       NVIDIA's (-nocudalib -nocudainc) and LLVM libc's float math (third_party/llvm-libc): needs a
#                       clang 18 or later with the NVPTX target (SUPPORTEXT_CUDA_CLANG: the C++ compiler if it is
#                       such a clang, else clang++ on the PATH or, on Windows, in %ProgramFiles%/LLVM/bin), which the
#                       driver compiles for its GPU when the plug-in first loads the kernels;
#                       or, with -DSUPPORTEXT_USE_NVCC=ON, only for private builds, by nvcc into a fat binary (PTX and
#                       machine code for SUPPORTEXT_CUDA_ARCHITECTURES): SUPPORTEXT_NVCC, found on the PATH, in
#                       $CUDA_PATH/bin or $CUDA_HOME/bin; nvcc links NVIDIA's device library (libdevice) into the
#                       kernels, and binaries built so must not be redistributed (doc/gpu-layer.md, Section 6.5);
#                       none at run time; on platforms other than Apple's; call supportext_add_sources() with it
#                       before supportext_gpu_kernels(); not in ALL
#   GPU_HIP             ofxsGPUHIP.cpp, the HIP backend (+ GPU; HIP's runtime, ROCm 7's amdhip64, loaded at run time),
#                       and the kernels of supportext_gpu_kernels() compiled ahead of time for HIP, embedded,
#                       compressed, next to their text: by hipcc for SUPPORTEXT_HIP_ARCHITECTURES
#                       (SUPPORTEXT_HIP_PLATFORM amd, the default), or by nvcc with HIP's headers
#                       (nvidia, for SUPPORTEXT_CUDA_ARCHITECTURES, which needs -DSUPPORTEXT_USE_NVCC=ON and is for
#                       private builds only, as above); OFX has no HIP properties yet: the target must define
#                       OFXS_GPU_PROVISIONAL_APIS, the draft names of ofxsGPUProvisional.h, which only hosts that use
#                       them answer; on platforms other than Apple's; call supportext_add_sources() with it before
#                       supportext_gpu_kernels(); not in ALL
#   GPU_SYCL            ofxsGPUSYCL.cpp, the SYCL backend (+ GPU), and the kernels of supportext_gpu_kernels() compiled
#                       into the plug-in as SYCL kernels, single source: needs AdaptiveCpp (find_package(AdaptiveCpp
#                       CONFIG), AdaptiveCpp_DIR; its targets from ACPP_TARGETS, e.g. generic), whose acpp then compiles
#                       every source of the target (add_sycl_to_target()), and the host's SYCL implementation at run
#                       time; OFX has no SYCL properties yet: the target must define OFXS_GPU_PROVISIONAL_APIS
#                       (ofxsGPUProvisional.h); on platforms other than Apple's; call supportext_add_sources() with it
#                       before supportext_gpu_kernels(); not in ALL
#   TRANSFORM3X3_GPU    ofxsTransform3x3GPU.cpp, the GPU render of Transform3x3Plugin (doc/gpu-filters.md, Section 8),
#                       with the kernels that it launches (gpu/ofxsGPUTransformNone.h, Super, Exact, Feline,
#                       MotionBlurNone, MotionBlurSuper, MotionBlurExact, MotionBlurFeline and PixelMap,
#                       gpu/ofxsGPUBasics.h) embedded by supportext_gpu_kernels() as ofxsTransform3x3Kernels and
#                       ofxsTransform3x3Kernels<kernel> (+ TRANSFORM3X3, GPU): Transform3x3Plugin
#                       then renders on the GPU, its source registering the render when the binary is loaded, so
#                       that TRANSFORM3X3 may come from the objects of supportext_object_library() (which refuses
#                       this component itself: it sets up its target's GPU backends and kernels); defines
#                       OFXS_TRANSFORM3X3_GPU for the target's own sources; not for a STATIC library, whose
#                       registering object the linker would leave out; give GPU_CUDA, GPU_HIP and GPU_SYCL in the
#                       same supportext_add_sources() call or an earlier one; not in ALL
# Options:
#   ALL     every component above but those said not to be in it, plus OPENGL (not OSMESA); GRAINFIT downloads pocketfft
#           unless -DSUPPORTEXT_POCKETFFT=<path> gives it (offline builds)
#   OPENGL  the OpenGL loader: glad/glad.cpp ofxsOGLUtilities.cpp, plus EGL, which
#           ofxsOGLUtilities uses on Linux and the BSDs (Wayland)
#   EGL     same as COMPONENTS EGL
#   OSMESA  ofxsOGLFunctions_mesa.cpp (the GL_CPU function table), and HAVE_OSMESA
#           (a PRIVATE definition of the whole <target>, which the plug-in's own
#           sources see too), and links <target> with the imported target
#           OSMesa::OSMesa. The consumer must define OSMesa::OSMesa (include
#           directories, the OSMesa library, and its dependencies, e.g. a mangled
#           OSMesa and LLVM, see openfx-misc's Shadertoy); it is an error if it
#           does not exist.
#
# supportext_gpu_kernels(<target> <name> SOURCES <kernel source>... [INCLUDE_DIRECTORIES <dir>...]) embeds the kernel
# sources, concatenated in order, in <target> as the OFX::GPUKernelSource OFX::GPUKernels::<name> (a C++ identifier;
# declare it with OFXS_GPU_DECLARE_KERNELS(<name>) of ofxsGPU.h): their #include "file" lines are inlined at build
# time from the include directories, then SupportExt's gpu/, and the text and the binaries below are compressed
# (cmake/SupportExtGPUKernels.cmake, doc/gpu-layer.md Section 5), which needs CMake 3.19 or later. <target> also needs
# the component GPU. With the component GPU_CUDA, clang also compiles them into PTX
# (SUPPORTEXT_CUDA_PTX_ARCHITECTURE, one compute capability, 50 by default, at most 90: the PTX must be of ISA 8.0 or
# older, which every driver that the layer supports loads; SUPPORTEXT_CUDA_CLANG_FLAGS adds options to both of clang's
# commands, LLVM libc's and the kernels', never fast math), or, with SUPPORTEXT_USE_NVCC, nvcc into a fat binary (SUPPORTEXT_CUDA_ARCHITECTURES, a list of compute
# capabilities such as 75;86: machine code for each, and PTX for the last; its default depends on nvcc's version;
# SUPPORTEXT_NVCC_FLAGS adds options, never fast math).
#
# Sharing the objects of components between plug-ins: a component whose sources take long to compile
# (TRANSFORM3X3) can be compiled once for several plug-in targets of a project, as an OBJECT library:
#
#   supportext_object_library(<name> LIKE <plug-in target> COMPONENTS <name>...)
#   supportext_add_sources(<plug-in target> OBJECTS <name> COMPONENTS ...)   # for each plug-in target
#
# supportext_object_library() creates the OBJECT library <name> with the sources of those components (and of their
# dependencies), compiled as <plug-in target>'s own sources are: with its compile definitions, compile options, compile
# features and include directories (read at generate time, so that the ones added later count too), its C++ standard,
# its symbol visibility and its MSVC runtime library (read now: set them before the call; openfx's add_ofx_plugin()
# does), and position-independent code. Call it in <plug-in target>'s directory, after its directory-level settings:
# from another directory, the library would also get that directory's compile definitions, options and include
# directories. OBJECTS <name> links <name>'s objects into <target> instead of compiling those components again: a later
# COMPONENTS that lists one of them adds no source, and one that <target> already compiles is an error (its symbols
# would be defined twice). GRAINFIT, OPENMP, OSMESA, the GPU backends (GPU, GPU_REFERENCE, GPU_CUDA, GPU_HIP,
# GPU_SYCL) and TRANSFORM3X3_GPU can't be shared: they also set up the target that compiles them (ALL includes two of
# them); GPU_DECISION can, and so can TRANSFORM3X3 for targets with and without TRANSFORM3X3_GPU:
#
#   supportext_object_library(T3x3 LIKE Misc COMPONENTS TRANSFORM3X3)
#   supportext_add_sources(Misc OBJECTS T3x3 COMPONENTS THREADS TRANSFORM3X3 TRANSFORM3X3_GPU)  # renders on the GPU
#   supportext_add_sources(Test OBJECTS T3x3 COMPONENTS THREADS TRANSFORM3X3)                   # on the CPU only
#
# <target> must be a MODULE, a SHARED library or an executable. Every
# target that links the objects must be compiled with the same definitions that change class layouts, and the same ABI
# options (-std, RTTI, exceptions), as <plug-in target> (the One Definition Rule, above): nothing checks it. Plug-in
# targets of add_ofx_plugin() with the same openfx are, unless one of them adds or removes such a definition or option
# itself.
#
# Linking:
# - the components that call OpenGL (TEXT, the overlays and interacts, OPENGL,
#   OGL_FUNCTIONS) link OpenGL::GL (find_package(OpenGL));
# - glad, EGL and PIN_LIBRARY (and so OPENMP) link ${CMAKE_DL_LIBS}, THREADS links Threads::Threads;
# - if the target openfx::Support exists when supportext_add_sources() is called
#   (openfx's CMake: add_subdirectory(openfx) or find_package(openfx) before the
#   call), <target> is linked with it, which also brings the openfx include
#   directories and OFX_* definitions; otherwise the consumer must compile the
#   openfx Support library and set its include directories itself.
# Links are added to the LINK_LIBRARIES target property (and, for STATIC and OBJECT
# libraries, as $<LINK_ONLY:...> to INTERFACE_LINK_LIBRARIES so that they reach the
# final link), so this works whichever target_link_libraries signature (plain or
# PRIVATE/PUBLIC) the consumer uses, and a library the consumer already linked
# (e.g. openfx::Support) is not added twice.
#
# Calling supportext_add_sources() several times for the same target is fine: each
# source is added once. It can also be called from another directory than the
# target's: the imported targets it links (OpenGL::GL, Threads::Threads, OSMesa::OSMesa,
# openfx::Support) must then be visible from the target's directory. Those the helper
# finds itself are made global. With CMake 3.21 or later, so are those the consumer
# created in the calling directory (e.g. with find_package), with the other imported
# targets of their namespace (their export set); an ALIAS of one is linked by its
# aliased name. An imported target created in a third directory that the target's
# directory cannot see is reported by CMake at generate time.
#
# pocketfft: supportext_pocketfft(<target> [MULTITHREADING | NO_MULTITHREADING]) gives <target> the
# header-only C++ FFT pocketfft_hdronly.h of https://github.com/mreineck/pocketfft (BSD-3-Clause), at
# the commit pinned in cmake/pocketfft.cmake, with the patches of cmake/pocketfft-patches/, for any
# consumer (GRAINFIT calls it with NO_MULTITHREADING). The header is downloaded at configure time
# into ${CMAKE_BINARY_DIR}/pocketfft/include (network needed: from GitHub, else from a mirror, with
# retries, see supportext_download() below), or copied from the cache variable
# SUPPORTEXT_POCKETFFT (offline builds: the unpatched header at the pinned commit); either is checked
# against the pinned SHA-256 before it is patched. <target> gets that directory as a SYSTEM include
# directory (#include "pocketfft_hdronly.h"), also in the global property
# SUPPORTEXT_POCKETFFT_INCLUDE_DIR. Threads: NO_MULTITHREADING defines POCKETFFT_NO_MULTITHREADING on
# <target> (no thread pool), the default: a plug-in must unload cleanly, and on Windows FreeLibrary
# would join the pool's threads under the loader lock. MULTITHREADING links Threads::Threads instead,
# for the pool that pocketfft's nthreads arguments use (openfx-gmic's G'MIC uses it). A target has one
# configuration: asking for the other one is an error.
# The licence notice, which binary distributions must reproduce, is written to
# ${CMAKE_BINARY_DIR}/pocketfft/LICENSE_pocketfft.txt, also in the global property
# SUPPORTEXT_POCKETFFT_LICENCE.
# The corresponding source, for the archives that come with binary distributions: the global
# property SUPPORTEXT_POCKETFFT_SOURCE is the line
#   pocketfft/<commit>/pocketfft_hdronly.h<TAB><sha256><TAB><url>
# of Natron's tools/license/source-archive.sh collect -f: a name (the path on Natron's source
# mirror, the same in every repository), the SHA-256 and the URL of the unpatched header at the
# pinned commit. The patches of cmake/pocketfft-patches/ are in SupportExt's own source. It is set
# when this file is included (empty before), whether or not a target uses pocketfft: list it only
# for the bundles that ship pocketfft (the targets that have SUPPORTEXT_POCKETFFT_THREADS, below).
# A cmake -P script that includes cmake/pocketfft.cmake can read it too. The pin's variables,
# SUPPORTEXT_POCKETFFT_COMMIT and SUPPORTEXT_POCKETFFT_SHA256, are internal: read the property.
# Which targets use pocketfft: every target that supportext_pocketfft() gave it, directly or through
# a component (GRAINFIT), has the target property SUPPORTEXT_POCKETFFT_THREADS (ON with
# MULTITHREADING, OFF without), set when the function returns; other targets don't have it. It is a
# public property, which keeps its name and meaning: consumers may query it to know whether a target
# ships pocketfft's code, and so needs its licence notice, with
#   get_property(<var> TARGET <target> PROPERTY SUPPORTEXT_POCKETFFT_THREADS SET)
#
# Downloads: supportext_download(URLS <url>... FILE <file> SHA256 <sha256> [NAME <what>]
# [BYPASS <how to do without the download>]), of cmake/SupportExtDownload.cmake (included here, and
# includable on its own, also by a cmake -P script), fetches a file of known SHA-256, trying each URL
# in turn and retrying after waits of about 2 minutes in total (each download stops after 120 s), and
# logs each failure with its curl error and the server's HTTP status, for downloads that a server's
# transient refusals must not fail; supportext_pocketfft() uses it. That file's header documents it.
#
# If a source tree contains several copies of SupportExt (e.g. openfx-arena's
# SupportExt and OpenFX-IO/SupportExt), the first one included is used by every
# supportext_add_sources() call.

if(CMAKE_VERSION VERSION_LESS 3.16)
  message(FATAL_ERROR "SupportExt.cmake needs CMake 3.16 or later")
endif()

# the SupportExt directory (the first SupportExt included wins)
get_property(_supportext_dir_set GLOBAL PROPERTY SUPPORTEXT_DIR SET)
if(NOT _supportext_dir_set)
  get_filename_component(_supportext_dir "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
  set_property(GLOBAL PROPERTY SUPPORTEXT_DIR "${_supportext_dir}")
  unset(_supportext_dir)
endif()
unset(_supportext_dir_set)

if(COMMAND supportext_add_sources)
  return()
endif()

# The functions below use if(IN_LIST) (policy CMP0057) and keep the policy settings in
# force where they are defined: use CMake 3.16+ policies here, whatever the consumer's
# cmake_minimum_required (tests/cmake/regression/oldpolicy checks a 3.1 consumer). Note that the
# helper's own find_package(OpenGL) then uses CMP0072 NEW (GLVND on Linux).
cmake_policy(PUSH)
cmake_policy(VERSION 3.16...3.31)

include("${CMAKE_CURRENT_LIST_DIR}/pocketfft.cmake")

# supportext_pocketfft(<target> [MULTITHREADING | NO_MULTITHREADING]) (see above): pocketfft for <target>.
function(supportext_pocketfft TARGET)
  cmake_parse_arguments(_arg "MULTITHREADING;NO_MULTITHREADING" "" "" ${ARGN})
  if(_arg_UNPARSED_ARGUMENTS OR (_arg_MULTITHREADING AND _arg_NO_MULTITHREADING))
    message(FATAL_ERROR "usage: supportext_pocketfft(<target> [MULTITHREADING | NO_MULTITHREADING])")
  endif()
  if(NOT TARGET ${TARGET})
    message(FATAL_ERROR "supportext_pocketfft: ${TARGET} is not a target")
  endif()
  if(_arg_MULTITHREADING)
    set(_threads ON)
  else()
    set(_threads OFF)
  endif()
  # one configuration per target: the header's inline functions differ between the two
  get_property(_set TARGET ${TARGET} PROPERTY SUPPORTEXT_POCKETFFT_THREADS SET)
  if(_set)
    get_property(_old TARGET ${TARGET} PROPERTY SUPPORTEXT_POCKETFFT_THREADS)
    if(NOT _old STREQUAL _threads)
      message(FATAL_ERROR "supportext_pocketfft: ${TARGET} already uses pocketfft with MULTITHREADING ${_old}, "
        "not ${_threads} (the default and GRAINFIT use NO_MULTITHREADING)")
    endif()
    return()
  endif()
  set_property(TARGET ${TARGET} PROPERTY SUPPORTEXT_POCKETFFT_THREADS ${_threads})
  get_property(_supportext GLOBAL PROPERTY SUPPORTEXT_DIR)
  get_property(_pin GLOBAL PROPERTY _SUPPORTEXT_POCKETFFT_PIN)
  list(GET _pin 0 _commit)
  set(SUPPORTEXT_POCKETFFT "" CACHE FILEPATH
    "pocketfft_hdronly.h at commit ${_commit}, unpatched (empty: downloaded at configure time)")
  set(_out "${CMAKE_BINARY_DIR}/pocketfft")
  _supportext_pocketfft_fetch("${_out}" "${SUPPORTEXT_POCKETFFT}" "${_supportext}/cmake/pocketfft-patches")
  set_property(GLOBAL PROPERTY SUPPORTEXT_POCKETFFT_INCLUDE_DIR "${_out}/include")
  set_property(GLOBAL PROPERTY SUPPORTEXT_POCKETFFT_LICENCE "${_out}/LICENSE_pocketfft.txt")
  target_include_directories(${TARGET} SYSTEM PRIVATE "${_out}/include")
  if(_threads)
    find_package(Threads REQUIRED)
    _supportext_link(${TARGET} Threads::Threads)
  else()
    target_compile_definitions(${TARGET} PRIVATE POCKETFFT_NO_MULTITHREADING)
  endif()
endfunction()

# Add <item> to the link libraries of <target>, once, without using
# target_link_libraries (whose plain and keyword signatures cannot be mixed).
function(_supportext_link TARGET ITEM)
  if(NOT ITEM)
    return()
  endif()
  # A non-global imported target is visible in the directory that created it and in
  # the subdirectories added after it. If the consumer created ITEM (e.g. with
  # find_package) in the calling directory and TARGET is defined in another directory,
  # TARGET's directory may not see it: make it global, which only the creating
  # directory may do (and is harmless if it was visible). This needs the
  # IMPORTED_TARGETS directory property (CMake 3.21); otherwise, and for an ITEM created
  # in a third directory that TARGET's directory cannot see, CMake reports the missing
  # target at generate time. An ALIAS of a non-global imported target is local too: link
  # the aliased target instead.
  if(TARGET ${ITEM} AND NOT CMAKE_VERSION VERSION_LESS 3.21)
    get_property(_real TARGET ${ITEM} PROPERTY ALIASED_TARGET)
    if(NOT _real)
      set(_real "${ITEM}")
    endif()
    get_property(_imported TARGET ${_real} PROPERTY IMPORTED)
    get_property(_global TARGET ${_real} PROPERTY IMPORTED_GLOBAL)
    get_property(_here DIRECTORY PROPERTY IMPORTED_TARGETS)
    # BINARY_DIR, not SOURCE_DIR: a source directory may be added twice
    get_property(_tdir TARGET ${TARGET} PROPERTY BINARY_DIR)
    if(_imported AND NOT _global)
      # the ALIAS is local to the directory that created it, the aliased target may not be
      set(ITEM "${_real}")
    endif()
    if(_imported AND NOT _global AND _real IN_LIST _here
       AND NOT _tdir STREQUAL CMAKE_CURRENT_BINARY_DIR)
      set_property(TARGET ${_real} PROPERTY IMPORTED_GLOBAL TRUE)
      # A package's exported targets (e.g. openfx::Api, openfx::HostSupport and
      # openfx::Support) form one export set: if only some were global, a later
      # find_package() of that package in another directory would fail with "Some (but
      # not all) targets in this export set were already defined". Promote the other
      # imported targets of the calling directory with the same namespace too (an export
      # set installed without a NAMESPACE is not detected).
      if(_real MATCHES "^([^:]+)::")
        set(_ns "${CMAKE_MATCH_1}::")
        foreach(_t ${_here})
          string(FIND "${_t}" "${_ns}" _pos)
          if(_pos EQUAL 0)
            get_property(_g TARGET ${_t} PROPERTY IMPORTED_GLOBAL)
            if(NOT _g)
              set_property(TARGET ${_t} PROPERTY IMPORTED_GLOBAL TRUE)
            endif()
          endif()
        endforeach()
      endif()
    endif()
  endif()
  get_property(_libs TARGET ${TARGET} PROPERTY LINK_LIBRARIES)
  if(NOT ITEM IN_LIST _libs)
    set_property(TARGET ${TARGET} APPEND PROPERTY LINK_LIBRARIES "${ITEM}")
  endif()
  get_property(_type TARGET ${TARGET} PROPERTY TYPE)
  if(_type STREQUAL "STATIC_LIBRARY" OR _type STREQUAL "OBJECT_LIBRARY")
    get_property(_ilibs TARGET ${TARGET} PROPERTY INTERFACE_LINK_LIBRARIES)
    if(NOT "$<LINK_ONLY:${ITEM}>" IN_LIST _ilibs AND NOT ITEM IN_LIST _ilibs)
      set_property(TARGET ${TARGET} APPEND PROPERTY INTERFACE_LINK_LIBRARIES "$<LINK_ONLY:${ITEM}>")
    endif()
  endif()
endfunction()

# find_package() creates imported targets visible only in the current directory and
# below: make them global so that a target defined in another directory can use them.
macro(_supportext_find_global PACKAGE IMPORTED)
  if(NOT TARGET ${IMPORTED})
    find_package(${PACKAGE} REQUIRED)
    get_property(_supportext_global TARGET ${IMPORTED} PROPERTY IMPORTED_GLOBAL)
    if(NOT _supportext_global)
      set_property(TARGET ${IMPORTED} PROPERTY IMPORTED_GLOBAL TRUE)
    endif()
    unset(_supportext_global)
  endif()
endmacro()

function(supportext_add_sources TARGET)
  if(NOT TARGET ${TARGET})
    message(FATAL_ERROR "supportext_add_sources: ${TARGET} is not a target")
  endif()
  get_property(_dir GLOBAL PROPERTY SUPPORTEXT_DIR)
  # The arguments are ALL, the options OPENGL, OSMESA and EGL, and component names,
  # in any order: COMPONENTS is optional, and the options are accepted inside the
  # COMPONENTS list too (cmake_parse_arguments would end the list at them).
  set(SX_ALL OFF)
  set(SX_OSMESA OFF)
  set(_todo "")
  set(_objects "")
  set(_next_is_object OFF)
  foreach(_a ${ARGN})
    if(_next_is_object)
      # a target name, kept as it is
      list(APPEND _objects "${_a}")
      set(_next_is_object OFF)
      continue()
    endif()
    string(TOUPPER "${_a}" _a)
    if(_a STREQUAL "OBJECTS")
      set(_next_is_object ON)
    elseif(_a STREQUAL "COMPONENTS")
      continue()
    elseif(_a STREQUAL "ALL")
      set(SX_ALL ON)
    else()
      if(_a STREQUAL "OSMESA")
        set(SX_OSMESA ON)
      endif()
      list(APPEND _todo ${_a})
    endif()
  endforeach()

  # component -> sources (relative to the SupportExt directory) and dependencies.
  # These are function variables, so the function works from any directory
  # (see above for the imported targets it links).
  set(_components THREADS FILEOPEN LUT MULTIPLANE SHUTTER GPU_DECISION TRANSFORM3X3 TEXT OVERLAY
      POSITION_INTERACT TRANSFORM_INTERACT RECTANGLE_INTERACT GENERATOR RAMP TRACKING
      OGL_FUNCTIONS EGL PIN_LIBRARY OPENMP GRAINFIT)
  set(_internal GLAD OPENGL OSMESA)
  # components that ALL leaves out
  set(_optional OGL_RENDER GPU GPU_REFERENCE GPU_CUDA GPU_HIP GPU_SYCL TRANSFORM3X3_GPU)
  set(_THREADS_SOURCES            ofxsThreadSuite.cpp)
  set(_FILEOPEN_SOURCES           ofxsFileOpen.cpp)
  set(_LUT_SOURCES                ofxsLut.cpp)
  set(_MULTIPLANE_SOURCES         ofxsMultiPlane.cpp ofxsMaskFromInput.cpp)
  set(_SHUTTER_SOURCES            ofxsShutter.cpp)
  set(_TRANSFORM3X3_SOURCES       ofxsTransform3x3.cpp ofxsTransform3x3Describe.cpp ofxsTransform3x3Render1.cpp
                                  ofxsTransform3x3Render2.cpp ofxsTransform3x3Render3.cpp ofxsTransform3x3Render4.cpp
                                  ofxsTransform3x3Placement.cpp)
  set(_GPU_DECISION_SOURCES       ofxsGPUDecision.cpp)
  set(_TRANSFORM3X3_DEPENDS       SHUTTER GPU_DECISION)
  set(_TEXT_SOURCES               ofxsOGLTextRenderer.cpp ofxsOGLFontData.cpp)
  set(_OVERLAY_DEPENDS            TEXT)
  set(_POSITION_INTERACT_DEPENDS  OVERLAY)
  set(_TRANSFORM_INTERACT_SOURCES ofxsTransformInteract.cpp)
  set(_TRANSFORM_INTERACT_DEPENDS OVERLAY)
  set(_RECTANGLE_INTERACT_SOURCES ofxsRectangleInteract.cpp)
  set(_RECTANGLE_INTERACT_DEPENDS OVERLAY)
  set(_GENERATOR_SOURCES          ofxsGenerator.cpp)
  set(_GENERATOR_DEPENDS          RECTANGLE_INTERACT)
  set(_RAMP_SOURCES               ofxsRamp.cpp)
  set(_RAMP_DEPENDS               OVERLAY)
  set(_TRACKING_SOURCES           ofxsTracking.cpp)
  set(_TRACKING_DEPENDS           OVERLAY)
  set(_GLAD_SOURCES               glad/glad.cpp)
  set(_OGL_FUNCTIONS_SOURCES      ofxsOGLFunctions_gl.cpp)
  set(_OGL_FUNCTIONS_DEPENDS      GLAD)
  set(_OPENGL_SOURCES             ofxsOGLUtilities.cpp)
  set(_OPENGL_DEPENDS             GLAD EGL)
  set(_EGL_SOURCES                glad/gladegl.cpp)
  set(_OSMESA_SOURCES             ofxsOGLFunctions_mesa.cpp)
  set(_OGL_RENDER_SOURCES         ofxsOGLRender.cpp)
  set(_OGL_RENDER_DEPENDS         OPENGL)
  set(_PIN_LIBRARY_SOURCES        ofxsPinLibrary.cpp)
  set(_OPENMP_SOURCES             ofxsOpenMP.cpp)
  set(_OPENMP_DEPENDS             PIN_LIBRARY)
  set(_GRAINFIT_SOURCES           ofxsGrainFit.cpp)
  if(APPLE)
    set(_GPU_SOURCES              ofxsGPU.cpp ofxsGPUKernelSource.cpp ofxsGPUMetal.cpp)
  else()
    set(_GPU_SOURCES              ofxsGPU.cpp ofxsGPUKernelSource.cpp ofxsGPUOpenCL.cpp)
  endif()
  set(_GPU_CUDA_SOURCES           ofxsGPUCUDA.cpp)
  set(_GPU_CUDA_DEPENDS           GPU)
  set(_GPU_HIP_SOURCES            ofxsGPUHIP.cpp)
  set(_GPU_HIP_DEPENDS            GPU)
  set(_GPU_SYCL_SOURCES           ofxsGPUSYCL.cpp)
  set(_GPU_SYCL_DEPENDS           GPU)
  set(_TRANSFORM3X3_GPU_SOURCES   ofxsTransform3x3GPU.cpp)
  set(_TRANSFORM3X3_GPU_DEPENDS   TRANSFORM3X3 GPU)
  # components that call OpenGL, or use dlopen (glad, EGL)
  set(_gl_components TEXT OVERLAY POSITION_INTERACT TRANSFORM_INTERACT RECTANGLE_INTERACT
      GENERATOR RAMP TRACKING GLAD OGL_FUNCTIONS OPENGL)
  set(_dl_components GLAD EGL PIN_LIBRARY GPU GPU_CUDA GPU_HIP)

  if(SX_ALL)
    list(APPEND _todo ${_components} OPENGL)
  endif()

  # resolve the dependencies
  set(_done "")
  while(NOT "${_todo}" STREQUAL "")
    list(GET _todo 0 _c)
    list(REMOVE_AT _todo 0)
    string(TOUPPER "${_c}" _c)
    if(NOT _c IN_LIST _components AND NOT _c IN_LIST _internal AND NOT _c IN_LIST _optional)
      message(FATAL_ERROR "supportext_add_sources(${TARGET}): unknown component or option ${_c} "
        "(components: ${_components} ${_optional}; options: ALL OPENGL EGL OSMESA)")
    endif()
    if(NOT _c IN_LIST _done)
      list(APPEND _done ${_c})
      list(APPEND _todo ${_${_c}_DEPENDS})
    endif()
  endwhile()

  if(_next_is_object)
    message(FATAL_ERROR "supportext_add_sources(${TARGET}): OBJECTS needs the name of an object library")
  endif()
  # the objects of supportext_object_library(): linked, and their components counted as added, so that no source of
  # theirs is added below
  foreach(_o ${_objects})
    _supportext_link_objects(${TARGET} ${_o})
  endforeach()

  # sources, once per target
  get_property(_added TARGET ${TARGET} PROPERTY SUPPORTEXT_COMPONENTS)
  set(_sources "")
  set(_need_gl OFF)
  set(_need_dl OFF)
  foreach(_c ${_done})
    if(NOT _c IN_LIST _added)
      foreach(_s ${_${_c}_SOURCES})
        list(APPEND _sources "${_dir}/${_s}")
      endforeach()
      set_property(TARGET ${TARGET} APPEND PROPERTY SUPPORTEXT_COMPONENTS ${_c})
    endif()
    if(_c IN_LIST _gl_components)
      set(_need_gl ON)
    endif()
    if(_c IN_LIST _dl_components)
      set(_need_dl ON)
    endif()
  endforeach()
  if(_sources)
    target_sources(${TARGET} PRIVATE ${_sources})
  endif()
  # ofxsTransform3x3Render<n>.cpp instantiate the render for every depth, filter and Clamp:
  # with MSVC, more sections than the COFF object format allows without /bigobj (C1128), and MinGW GCC
  # needs -Wa,-mbig-obj likewise (as openfx's add_ofx_plugin does). Once per target, on the target (its
  # other sources only get a larger object format), so that it also applies when the target is defined
  # in another directory.
  if("TRANSFORM3X3" IN_LIST _done AND NOT "TRANSFORM3X3" IN_LIST _added)
    target_compile_options(${TARGET} PRIVATE
      $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CXX_COMPILER_ID:MSVC>>:/bigobj>
      $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CXX_COMPILER_ID:GNU>,$<PLATFORM_ID:Windows>>:-Wa,-mbig-obj>)
  endif()

  if("GRAINFIT" IN_LIST _done AND NOT "GRAINFIT" IN_LIST _added)
    # the analysis needs no thread, and the plug-ins stay unloadable on every platform
    supportext_pocketfft(${TARGET} NO_MULTITHREADING)
  endif()

  if("OGL_RENDER" IN_LIST _done AND APPLE)
    _supportext_link(${TARGET} "-framework IOSurface")
    _supportext_link(${TARGET} "-framework CoreFoundation")
  endif()

  if("GPU" IN_LIST _done AND NOT "GPU" IN_LIST _added AND APPLE)
    # ofxsGPUMetal.cpp: Metal's classes, NSAutoreleasePool, CFRetain and CFString, and objc_msgSend
    _supportext_link(${TARGET} "-framework Metal")
    _supportext_link(${TARGET} "-framework Foundation")
    _supportext_link(${TARGET} "-framework CoreFoundation")
    _supportext_link(${TARGET} "-lobjc")
  endif()

  if("GPU_CUDA" IN_LIST _done AND NOT "GPU_CUDA" IN_LIST _added)
    if(APPLE)
      message(FATAL_ERROR "supportext_add_sources(${TARGET} GPU_CUDA): CUDA is not built on Apple's platforms")
    endif()
    get_property(_embedded TARGET ${TARGET} PROPERTY SUPPORTEXT_GPU_KERNELS)
    if(_embedded)
      message(FATAL_ERROR "supportext_add_sources(${TARGET} GPU_CUDA): call it before supportext_gpu_kernels(), "
        "which then compiles the kernels for CUDA (already embedded: ${_embedded})")
    endif()
    _supportext_cuda_compiler(_found REQUIRED)
    target_compile_definitions(${TARGET} PRIVATE OFXS_GPU_HAVE_CUDA=1)
  endif()

  if("GPU_HIP" IN_LIST _done AND NOT "GPU_HIP" IN_LIST _added)
    if(APPLE)
      message(FATAL_ERROR "supportext_add_sources(${TARGET} GPU_HIP): HIP is not built on Apple's platforms")
    endif()
    get_property(_embedded TARGET ${TARGET} PROPERTY SUPPORTEXT_GPU_KERNELS)
    if(_embedded)
      message(FATAL_ERROR "supportext_add_sources(${TARGET} GPU_HIP): call it before supportext_gpu_kernels(), "
        "which then compiles the kernels for HIP (already embedded: ${_embedded})")
    endif()
    _supportext_hip()
    # HIP has no OFX properties yet: the backend uses the draft names of ofxsGPUProvisional.h (doc/gpu-layer.md,
    # Section 6.6), which the consumer enables itself with OFXS_GPU_PROVISIONAL_APIS (no SupportExt option sets it)
    target_compile_definitions(${TARGET} PRIVATE OFXS_GPU_HAVE_HIP=1)
  endif()

  if("GPU_SYCL" IN_LIST _done AND NOT "GPU_SYCL" IN_LIST _added)
    if(APPLE)
      message(FATAL_ERROR "supportext_add_sources(${TARGET} GPU_SYCL): SYCL is not built on Apple's platforms")
    endif()
    get_property(_embedded TARGET ${TARGET} PROPERTY SUPPORTEXT_GPU_KERNELS)
    if(_embedded)
      message(FATAL_ERROR "supportext_add_sources(${TARGET} GPU_SYCL): call it before supportext_gpu_kernels(), "
        "which then compiles the kernels for SYCL (already embedded: ${_embedded})")
    endif()
    find_package(AdaptiveCpp CONFIG REQUIRED)
    # acpp compiles and links the whole target (AdaptiveCpp sets the launch rules per target): once per target; the
    # kernels' sources, added later by supportext_gpu_kernels(), get the dependency on acpp's options there
    add_sycl_to_target(TARGET ${TARGET} SOURCES "${_dir}/ofxsGPUSYCL.cpp")
    set_property(GLOBAL PROPERTY SUPPORTEXT_SYCL_OBJECT_DEPENDS "${ACPP_EXTRA_OBJECT_DEPENDS}")
    # SYCL has no OFX properties yet: the backend uses the draft names of ofxsGPUProvisional.h (doc/gpu-layer.md,
    # Section 6.7), which the consumer enables itself with OFXS_GPU_PROVISIONAL_APIS (no SupportExt option sets it)
    target_compile_definitions(${TARGET} PRIVATE OFXS_GPU_HAVE_SYCL=1)
  endif()

  if("TRANSFORM3X3_GPU" IN_LIST _done AND NOT "TRANSFORM3X3_GPU" IN_LIST _added)
    # ofxsTransform3x3GPU.cpp registers the render when the binary is loaded, and nothing refers to its object: a static
    # library's link would leave it out, and Transform3x3Plugin would refuse every GPU render
    get_property(_type TARGET ${TARGET} PROPERTY TYPE)
    if(_type STREQUAL "STATIC_LIBRARY")
      message(FATAL_ERROR "supportext_add_sources(${TARGET} TRANSFORM3X3_GPU): ${TARGET} is a STATIC_LIBRARY, whose "
        "link would leave out the object that registers the GPU render: give TRANSFORM3X3_GPU to the plug-in target")
    endif()
    # after the backends above, whose compilers supportext_gpu_kernels() needs
    target_compile_definitions(${TARGET} PRIVATE OFXS_TRANSFORM3X3_GPU=1)
    # the kernels that the render launches (ofxsTransform3x3GPU.cpp), not Rows' (gpu/ofxsGPUTransformRows.h), each
    # in a program of its own, which a render builds only if it launches the kernel, but the small ones, which share
    # ofxsTransform3x3Kernels (doc/gpu-filters.md, Section 7.4)
    set(_k "${_dir}/gpu/ofxsGPUTransform")
    supportext_gpu_kernels(${TARGET} ofxsTransform3x3Kernels
                           SOURCES "${_k}None.h" "${_k}PixelMap.h" "${_dir}/gpu/ofxsGPUBasics.h")
    foreach(_kernel Super Exact Feline MotionBlurNone MotionBlurSuper MotionBlurExact MotionBlurFeline)
      supportext_gpu_kernels(${TARGET} ofxsTransform3x3Kernels${_kernel} SOURCES "${_k}${_kernel}.h")
    endforeach()
  endif()

  if("GPU_REFERENCE" IN_LIST _done AND NOT "GPU_REFERENCE" IN_LIST _added)
    target_include_directories(${TARGET} PRIVATE "${_dir}/gpu")
    target_compile_definitions(${TARGET} PRIVATE OFXS_GPU_BACKEND_CPP=1)
  endif()

  # include directories, once per target
  get_property(_setup TARGET ${TARGET} PROPERTY SUPPORTEXT_SETUP)
  if(NOT _setup)
    set_property(TARGET ${TARGET} PROPERTY SUPPORTEXT_SETUP ON)
    target_include_directories(${TARGET} PRIVATE "${_dir}" "${_dir}/glad")
  endif()

  # libraries (each is added once, see _supportext_link)
  if(TARGET openfx::Support)
    _supportext_link(${TARGET} openfx::Support)
  endif()
  if(SX_OSMESA)
    if(NOT TARGET OSMesa::OSMesa)
      message(FATAL_ERROR "supportext_add_sources(${TARGET} OSMESA): define the imported target "
        "OSMesa::OSMesa first (OSMesa include directories and libraries)")
    endif()
    target_compile_definitions(${TARGET} PRIVATE HAVE_OSMESA)
    _supportext_link(${TARGET} OSMesa::OSMesa)
  endif()
  if(_need_gl)
    _supportext_find_global(OpenGL OpenGL::GL)
    _supportext_link(${TARGET} OpenGL::GL)
  endif()
  if(_need_dl)
    foreach(_l ${CMAKE_DL_LIBS})
      _supportext_link(${TARGET} ${_l})
    endforeach()
  endif()
  if("THREADS" IN_LIST _done)
    set(THREADS_PREFER_PTHREAD_FLAG ON)
    _supportext_find_global(Threads Threads::Threads)
    _supportext_link(${TARGET} Threads::Threads)
  endif()
endfunction()

# supportext_object_library(<name> LIKE <plug-in target> COMPONENTS <name>...) (see above): the components' sources,
# compiled once as <plug-in target>'s, in the OBJECT library <name>
function(supportext_object_library NAME)
  cmake_parse_arguments(PARSE_ARGV 1 _arg "" "LIKE" "COMPONENTS")
  if(_arg_UNPARSED_ARGUMENTS OR NOT _arg_LIKE OR NOT _arg_COMPONENTS)
    message(FATAL_ERROR "usage: supportext_object_library(<name> LIKE <plug-in target> COMPONENTS <name>...)")
  endif()
  if(NOT TARGET ${_arg_LIKE})
    message(FATAL_ERROR "supportext_object_library(${NAME}): ${_arg_LIKE} is not a target")
  endif()
  # the components that also set up the target that compiles them (pocketfft's download and include directory,
  # OpenMP's flags, HAVE_OSMESA, the GPU backends' compilers and definitions), refused before any of that setup runs
  set(_refused GRAINFIT OPENMP OSMESA GPU GPU_REFERENCE GPU_CUDA GPU_HIP GPU_SYCL TRANSFORM3X3_GPU)
  foreach(_c ${_arg_COMPONENTS})
    string(TOUPPER "${_c}" _c)
    if(_c STREQUAL "ALL")
      message(FATAL_ERROR "supportext_object_library(${NAME}): ALL includes GRAINFIT and OPENMP, which can't be "
        "shared: list the components")
    elseif(_c IN_LIST _refused)
      message(FATAL_ERROR "supportext_object_library(${NAME}): the component ${_c} can't be shared: give it to each "
        "target with supportext_add_sources()")
    endif()
  endforeach()
  add_library(${NAME} OBJECT)
  # the properties that add_ofx_plugin() sets when it creates the target
  foreach(_p CXX_STANDARD CXX_STANDARD_REQUIRED CXX_EXTENSIONS C_VISIBILITY_PRESET CXX_VISIBILITY_PRESET
             VISIBILITY_INLINES_HIDDEN MSVC_RUNTIME_LIBRARY)
    get_property(_set TARGET ${_arg_LIKE} PROPERTY ${_p} SET)
    if(_set)
      get_property(_v TARGET ${_arg_LIKE} PROPERTY ${_p})
      set_property(TARGET ${NAME} PROPERTY ${_p} "${_v}")
    endif()
  endforeach()
  # objects linked into modules and shared libraries
  set_property(TARGET ${NAME} PROPERTY POSITION_INDEPENDENT_CODE ON)
  # those of its own sources, evaluated for <plug-in target> at generate time
  target_compile_definitions(${NAME} PRIVATE "$<TARGET_PROPERTY:${_arg_LIKE},COMPILE_DEFINITIONS>")
  target_compile_options(${NAME} PRIVATE "$<TARGET_PROPERTY:${_arg_LIKE},COMPILE_OPTIONS>")
  target_include_directories(${NAME} PRIVATE "$<TARGET_PROPERTY:${_arg_LIKE},INCLUDE_DIRECTORIES>")
  target_compile_features(${NAME} PRIVATE "$<TARGET_PROPERTY:${_arg_LIKE},COMPILE_FEATURES>")
  supportext_add_sources(${NAME} COMPONENTS ${_arg_COMPONENTS})
  # a refused component that another one depends on (none today)
  get_property(_components TARGET ${NAME} PROPERTY SUPPORTEXT_COMPONENTS)
  foreach(_c ${_refused})
    if(_c IN_LIST _components)
      message(FATAL_ERROR "supportext_object_library(${NAME}): the component ${_c} can't be shared: give it to each "
        "target with supportext_add_sources()")
    endif()
  endforeach()
  set_property(TARGET ${NAME} PROPERTY SUPPORTEXT_OBJECT_LIBRARY ON)
endfunction()

# _supportext_link_objects(<target> <object library>): OBJECTS of supportext_add_sources()
function(_supportext_link_objects TARGET OBJECTS)
  if(NOT TARGET ${OBJECTS})
    message(FATAL_ERROR "supportext_add_sources(${TARGET} OBJECTS ${OBJECTS}): ${OBJECTS} is not a target")
  endif()
  get_property(_is TARGET ${OBJECTS} PROPERTY SUPPORTEXT_OBJECT_LIBRARY)
  if(NOT _is)
    message(FATAL_ERROR "supportext_add_sources(${TARGET} OBJECTS ${OBJECTS}): ${OBJECTS} is not an object library "
      "of supportext_object_library()")
  endif()
  get_property(_type TARGET ${TARGET} PROPERTY TYPE)
  if(NOT _type MATCHES "^(MODULE_LIBRARY|SHARED_LIBRARY|EXECUTABLE)$")
    # a static or object library would pass the objects on to its own consumers too
    message(FATAL_ERROR "supportext_add_sources(${TARGET} OBJECTS ${OBJECTS}): ${TARGET} is a ${_type}; OBJECTS "
      "needs a MODULE, a SHARED library or an executable")
  endif()
  get_property(_linked TARGET ${TARGET} PROPERTY SUPPORTEXT_OBJECTS)
  if(OBJECTS IN_LIST _linked)
    return()
  endif()
  get_property(_added TARGET ${TARGET} PROPERTY SUPPORTEXT_COMPONENTS)
  get_property(_components TARGET ${OBJECTS} PROPERTY SUPPORTEXT_COMPONENTS)
  foreach(_c ${_components})
    if(_c IN_LIST _added)
      message(FATAL_ERROR "supportext_add_sources(${TARGET} OBJECTS ${OBJECTS}): ${TARGET} already has the component "
        "${_c}, which ${OBJECTS} compiles: its symbols would be defined twice. Give OBJECTS in the first call.")
    endif()
  endforeach()
  set_property(TARGET ${TARGET} APPEND PROPERTY SUPPORTEXT_OBJECTS ${OBJECTS})
  set_property(TARGET ${TARGET} APPEND PROPERTY SUPPORTEXT_COMPONENTS ${_components})
  # its objects, and the libraries that they need ($<LINK_ONLY:...> in its INTERFACE_LINK_LIBRARIES)
  _supportext_link(${TARGET} ${OBJECTS})
endfunction()

# _supportext_cuda_compiler(<found> [REQUIRED]): the compiler of the CUDA kernels (component GPU_CUDA, see above):
# nvcc with SUPPORTEXT_USE_NVCC (_supportext_nvcc()), else clang (_supportext_cuda_clang()); <found> is TRUE if it is
# there; REQUIRED makes its absence an error
function(_supportext_cuda_compiler FOUND)
  set(SUPPORTEXT_USE_NVCC OFF CACHE BOOL
      "compile SupportExt's CUDA kernels, and HIP's on NVIDIA, with nvcc: for private builds only, whose binaries carry \
NVIDIA's libdevice and must not be redistributed")
  if(SUPPORTEXT_USE_NVCC)
    if(NOT "REQUIRED" IN_LIST ARGN AND NOT SUPPORTEXT_NVCC)
      find_program(SUPPORTEXT_NVCC nvcc HINTS "$ENV{CUDA_PATH}/bin" "$ENV{CUDA_HOME}/bin" /usr/local/cuda/bin
                   DOC "nvcc, for the component GPU_CUDA of SupportExt")
      if(NOT SUPPORTEXT_NVCC)
        set(${FOUND} FALSE PARENT_SCOPE)
        return()
      endif()
    endif()
    _supportext_nvcc()
  else()
    _supportext_cuda_clang(_ok ${ARGN})
    if(NOT _ok)
      set(${FOUND} FALSE PARENT_SCOPE)
      return()
    endif()
  endif()
  set(${FOUND} TRUE PARENT_SCOPE)
endfunction()

# _supportext_clang_check(<clang> <version> <why>): <version> its major version, and <why> empty if it compiles
# SupportExt's CUDA kernels (clang 18 or later, with the NVPTX target), else the reason
function(_supportext_clang_check CLANG VERSION WHY)
  set(_why "")
  set(_major 0)
  execute_process(COMMAND "${CLANG}" --version OUTPUT_VARIABLE _v ERROR_QUIET RESULT_VARIABLE _rc)
  execute_process(COMMAND "${CLANG}" -print-targets OUTPUT_VARIABLE _t ERROR_QUIET)
  if(_v MATCHES "Apple clang")
    set(_why "${CLANG} is Apple's clang, which has no NVPTX target")
  elseif(NOT _rc EQUAL 0 OR NOT _v MATCHES "clang version ([0-9]+)\\.")
    set(_why "${CLANG} --version names no clang version")
  else()
    set(_major ${CMAKE_MATCH_1})
    if(_major LESS 18)
      set(_why "${CLANG} is clang ${_major}, older than 18")
    elseif(NOT _t MATCHES "nvptx64")
      set(_why "${CLANG} has no NVPTX target (-print-targets)")
    endif()
  endif()
  set(${VERSION} ${_major} PARENT_SCOPE)
  set(${WHY} "${_why}" PARENT_SCOPE)
endfunction()

# _supportext_cuda_clang(<found> [REQUIRED]): SUPPORTEXT_CUDA_CLANG, a clang 18 or later that has the NVPTX target
# (the C++ compiler if it is one, but not clang-cl, which takes cl's options; else the newest one of clang++-22 to
# clang++-18 and clang++ on the PATH and, on Windows, clang++ in LLVM's default directory),
# SUPPORTEXT_CUDA_PTX_ARCHITECTURE and SUPPORTEXT_CUDA_CLANG_FLAGS in the cache; <found> is FALSE if there is none, an
# error with REQUIRED
function(_supportext_cuda_clang FOUND)
  set(_why "")
  if(NOT SUPPORTEXT_CUDA_CLANG)
    set(_candidates "")
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND NOT CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
      list(APPEND _candidates "${CMAKE_CXX_COMPILER}")
    endif()
    foreach(_n clang++-22 clang++-21 clang++-20 clang++-19 clang++-18 clang++)
      unset(_supportext_clang_candidate CACHE) # (a search per name; find_program() caches)
      find_program(_supportext_clang_candidate NAMES ${_n})
      if(_supportext_clang_candidate)
        list(APPEND _candidates "${_supportext_clang_candidate}")
      endif()
    endforeach()
    unset(_supportext_clang_candidate CACHE)
    # (a candidate of its own: a clang++ on the PATH that is too old would hide it from find_program())
    if(CMAKE_HOST_WIN32 AND EXISTS "$ENV{ProgramFiles}/LLVM/bin/clang++.exe")
      file(TO_CMAKE_PATH "$ENV{ProgramFiles}/LLVM/bin/clang++.exe" _c)
      list(APPEND _candidates "${_c}")
    endif()
    set(_best "")
    set(_best_version 0)
    foreach(_c ${_candidates})
      _supportext_clang_check("${_c}" _version _no)
      if(_no STREQUAL "" AND _version GREATER _best_version)
        set(_best "${_c}")
        set(_best_version ${_version})
      endif()
      if(_no STREQUAL "" AND _c STREQUAL "${CMAKE_CXX_COMPILER}")
        break() # (the C++ compiler, when it is such a clang)
      endif()
    endforeach()
    if(_best)
      set(SUPPORTEXT_CUDA_CLANG "${_best}" CACHE FILEPATH "clang, for the CUDA kernels of SupportExt")
    endif()
  endif()
  if(NOT SUPPORTEXT_CUDA_CLANG)
    set(_why "no clang 18 or later with the NVPTX target found (set SUPPORTEXT_CUDA_CLANG)")
  elseif(NOT SUPPORTEXT_CUDA_CLANG_CHECKED STREQUAL "${SUPPORTEXT_CUDA_CLANG}")
    _supportext_clang_check("${SUPPORTEXT_CUDA_CLANG}" _version _why)
    if(_why STREQUAL "")
      set(SUPPORTEXT_CUDA_CLANG_CHECKED "${SUPPORTEXT_CUDA_CLANG}" CACHE INTERNAL "the clang that was checked")
    endif()
  endif()
  if(NOT _why STREQUAL "")
    if("REQUIRED" IN_LIST ARGN)
      message(FATAL_ERROR "the component GPU_CUDA of SupportExt compiles its kernels with clang: ${_why}. "
        "nvcc (-DSUPPORTEXT_USE_NVCC=ON) is for private builds only (doc/gpu-layer.md, Section 6.5)")
    endif()
    set(${FOUND} FALSE PARENT_SCOPE)
    return()
  endif()
  # one PTX module, which the driver compiles for any later GPU: compute capability 5.0 (Maxwell) by default, the
  # oldest that the CUDA 12 drivers support; at most 9.0, so that clang emits PTX ISA 8.0 or older (Section 6.5)
  set(SUPPORTEXT_CUDA_PTX_ARCHITECTURE "50" CACHE STRING
      "the compute capability of the PTX of SupportExt's CUDA kernels built by clang (at most 90)")
  if(NOT SUPPORTEXT_CUDA_PTX_ARCHITECTURE MATCHES "^[0-9]+$" OR SUPPORTEXT_CUDA_PTX_ARCHITECTURE GREATER 90)
    message(FATAL_ERROR "SUPPORTEXT_CUDA_PTX_ARCHITECTURE is ${SUPPORTEXT_CUDA_PTX_ARCHITECTURE}: one compute "
      "capability such as 50 or 86, at most 90 (PTX ISA 8.0, the newest that a CUDA 12.0 driver loads)")
  endif()
  set(SUPPORTEXT_CUDA_CLANG_FLAGS "" CACHE STRING
      "more clang options for SupportExt's CUDA kernels and LLVM libc's math (never fast math)")
  set(${FOUND} TRUE PARENT_SCOPE)
endfunction()

# nvcc and the architectures of the component GPU_CUDA (see above): SUPPORTEXT_NVCC, SUPPORTEXT_NVCC_VERSION and
# SUPPORTEXT_CUDA_ARCHITECTURES in the cache
function(_supportext_nvcc)
  if(NOT SUPPORTEXT_USE_NVCC)
    message(FATAL_ERROR "SupportExt compiles CUDA kernels with nvcc, and HIP's on NVIDIA, only with "
      "-DSUPPORTEXT_USE_NVCC=ON, for private builds (doc/gpu-layer.md, Section 6.5)")
  endif()
  get_property(_said GLOBAL PROPERTY SUPPORTEXT_NVCC_SAID)
  if(NOT _said)
    set_property(GLOBAL PROPERTY SUPPORTEXT_NVCC_SAID TRUE)
    message(WARNING "SUPPORTEXT_USE_NVCC: nvcc links NVIDIA's CUDA device library (libdevice), code of the CUDA "
      "Toolkit under NVIDIA's licence, into SupportExt's GPU kernels: binaries built so are for private use and must "
      "not be redistributed (doc/gpu-layer.md, Section 6.5). The default, clang to PTX, contains no NVIDIA code.")
  endif()
  if(NOT SUPPORTEXT_NVCC)
    find_program(SUPPORTEXT_NVCC nvcc HINTS "$ENV{CUDA_PATH}/bin" "$ENV{CUDA_HOME}/bin" /usr/local/cuda/bin
                 DOC "nvcc, for the component GPU_CUDA of SupportExt")
  endif()
  if(NOT SUPPORTEXT_NVCC)
    message(FATAL_ERROR "the component GPU_CUDA of SupportExt needs nvcc: set SUPPORTEXT_NVCC, CUDA_PATH or the PATH")
  endif()
  if(NOT SUPPORTEXT_NVCC_VERSION)
    execute_process(COMMAND "${SUPPORTEXT_NVCC}" --version OUTPUT_VARIABLE _out RESULT_VARIABLE _rc)
    if(NOT _rc EQUAL 0 OR NOT _out MATCHES "release ([0-9]+\\.[0-9]+)")
      message(FATAL_ERROR "${SUPPORTEXT_NVCC} --version: no release number (${_rc}): ${_out}")
    endif()
    set(SUPPORTEXT_NVCC_VERSION "${CMAKE_MATCH_1}" CACHE INTERNAL "the release of SUPPORTEXT_NVCC")
  endif()
  if(NOT SUPPORTEXT_CUDA_ARCHITECTURES)
    # machine code for the GPU generations that the toolkit builds (CUDA 13 dropped those before Turing, 7.5), and PTX
    # of the last, which newer GPUs compile at load time; releases use nvcc 12.9, 13.x is a local option
    # (doc/gpu-layer.md, Section 6.5)
    if(SUPPORTEXT_NVCC_VERSION VERSION_GREATER_EQUAL 13.0)
      set(_archs 75 80 86 89 90 100 120)
    elseif(SUPPORTEXT_NVCC_VERSION VERSION_GREATER_EQUAL 12.9) # (12.9 lists compute_120 in --list-gpu-arch; 12.8 is unchecked)
      set(_archs 50 60 70 75 80 86 89 90 100 120)
    else()
      set(_archs 50 60 70 75 80 86 89 90)
    endif()
    set(SUPPORTEXT_CUDA_ARCHITECTURES "${_archs}" CACHE STRING
        "the compute capabilities of the CUDA fat binaries of SupportExt's GPU kernels (machine code for each, PTX for the last)")
  endif()
  set(SUPPORTEXT_NVCC_FLAGS "" CACHE STRING "more nvcc options for SupportExt's CUDA kernels (never fast math)")
endfunction()

# the kernel wrapper WRAPPER that nvcc, clang or hipcc compiles: the dialect of <BACKEND> (CUDA or HIP), then the
# kernel sources in namespace OFX::GPUDevice, as the C++ reference includes them in OFX::GPUReference
# (doc/gpu-layer.md, Sections 3.2 and 5), and the definitions of ARGN, a string, before them
function(_supportext_device_wrapper BACKEND NAME WRAPPER SOURCES)
  set(_w "// Generated by supportext_gpu_kernels() (cmake/SupportExt.cmake): ${NAME} for ${BACKEND}. Do not edit.\n${ARGN}")
  string(APPEND _w "#define OFXS_GPU_BACKEND_${BACKEND} 1\n#include \"ofxsGPUCompat${BACKEND}.h\"\n#include \"ofxsGPUParams.h\"\n")
  string(APPEND _w "namespace OFX {\nnamespace GPUDevice {\n")
  foreach(_s ${SOURCES})
    string(APPEND _w "#include \"${_s}\"\n")
  endforeach()
  string(APPEND _w "} // namespace GPUDevice\n} // namespace OFX\n")
  file(GENERATE OUTPUT "${WRAPPER}" CONTENT "${_w}")
endfunction()
# depfile arguments of a kernel compile (Ninja), or every file that an include may name (other generators)
macro(_supportext_device_depends OUT DIRS GPU_DIR)
  set(_depfile "")
  set(_depargs "")
  set(_depends ${SOURCES})
  if(CMAKE_GENERATOR MATCHES "Ninja")
    set(_depfile DEPFILE "${OUT}.d")
    set(_depargs -MD -MF "${OUT}.d")
  else()
    foreach(_d ${DIRS} "${GPU_DIR}")
      file(GLOB_RECURSE _files CONFIGURE_DEPENDS "${_d}/*")
      list(APPEND _depends ${_files})
    endforeach()
  endif()
endmacro()
# nvcc's -gencode options for SUPPORTEXT_CUDA_ARCHITECTURES: machine code for each, PTX for the last
function(_supportext_gencode OUT)
  set(_gencode "")
  set(_last "")
  foreach(_a ${SUPPORTEXT_CUDA_ARCHITECTURES})
    list(APPEND _gencode "-gencode=arch=compute_${_a},code=sm_${_a}")
    set(_last "${_a}")
  endforeach()
  list(APPEND _gencode "-gencode=arch=compute_${_last},code=compute_${_last}")
  set(${OUT} ${_gencode} PARENT_SCOPE)
endfunction()
# the clang commands that compile the kernel sources _sources of supportext_gpu_kernels() into the PTX module PTX of
# TARGET (doc/gpu-layer.md, Section 6.5): LLVM libc's float math (gpu/cuda/ofxsGPULibm.cpp) compiled as freestanding
# C++ into bitcode, once per directory and architecture, by a custom target of its own that every TARGET of the
# directory depends on (a custom command's output listed by several targets would be built by each of them, in
# parallel, by the Makefile, Visual Studio and Xcode generators: add_custom_command, "Do not list the output in more
# than one independent target that may build in parallel"), then the wrapper as CUDA device code without NVIDIA's headers or
# device library (-nocudalib -nocudainc), with that bitcode linked in, then SupportExtPTXCheck.cmake, which fails if
# the PTX declares an external symbol (.extern: a function that nothing defines) or is of a PTX ISA newer than 8.0.
# Both commands name an empty directory as the CUDA installation (--cuda-path), so that a CUDA Toolkit on the build
# machine is never read and never changes the PTX (clang looks for one whatever -nocudainc and -nocudalib say, and
# picks its PTX ISA from it), and turn jump tables off (-fno-jump-tables): clang 20 writes them into LLVM libc's code,
# and they need PTX ISA 6.0, which it doesn't raise for sm_50, so that the driver would refuse the module.
# The kernels' command names one host for every build machine (--target): device code takes its types from the host's
# target, and Windows' 2-byte wchar_t conflicts with LLVM libc's bitcode ("linking module flags 'wchar_size': IDs have
# conflicting values"). Nothing of that host is read, and the PTX is the same whatever the build machine
function(_supportext_cuda_ptx TARGET NAME PTX WRAPPER SOURCES DIRS GPU_DIR)
  get_property(_dir GLOBAL PROPERTY SUPPORTEXT_DIR)
  set(_w "#define OFXS_GPU_CUDA_CLANG 1\n")
  _supportext_device_wrapper(CUDA ${NAME} "${WRAPPER}" "${SOURCES}" "${_w}")
  set(_arch "sm_${SUPPORTEXT_CUDA_PTX_ARCHITECTURE}")
  set(_nocuda "${CMAKE_BINARY_DIR}/supportext_no_cuda_installation")
  file(MAKE_DIRECTORY "${_nocuda}")
  separate_arguments(_extra NATIVE_COMMAND "${SUPPORTEXT_CUDA_CLANG_FLAGS}")
  set(_common "--cuda-path=${_nocuda}" -fno-jump-tables ${_extra})
  set(_libm "${CMAKE_CURRENT_BINARY_DIR}/supportext_gpu_kernels/libm_${_arch}.bc")
  get_property(_libm_target DIRECTORY PROPERTY SUPPORTEXT_CUDA_LIBM_${_arch})
  if(NOT _libm_target)
    get_property(_count GLOBAL PROPERTY SUPPORTEXT_CUDA_LIBM_COUNT)
    if(NOT _count)
      set(_count 0)
    endif()
    math(EXPR _count "${_count} + 1")
    set_property(GLOBAL PROPERTY SUPPORTEXT_CUDA_LIBM_COUNT ${_count})
    set(_libm_target "supportext_cuda_libm_${_arch}_${_count}") # (target names are global: one per directory)
    set_property(DIRECTORY PROPERTY SUPPORTEXT_CUDA_LIBM_${_arch} ${_libm_target})
    set(_libm_depfile "")
    set(_libm_depargs "")
    if(CMAKE_GENERATOR MATCHES "Ninja")
      set(_libm_depfile DEPFILE "${_libm}.d")
      set(_libm_depargs -MD -MF "${_libm}.d")
    endif()
    add_custom_command(OUTPUT "${_libm}"
      COMMAND "${SUPPORTEXT_CUDA_CLANG}" --target=nvptx64-nvidia-cuda -march=${_arch} -O3 -std=c++17 -DNDEBUG
              -DLIBC_FULL_BUILD -ffreestanding -nostdlibinc -fno-exceptions -fno-rtti ${_common} "-I${_dir}/gpu/cuda"
              "-I${_dir}/third_party/llvm-libc" -emit-llvm -c ${_libm_depargs} -o "${_libm}"
              "${_dir}/gpu/cuda/ofxsGPULibm.cpp"
      DEPENDS "${_dir}/gpu/cuda/ofxsGPULibm.cpp"
      ${_libm_depfile}
      COMMENT "Compiling LLVM libc's float math for the CUDA kernels (${_arch})"
      VERBATIM)
    add_custom_target(${_libm_target} DEPENDS "${_libm}")
  endif()
  add_dependencies(${TARGET} ${_libm_target})
  set(_inc "")
  foreach(_d ${DIRS} "${GPU_DIR}")
    list(APPEND _inc "-I${_d}")
  endforeach()
  _supportext_device_depends("${PTX}.raw" "${DIRS}" "${GPU_DIR}")
  if(_depargs)
    # the depfile's target is the custom command's OUTPUT, not the intermediate file that clang writes: Ninja otherwise
    # finds the depfile naming another output and runs the command at every build
    list(APPEND _depargs -MQ "${PTX}")
  endif()
  # precise math, each option at clang's CUDA default but spelled out: subnormals kept, no approximate
  # transcendental functions, contraction into fma as nvcc's -fmad=true; division and the square root are the
  # correctly rounded div.rn and sqrt.rn, clang's default; never fast math
  add_custom_command(OUTPUT "${PTX}"
    COMMAND "${SUPPORTEXT_CUDA_CLANG}" --target=x86_64-unknown-linux-gnu -x cuda --cuda-device-only -nocudalib
            -nocudainc --cuda-gpu-arch=${_arch} -S -O3 -std=c++17 -fno-gpu-flush-denormals-to-zero
            -fno-gpu-approx-transcendentals -ffp-contract=fast ${_common}
            -Xclang -mlink-builtin-bitcode -Xclang "${_libm}" ${_inc} ${_depargs} -o "${PTX}.raw" "${WRAPPER}"
    COMMAND "${CMAKE_COMMAND}" "-DINPUT=${PTX}.raw" "-DOUTPUT=${PTX}" -P "${_dir}/cmake/SupportExtPTXCheck.cmake"
    DEPENDS ${_depends} "${WRAPPER}" "${_libm}" "${_dir}/cmake/SupportExtPTXCheck.cmake"
    ${_depfile}
    COMMENT "Compiling the GPU kernels ${NAME} for CUDA (clang, PTX for ${_arch})"
    VERBATIM)
endfunction()
# the nvcc command that compiles the kernel sources _sources of supportext_gpu_kernels() into the fat binary FATBIN,
# through the wrapper WRAPPER
function(_supportext_cuda_fatbin NAME FATBIN WRAPPER SOURCES DIRS GPU_DIR)
  _supportext_device_wrapper(CUDA ${NAME} "${WRAPPER}" "${SOURCES}")
  _supportext_gencode(_gencode)
  set(_inc "")
  foreach(_d ${DIRS} "${GPU_DIR}")
    list(APPEND _inc "-I${_d}")
  endforeach()
  separate_arguments(_extra NATIVE_COMMAND "${SUPPORTEXT_NVCC_FLAGS}")
  _supportext_device_depends("${FATBIN}" "${DIRS}" "${GPU_DIR}")
  # precise math, each option at its documented default but spelled out (doc/gpu-layer.md, Section 6.5): subnormals
  # kept, IEEE round-to-nearest division and square root, and contraction into fma, which the float-float helpers
  # don't depend on (Section 3.3); never --use_fast_math
  add_custom_command(OUTPUT "${FATBIN}"
    COMMAND "${SUPPORTEXT_NVCC}" -fatbin -std=c++17 -x cu -ftz=false -prec-div=true -prec-sqrt=true -fmad=true
            ${_gencode} ${_inc} ${_extra} ${_depargs} -o "${FATBIN}" "${WRAPPER}"
    DEPENDS ${_depends} "${WRAPPER}"
    ${_depfile}
    COMMENT "Compiling the GPU kernels ${NAME} for CUDA"
    VERBATIM)
endfunction()

# the HIP compiler of the component GPU_HIP (see above): SUPPORTEXT_HIP_PLATFORM (amd: hipcc, SUPPORTEXT_HIPCC, for
# SUPPORTEXT_HIP_ARCHITECTURES; nvidia: nvcc with HIP's headers, SUPPORTEXT_HIP_INCLUDE_DIR, for
# SUPPORTEXT_CUDA_ARCHITECTURES) and SUPPORTEXT_HIP_FLAGS
function(_supportext_hip)
  set(SUPPORTEXT_HIP_PLATFORM "amd" CACHE STRING "the HIP platform of SupportExt's HIP kernels: amd or nvidia")
  set_property(CACHE SUPPORTEXT_HIP_PLATFORM PROPERTY STRINGS amd nvidia)
  if(NOT SUPPORTEXT_HIP_PLATFORM MATCHES "^(amd|nvidia)$")
    message(FATAL_ERROR "SUPPORTEXT_HIP_PLATFORM is ${SUPPORTEXT_HIP_PLATFORM}, not amd or nvidia")
  endif()
  set(_hints "$ENV{HIP_PATH}" "$ENV{ROCM_PATH}" /opt/rocm)
  if(SUPPORTEXT_HIP_PLATFORM STREQUAL "amd")
    if(NOT SUPPORTEXT_HIPCC)
      list(TRANSFORM _hints APPEND "/bin" OUTPUT_VARIABLE _bins)
      find_program(SUPPORTEXT_HIPCC hipcc HINTS ${_bins} DOC "hipcc, for the component GPU_HIP of SupportExt")
    endif()
    if(NOT SUPPORTEXT_HIPCC)
      message(FATAL_ERROR "the component GPU_HIP of SupportExt needs hipcc: set SUPPORTEXT_HIPCC, HIP_PATH, ROCM_PATH "
        "or the PATH")
    endif()
    # AMD GPU generations that ROCm 7 supports: CDNA 2 to 4, RDNA 2 to 4 (doc/gpu-layer.md, Section 6.6)
    set(SUPPORTEXT_HIP_ARCHITECTURES "gfx90a;gfx942;gfx950;gfx1030;gfx1100;gfx1101;gfx1102;gfx1200;gfx1201" CACHE STRING
        "the AMD GPU targets of SupportExt's HIP kernels (--offload-arch)")
  else()
    if(NOT SUPPORTEXT_HIP_INCLUDE_DIR)
      list(TRANSFORM _hints APPEND "/include" OUTPUT_VARIABLE _incs)
      find_path(SUPPORTEXT_HIP_INCLUDE_DIR hip/hip_runtime.h HINTS ${_incs}
                DOC "HIP's include directory, for the component GPU_HIP of SupportExt on NVIDIA")
    endif()
    if(NOT SUPPORTEXT_HIP_INCLUDE_DIR)
      message(FATAL_ERROR "the component GPU_HIP of SupportExt on NVIDIA needs HIP's headers: set "
        "SUPPORTEXT_HIP_INCLUDE_DIR, HIP_PATH or ROCM_PATH")
    endif()
    _supportext_nvcc()
  endif()
  set(SUPPORTEXT_HIP_FLAGS "" CACHE STRING "more hipcc or nvcc options for SupportExt's HIP kernels (never fast math)")
endfunction()
function(_supportext_hip_binary NAME BINARY WRAPPER SOURCES DIRS GPU_DIR)
  _supportext_device_wrapper(HIP ${NAME} "${WRAPPER}" "${SOURCES}")
  set(_inc "")
  foreach(_d ${DIRS} "${GPU_DIR}")
    list(APPEND _inc "-I${_d}")
  endforeach()
  separate_arguments(_extra NATIVE_COMMAND "${SUPPORTEXT_HIP_FLAGS}")
  _supportext_device_depends("${BINARY}" "${DIRS}" "${GPU_DIR}")
  if(SUPPORTEXT_HIP_PLATFORM STREQUAL "amd")
    set(_targets "")
    foreach(_a ${SUPPORTEXT_HIP_ARCHITECTURES})
      list(APPEND _targets "--offload-arch=${_a}")
    endforeach()
    # a code object bundle for hipModuleLoadData; precise math, each option at clang's HIP default but spelled out
    # (doc/gpu-layer.md, Section 6.6): subnormals kept, correctly rounded float division and square root, precise
    # transcendental functions, and contraction into fma; never fast math
    set(_command "${SUPPORTEXT_HIPCC}" --genco -std=c++17 -O3 -x hip -fno-gpu-flush-denormals-to-zero
                 -fhip-fp32-correctly-rounded-divide-sqrt -fno-gpu-approx-transcendentals
                 -ffp-contract=fast-honor-pragmas ${_targets})
  else()
    # HIP on NVIDIA is CUDA under HIP's names: nvcc with HIP's platform macros (those of hipconfig --cpp_config) and
    # headers, and the options of the CUDA kernels (Section 6.5)
    _supportext_gencode(_gencode)
    set(_command "${SUPPORTEXT_NVCC}" -fatbin -std=c++17 -x cu -ftz=false -prec-div=true -prec-sqrt=true -fmad=true
                 -D__HIP_PLATFORM_NVCC__= -D__HIP_PLATFORM_NVIDIA__= "-I${SUPPORTEXT_HIP_INCLUDE_DIR}" ${_gencode})
  endif()
  add_custom_command(OUTPUT "${BINARY}"
    COMMAND ${_command} ${_inc} ${_extra} ${_depargs} -o "${BINARY}" "${WRAPPER}"
    DEPENDS ${_depends} "${WRAPPER}"
    ${_depfile}
    COMMENT "Compiling the GPU kernels ${NAME} for HIP (${SUPPORTEXT_HIP_PLATFORM})"
    VERBATIM)
endfunction()

# supportext_gpu_kernels(<target> <name> SOURCES <source>... [INCLUDE_DIRECTORIES <dir>...]) (see above)
function(supportext_gpu_kernels TARGET NAME)
  if(NOT TARGET ${TARGET})
    message(FATAL_ERROR "supportext_gpu_kernels: ${TARGET} is not a target")
  endif()
  if(CMAKE_VERSION VERSION_LESS 3.19)
    message(FATAL_ERROR "supportext_gpu_kernels(${TARGET}): CMake ${CMAKE_VERSION} can't compress the kernels, 3.19 can")
  endif()
  if(NOT NAME MATCHES "^[A-Za-z_][A-Za-z0-9_]*$")
    message(FATAL_ERROR "supportext_gpu_kernels(${TARGET}): ${NAME} is not a C++ identifier")
  endif()
  cmake_parse_arguments(SX "" "" "SOURCES;INCLUDE_DIRECTORIES" ${ARGN})
  if(NOT SX_SOURCES OR SX_UNPARSED_ARGUMENTS)
    message(FATAL_ERROR "supportext_gpu_kernels(${TARGET} ${NAME}): SOURCES <kernel source>... "
      "[INCLUDE_DIRECTORIES <dir>...] (unexpected: ${SX_UNPARSED_ARGUMENTS})")
  endif()
  get_property(_dir GLOBAL PROPERTY SUPPORTEXT_DIR)
  set(_sources "")
  foreach(_s ${SX_SOURCES})
    get_filename_component(_s "${_s}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    list(APPEND _sources "${_s}")
  endforeach()
  set(_dirs "")
  foreach(_d ${SX_INCLUDE_DIRECTORIES})
    get_filename_component(_d "${_d}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    list(APPEND _dirs "${_d}")
  endforeach()
  set(_out "${CMAKE_CURRENT_BINARY_DIR}/supportext_gpu_kernels/${TARGET}_${NAME}.cpp")
  # the lists travel as |-separated arguments: a ; would split the command's argument
  string(REPLACE ";" "|" _sources_arg "${_sources}")
  string(REPLACE ";" "|" _dirs_arg "${_dirs}")
  set(_depends ${_sources} "${_dir}/cmake/SupportExtGPUKernels.cmake")
  set(_depfile "")
  if(CMAKE_GENERATOR MATCHES "Ninja")
    set(_depfile DEPFILE "${_out}.d")
  else()
    # generators that need a newer CMake for DEPFILE: every file that an include may name
    foreach(_d ${_dirs} "${_dir}/gpu")
      file(GLOB_RECURSE _files CONFIGURE_DEPENDS "${_d}/*")
      list(APPEND _depends ${_files})
    endforeach()
  endif()
  set(_binaries "")
  get_property(_components TARGET ${TARGET} PROPERTY SUPPORTEXT_COMPONENTS)
  if("GPU_CUDA" IN_LIST _components)
    if(SUPPORTEXT_USE_NVCC)
      set(_cudabin "${CMAKE_CURRENT_BINARY_DIR}/supportext_gpu_kernels/${TARGET}_${NAME}.fatbin")
      _supportext_cuda_fatbin(${NAME} "${_cudabin}" "${CMAKE_CURRENT_BINARY_DIR}/supportext_gpu_kernels/${TARGET}_${NAME}.cu"
                              "${_sources}" "${_dirs}" "${_dir}/gpu")
    else()
      set(_cudabin "${CMAKE_CURRENT_BINARY_DIR}/supportext_gpu_kernels/${TARGET}_${NAME}.ptx")
      _supportext_cuda_ptx(${TARGET} ${NAME} "${_cudabin}"
                           "${CMAKE_CURRENT_BINARY_DIR}/supportext_gpu_kernels/${TARGET}_${NAME}_clang.cu"
                           "${_sources}" "${_dirs}" "${_dir}/gpu")
    endif()
    list(APPEND _binaries "-DCUDA_BINARY=${_cudabin}")
    list(APPEND _depends "${_cudabin}")
  endif()
  if("GPU_HIP" IN_LIST _components)
    set(_hipbin "${CMAKE_CURRENT_BINARY_DIR}/supportext_gpu_kernels/${TARGET}_${NAME}.hipfb")
    _supportext_hip_binary(${NAME} "${_hipbin}" "${CMAKE_CURRENT_BINARY_DIR}/supportext_gpu_kernels/${TARGET}_${NAME}.hip"
                           "${_sources}" "${_dirs}" "${_dir}/gpu")
    list(APPEND _binaries "-DHIP_BINARY=${_hipbin}")
    list(APPEND _depends "${_hipbin}")
  endif()
  set(_sycl_out "")
  if("GPU_SYCL" IN_LIST _components)
    # the SYCL source of the kernels (SupportExtGPUKernels.cmake), which acpp compiles with the target
    set(_sycl_out "${CMAKE_CURRENT_BINARY_DIR}/supportext_gpu_kernels/${TARGET}_${NAME}_sycl.cpp")
    list(APPEND _binaries "-DSYCL_OUTPUT=${_sycl_out}")
  endif()
  set_property(TARGET ${TARGET} APPEND PROPERTY SUPPORTEXT_GPU_KERNELS ${NAME})
  add_custom_command(OUTPUT "${_out}" ${_sycl_out}
    COMMAND "${CMAKE_COMMAND}" "-DOUTPUT=${_out}" "-DDEPFILE=${_out}.d" "-DNAME=${NAME}" "-DSOURCES=${_sources_arg}"
            "-DINCLUDE_DIRECTORIES=${_dirs_arg}" "-DGPU_DIR=${_dir}/gpu" ${_binaries} -P "${_dir}/cmake/SupportExtGPUKernels.cmake"
    DEPENDS ${_depends}
    ${_depfile}
    COMMENT "Embedding the GPU kernels ${NAME}"
    VERBATIM)
  target_sources(${TARGET} PRIVATE "${_out}")
  if(_sycl_out)
    target_sources(${TARGET} PRIVATE "${_sycl_out}")
    target_include_directories(${TARGET} PRIVATE "${_dir}/gpu" ${_dirs})
    get_property(_sycl_depends GLOBAL PROPERTY SUPPORTEXT_SYCL_OBJECT_DEPENDS)
    set_source_files_properties("${_sycl_out}" PROPERTIES OBJECT_DEPENDS "${_sycl_depends}")
  endif()
endfunction()

cmake_policy(POP)
