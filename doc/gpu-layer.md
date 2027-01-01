# SupportExt's GPU layer: one kernel source for OpenCL, Metal, CUDA, HIP, SYCL and C++

## TL;DR

SupportExt gets a small GPU layer for OpenFX plug-ins. With it, a plug-in renders on the GPU with the buffers that OFX 1.5 hosts pass in OpenCL, Metal and CUDA, and its CPU render stays as it is. A HIP backend, for AMD's GPUs, and a SYCL backend, for the devices of a SYCL implementation, work the same way under provisional properties, since OFX doesn't define HIP or SYCL renders yet. Every kernel is written once in a restricted C dialect, which per-backend compatibility headers turn into OpenCL C 1.2, the Metal Shading Language (MSL), CUDA C++ (which HIP compiles too), SYCL 2020 or C++17. The C++ build of the same source is the reference that every GPU render is tested against. The first kernels are the basics that the heavy plug-ins share: pixel fetch with edge modes, the mask, mix and premultiply stage of `ofxsMaskMix.h`, a separable 1D pass and a 2D gather.

## Summary

OFX 1.5 lets a host pass a plug-in's images as GPU buffers: an OpenCL `cl_mem`, a Metal `id<MTLBuffer>` or a CUDA device pointer. It also passes the command queue or stream that the plug-in must enqueue its work on. A plug-in that declares support for one of these APIs keeps its CPU render, so a host that enables no GPU API, an OFX 1.4 host among them, renders as before. When a GPU render fails, the plug-in returns `kOfxStatGPURenderFailed` or `kOfxStatGPUOutOfMemory`. Natron 2.6 and DaVinci Resolve then render the frame again on the CPU; the specification asks hosts to do so for OpenGL, and only allows it for the other APIs.

The layer has three parts:

- **A kernel dialect.** A set of macros and helper functions with which one kernel source compiles as OpenCL C 1.2, as MSL, as CUDA C++, as SYCL 2020 and as C++17. A compatibility header per backend defines the address-space qualifiers, the kernel entry point, the work-item index, the integer types and the math functions. The dialect keeps to what all of these languages accept: no templates, no references, no overloading, no double precision, no atomics, and every floating literal written as a float.
- **The embedding.** A CMake helper in `cmake/SupportExt.cmake` inlines a kernel source and the headers it includes into one string at build time. It compiles that string into the plug-in, together with its hash.
- **A thin device layer.** `ofxsGPU.h`, with one source per backend, reads the render arguments and picks the API. It wraps the host's images, builds and caches the programs, allocates and uploads buffers, launches the kernels on the host's queue, and maps every failure to an OFX status.

OpenCL, the CUDA driver and the HIP runtime are loaded at run time, so the plug-in links nothing beyond the system's drivers and, on macOS, the Metal framework. Only the optional CUDA, HIP and SYCL backends need a compiler or an SDK at build time: clang, which compiles CUDA's kernels without any file of NVIDIA's, hipcc, which compiles HIP's, and AdaptiveCpp, whose compiler builds the whole plug-in with the SYCL backend, and whose runtime it links.

Each backend compiles the kernels at run time. OpenCL builds them with `clBuildProgram` and the layer's own options, Metal with `newLibraryWithSource`, while CUDA's kernels are compiled ahead of time by clang into embedded PTX, which the driver compiles for its GPU at the first load, and HIP's by hipcc into an embedded code object. SYCL's are compiled with the plug-in, single source, by AdaptiveCpp, whose runtime compiles them for the device at their first submission. Fast math is off everywhere, because SupportExt's NaN and infinity handling relies on IEEE semantics. The kernels are deterministic: every output pixel is written by one work item, with no atomic sums, so a render gives the same bits on the same device every time.

The precision rule is that a GPU render matches the CPU render within a relative $10^{-5}$, with an absolute floor of $10^{-6}$, and that every pixel keeps the CPU's NaN, $+\infty$, $-\infty$ or finite class. Metal has no double precision, so the kernels compute in float. The few places where the CPU code relies on double get float-float arithmetic: the mix of `ofxsMixValue` and the weighted sums of the filters. In that arithmetic, a value is kept as an unevaluated sum of two floats, through error-free products (with `fma`) and error-free sums. Sums are scaled so that they cannot overflow, and they reproduce the limit rule that SupportExt's CPU filters apply to infinite samples.

One difference is accepted and documented: devices that flush float subnormals to zero. Apple's GPUs do this, as measured on an M5 Pro, even in Metal's safe math mode. Such a device reads and writes subnormals as 0, both as inputs and as results: an alpha or a mask sample below FLT_MIN, or a result below it, gives a different pixel. The tests compare those devices with the C++ reference run with the CPU's flush-to-zero mode, which gives the M5 Pro's results at every sample tested.

The tests compare the C++ reference with SupportExt's CPU functions in every CI job, without a GPU. They also run OpenCL on PoCL in the Linux x86-64 and Windows MSYS2 jobs, and Metal on the Mac.

The main limits:

- The first version handles buffers only, not OpenCL images or Metal textures.
- It handles float, 16-bit and 8-bit samples, but not half floats.
- It keeps no program cache on disk.
- It is not built for OpenCL on macOS.
- Errors that a GPU reports after the render action has returned can be logged, but cannot reach the host, since the plug-in must not wait for its work to finish.

## Introduction

The heavy plug-ins of openfx-misc spend most of a composite's render time in gathers: the blurs, the transforms with motion blur, GodRays, the distortions and ZDefocus. A gather is a loop that reads many source pixels for each output pixel. These loops are what GPUs do best, and OFX 1.5 hosts such as Natron 2.6 and DaVinci Resolve can pass the images to a plug-in on the GPU. Writing each kernel once per API would multiply the code and the bugs by three or four. It would also leave no way to test a kernel on a machine without a GPU. This document takes the approach that production renderers use: one kernel source in a dialect that every backend's compiler accepts, a thin layer per backend, and a C++ build of the same source as the reference.

This document specifies that layer for SupportExt, the helper library that openfx-misc, openfx-io, openfx-arena and openfx-gmic compile into their plug-ins. It is written so that an implementer can build the layer from it and from the public specifications it cites, without other material.

The sections follow the path of a kernel: written in the dialect, embedded, built by a backend, launched on host images, checked against the CPU.

- [Section 1](#1-requirements) lists the requirements.
- [Section 2](#2-architecture) gives the architecture as a diagram, and names the files and the CMake components.
- [Section 3](#3-the-kernel-dialect) specifies the kernel dialect and its compatibility headers.
- [Section 4](#4-parameters-images-and-buffers) specifies how parameters, images and buffers reach a kernel.
- [Section 5](#5-embedding-the-kernels-with-cmake) covers the embedding at build time.
- [Section 6](#6-the-device-layer) covers the device layer, backend by backend, including how kernels are built and cached.
- [Section 7](#7-errors-and-fallback) maps errors to OFX statuses.
- [Section 8](#8-precision-nan-and-determinism) states the precision rules and the float methods that meet them.
- [Section 9](#9-the-basic-kernels) specifies the basic kernels of the first step, in terms of SupportExt's CPU code.
- [Section 10](#10-the-c-reference-build) covers the C++ reference build.
- [Section 11](#11-test-plan) is the test plan.
- [Section 12](#12-what-the-layer-provides-for-later-steps-and-what-is-left-out) says what the layer provides for the later steps, and what it deliberately leaves out.
- [Section 13](#13-decisions) records the decisions on the questions that the design had left open.

## 1. Requirements

The requirements below come from the OFX specification, from the project's rules, and from the plan for GPU renders in openfx-misc. Each later section refers back to them by number.

| # | Requirement |
|---|---|
| R1 | Backends, in this order: OpenCL and Metal first; then CUDA through the driver API, loaded at run time, as the optional component `GPU_CUDA`; and a C++ build of the kernels, which is the test reference. Then HIP, through the HIP runtime loaded at run time, as the optional component `GPU_HIP`, and SYCL 2020, through AdaptiveCpp, as the optional component `GPU_SYCL`, both under provisional OFX properties ([Sections 6.6](#66-hip) and [6.7](#67-sycl)). The OpenCL backend is built on Linux, the BSDs and Windows, not on macOS, where hosts render with Metal and Apple's OpenCL is deprecated. |
| R2 | One kernel source compiles as OpenCL C 1.2, as MSL 3.0, and as C++17, C++20 and C++23 (the standards the consumers build with). |
| R3 | No fast math on any backend. OpenCL builds without any of the relaxed-math options. Metal builds with `mathMode` safe where the OS has it, and `fastMathEnabled` off where it doesn't. C++, CUDA, HIP and SYCL build without `-ffast-math` or `--use_fast_math`. |
| R4 | No GPU SDK at build time, except clang for the optional CUDA backend, with no file of NVIDIA's, and hipcc for the optional HIP backend, whose kernels they compile ahead of time, and AdaptiveCpp for the optional SYCL backend; nvcc, for CUDA and for HIP's NVIDIA platform, only in private builds, whose binaries carry NVIDIA's libdevice and are not redistributed. OpenCL, the CUDA driver and the HIP runtime are loaded at run time. Nothing is linked beyond the system drivers and the macOS system frameworks (Metal, Foundation), except AdaptiveCpp's runtime with the SYCL backend, since the host's `sycl::queue` is an object of that runtime. |
| R5 | Kernels are embedded in the plug-in as strings by a helper in `cmake/SupportExt.cmake`. |
| R6 | The layer builds its own programs, with its own options, and caches them in memory per device. In this step it never uses the host's `kOfxOpenCLProgramSuite`. |
| R7 | Failures map to `kOfxStatGPURenderFailed` or `kOfxStatGPUOutOfMemory`. Natron 2.6 and Resolve then render on the CPU, which OFX expects of hosts but does not require for OpenCL, Metal and CUDA. |
| R8 | The API of a render is chosen from its render arguments (`kOfxImageEffectPropOpenCLEnabled`, `kOfxImageEffectPropMetalEnabled`, `kOfxImageEffectPropCudaEnabled`). HIP and SYCL, which OFX doesn't define, are the exceptions: their renders pass the host's stream or queue to the layer themselves ([Sections 6.6](#66-hip) and [6.7](#67-sycl)). |
| R9 | Images are bottom-up, as on the CPU: row 0 is the bottom row, at `y1` of the bounds. |
| R10 | Kernels are deterministic: no atomic sums, and no result that depends on scheduling or on the work-group size. |
| R11 | The CPU render stays, `kOfxImageEffectPropCPURenderSupported` stays "true", and OFX 1.4 hosts keep working. |
| R12 | GPU against CPU, for float outputs: within a relative $10^{-5}$ with an absolute floor of $10^{-6}$, looser only where a plug-in's precision analysis says why, and the same NaN/±∞ class in every pixel. For 8-bit and 16-bit outputs: within ±1 code value of the CPU. |
| R13 | Devices that flush float subnormals to zero give a documented per-device difference: such a device computes as the CPU does with flush-to-zero, subnormal inputs and results read and written as 0, and the tests compare it with the C++ reference run in that mode. A probe run by the tests, defined once for every backend, detects these devices. |
| R14 | GPU renders are on by default. They can be turned off by the host's preferences (the host then enables no GPU API) or by an environment variable. |
| R15 | Compat options and compat macros of the plug-ins get no GPU path. |
| R16 | The OFX ABI is unchanged, and only spec-conforming behaviour is used. Where the layer departs from an OFX "should", the departure is stated with its reason: it keeps a running render's event and buffers, a pool of finished renders' buffers for reuse, and its program cache, against "Temporary buffers and images should not be kept past the render action" and "Do not retain OpenCL objects without a matching release within the render action", because on NVIDIA a release within the render makes the render wait for its kernels and for the host's queued work ([Section 6.3](#63-opencl)); and the last unload with renders still running leaves their host copies (at most 64 renders' parameter blocks and uploads) unfreed, so that the driver may read them however late. |
| R17 | An instance whose parameters select a CPU-only path sets its own GPU "supported" properties to "false", rather than failing every frame with `kOfxStatGPURenderFailed`, which stays as the safety net ([Section 6.1](#61-the-interface)). This is a capability rule: it depends on whether a GPU path exists for the instance's parameters, not on whether the GPU path pays off. |

The OFX side of these requirements is in [ofxGPURender.h](#ref-ofx-gpu) on upstream `main`. That header defines:

- the per-API "supported" properties, set by the plug-in on its descriptor and by the host on its own descriptor;
- the "enabled" render arguments;
- the queue or stream properties;
- the two status codes.

What a host does after a failure is less settled than R7 might suggest. For OpenGL, if a plug-in returns `kOfxStatGLRenderFailed` (the same value as `kOfxStatGPURenderFailed`), "the host should retry the render with OpenGL rendering disabled", and on `kOfxStatGLOutOfMemory` it "may choose to free resources on the GPU and retry". For OpenCL, "If a call using OpenCL rendering fails, the host may re-attempt using CPU buffers instead, but this is not required, and might not be efficient". The fallback of R7 is therefore checked black-box on each host ([Section 11](#11-test-plan)).

For the queues:

- the plug-in "SHOULD ensure that its render action enqueues any asynchronous OpenCL operations onto the supplied queue";
- it "SHOULD NOT wait for final asynchronous operations to complete before returning from the render action";
- the Metal command queue has the same two rules;
- for CUDA, when no stream is given, "the plug-in SHOULD ensure that any asynchronous operations it enqueues have completed before returning".

For OpenCL, the header adds "Assume an in-order command queue. Do not assume a profiling command queue", "Effects should target OpenCL 1.1 API and OpenCL C kernel language support", "Do not retain OpenCL objects without a matching release within the render action", and "the plug-in should keep a separate set of kernels per OpenCL content (e.g., using a map)". [Section 6.3](#63-opencl) says how the layer follows each of them.

The image layout is in [ofxImageEffect.h](#ref-ofx-image), `kOfxImagePropData`: "Whatever the memory, images are stored bottom-up: row 0, the row at the pointer (CPU or CUDA memory) or at the start of the buffer (Metal or OpenCL buffer), is the bottom row of the image, at y1 of kOfxImagePropBounds". Row bytes may be negative only for CPU images. [OFX 1.5.1](#ref-ofx-151) has the same properties and status codes. Its headers say only that the data is "a pointer to memory that is the lower left hand corner", without the explicit bottom-up rule that `main` added. The layer relies on `main`'s wording as the clarified intent, and on the hosts' behaviour.

## 2. Architecture

The layer is a set of device-side headers, which the kernels include, and a host-side library, which the plug-in's render calls. The diagram shows how a kernel source travels from the source tree to each backend.

```mermaid
flowchart LR
  subgraph src["Source tree"]
    K["kernel source (dialect)"]
    D["dialect header"]
    C1["compat: OpenCL C"]
    C2["compat: MSL"]
    C3["compat: C++"]
    C4["compat: CUDA"]
    C5["compat: HIP (over CUDA's)"]
    C6["compat: SYCL 2020"]
    C0["compat: C++-family base"]
    B["basic kernels: fetch, mask/mix, 1D pass, 2D gather"]
  end
  K --> D
  K --> B
  D --> C1 & C2 & C3 & C4 & C5 & C6
  C5 --> C4
  C3 & C4 & C6 --> C0
  K -- "build time: quoted includes inlined, hashed" --> E["embedded source string"]
  E -- "run time: clBuildProgram" --> OCL["OpenCL program"]
  E -- "run time: newLibraryWithSource" --> MTL["Metal library"]
  K -- "build time: clang to PTX, with LLVM libc's math" --> PTX["embedded PTX"] -- "first load: the driver's JIT" --> CU["CUDA module"]
  K -- "build time: hipcc (AMD)" --> HCO["embedded code object"] --> HM["HIP module"]
  K -- "build time: acpp, with the plug-in" --> SY["SYCL kernels and their submissions"] -- "run time: AdaptiveCpp's JIT" --> SD["device code"]
  K -- "build time: #include, C++17" --> REF["C++ reference kernels (tests)"]
```

A kernel source includes the dialect header and the basic kernels' header. The dialect header selects one compatibility header by a backend macro. At build time, the CMake helper inlines the quoted includes into one string, for the run-time compilers of OpenCL and Metal. The C++ reference includes the same source directly. CUDA compiles it ahead of time, with clang, into PTX, which the driver turns into machine code for its GPU at the first load (nvcc's fat binaries are for private builds only). HIP compiles it ahead of time, with hipcc, for AMD's GPU architectures (or with nvcc, privately, on HIP's NVIDIA platform). SYCL compiles it with the plug-in, as C++ kernels that a generated function submits, and AdaptiveCpp's runtime compiles them for the device.

The files are all new, and named in SupportExt's style. The device-side headers go into a new directory `gpu/`. They are not ordinary C++ headers, and SupportExt's compile check compiles every top-level `*.h` on its own as C++ with the OFX headers ([CMakeLists.txt:64-81](#ref-supportext)), which they would fail. The compile check gets its own step for them instead ([Section 11](#11-test-plan)).

| File | Content |
|---|---|
| `gpu/ofxsGPUDialect.h` | Selects the compatibility header from the backend macro. Defines the dialect-level helpers that are the same on every backend: comparison-based min, max and clamp, float-float arithmetic and the summation accumulator ([Section 3.3](#33-dialect-helpers)). |
| `gpu/ofxsGPUCompatOpenCL.h`, `gpu/ofxsGPUCompatMetal.h`, `gpu/ofxsGPUCompatCPP.h`, `gpu/ofxsGPUCompatCUDA.h`, `gpu/ofxsGPUCompatHIP.h`, `gpu/ofxsGPUCompatSYCL.h` | One per backend: the macros of [Section 3.2](#32-the-macros-of-the-compatibility-headers). |
| `gpu/ofxsGPUCUDAClang.h`, `gpu/cuda/ofxsGPULibm.cpp`, `gpu/cuda/assert.h` | The clang build of the CUDA kernels: the CUDA declarations that the dialect uses, without NVIDIA's headers, and the wrapper of LLVM libc's float math, compiled into bitcode, with the `assert.h` of its freestanding compile ([Section 6.5](#65-cuda)). |
| `third_party/llvm-libc/` | 190 files of LLVM libc, unchanged, with their licence, a NOTICE line, their list and `refresh.sh`, which copies and checks them ([Section 6.5](#65-cuda)). |
| `gpu/ofxsGPUCompatCPPFamily.h` | The base of the headers of the C++-family backends, the C++ reference, CUDA, HIP and SYCL: the pointer and argument macros, which are empty or plain pointers there, the integer types as built-in types and the float constants as decimal literals, so that it includes no standard header. Macros only. |
| `gpu/ofxsGPUParams.h` | The parameter blocks, image descriptors, window and tap-table layouts ([Section 4](#4-parameters-images-and-buffers)). Shared by the kernels and the host code; includes nothing. |
| `gpu/ofxsGPUPixel.h` | Pixel fetch and store, with edge modes and depth conversion ([Section 9.1](#91-pixel-fetch-and-store)). |
| `gpu/ofxsGPUMaskMix.h` | The (un)premultiply, mask and mix stage ([Section 9.3](#93-the-unpremultiply-mask-mix-and-premultiply-stage)). |
| `gpu/ofxsGPUTransformNone.h`, `gpu/ofxsGPUTransformSuper.h`, `gpu/ofxsGPUTransformExact.h`, `gpu/ofxsGPUTransformFeline.h`, `gpu/ofxsGPUTransformRows.h` | The per-pixel kernels of the resampling filters ([doc/gpu-filters.md](gpu-filters.md)), one per header, over the functions of `gpu/ofxsGPUResample.h`, which defines no kernel ([Section 5](#5-embedding-the-kernels-with-cmake)). |
| `gpu/ofxsGPUTransformMotionBlurNone.h`, `gpu/ofxsGPUTransformMotionBlurSuper.h`, `gpu/ofxsGPUTransformMotionBlurExact.h`, `gpu/ofxsGPUTransformMotionBlurFeline.h`, `gpu/ofxsGPUTransformPixelMap.h` | Transform3x3's other kernels, one per header: the motion blur of each path and the copy of a pixel map ([doc/gpu-filters.md](gpu-filters.md), Sections 7 and 8). |
| `gpu/ofxsGPUResample.h`, `gpu/ofxsGPUTransform3x3.h` | The functions of the resampling filters and of Transform3x3's kernels, which define no kernel ([Section 5](#5-embedding-the-kernels-with-cmake)). |
| `gpu/ofxsGPUBasics.h` | The basic kernels: copy with mask and mix, the separable 1D pass, the 2D gather ([Sections 9.4](#94-the-separable-1d-pass) and [9.5](#95-the-2d-gather)), and the subnormal probe ([Section 8.4](#84-division-subnormals-and-devices-that-flush)). |
| `ofxsGPU.h`, `ofxsGPU.cpp` | The host-side interface: API choice, render object, image wrapping, uploads, program cache, errors ([Section 6](#6-the-device-layer)). Plain C++: GPU handles appear only as `void*`. The first part of the layer puts in `ofxsGPU.h` only what the C++ reference and its tests need: the `static_assert`s on the parameter blocks' layout and size and on their codes, the weight and tap tables with their scaling ([Section 8.2](#82-sums-of-many-terms)), and the window and edge rectangle of a separable filter's first pass ([Section 9.4](#94-the-separable-1d-pass)). The second part adds the device interface of [Section 6.1](#61-the-interface) and `ofxsGPU.cpp`, which implements it. |
| `ofxsGPUOpenCL.cpp`, `ofxsGPUMetal.cpp`, `ofxsGPUCUDA.cpp`, `ofxsGPUHIP.cpp`, `ofxsGPUSYCL.cpp` | One backend each, behind the interface of `ofxsGPU.h`. |
| `ofxsGPUPool.h` | Internal to the component `GPU`: the buffer pool of the OpenCL and SYCL backends ([Section 4.3](#43-scratch-and-uploaded-buffers)). |
| `ofxsGPUCUDAFamily.h`, `ofxsGPUCUDAAPI.h` | Internal to the component `GPU_CUDA` and its tests: the host flow of the CUDA family over an adapter of the driver's calls, and the subset of the CUDA driver API that the CUDA backend declares itself ([Section 6.5](#65-cuda)). |
| `ofxsGPUHIPAPI.h` | Internal to the component `GPU_HIP` and its tests: the subset of the HIP runtime API that the HIP backend declares itself ([Section 6.6](#66-hip)). |
| `ofxsGPUProvisional.h` | The provisional OFX properties of the HIP and SYCL backends, a draft defined only with `OFXS_GPU_PROVISIONAL_APIS` ([Sections 6.6](#66-hip) and [6.7](#67-sycl)). |
| `ofxsGPUBackend.h`, `ofxsGPUOpenCLAPI.h` | Internal to the component `GPU` and its tests: the interface between `ofxsGPU.cpp` and the backends, and the subset of the OpenCL 1.2 API that the OpenCL backend declares itself ([Section 6.2](#62-run-time-loading)). |
| `ofxsGPUReference.h` | The C++ reference driver ([Section 10](#10-the-c-reference-build)), header-only, for tests in SupportExt and in the consumers. |

`cmake/SupportExt.cmake` gets two components and one function:

- the component `GPU` (the host-side sources, all C++, with the Metal backend on Apple platforms);
- the component `GPU_REFERENCE` (the reference driver and the include directory of the `gpu/` headers, for test targets);
- a function that embeds kernel sources ([Section 5](#5-embedding-the-kernels-with-cmake)).

Neither component is part of `ALL` until a plug-in uses it: on Apple, `GPU` links three frameworks and the Objective-C runtime, and `ALL` consumers would otherwise get them unasked. The compile check names both components explicitly. `GPU` joins the components that link CMake's `CMAKE_DL_LIBS` ([cmake/SupportExt.cmake:363](#ref-supportext)).

## 3. The kernel dialect

The dialect is the subset of C that OpenCL C 1.2, MSL and C++17 share, plus a handful of macros for the places where they differ. The same subset is CUDA, HIP and SYCL 2020 device code too, under the rules below, so that each of those backends needs a compatibility header, not another kernel source. A kernel author writes ordinary scalar C, and each compatibility header supplies the words that its backend needs. This section lists what the dialect allows, what it forbids, its macros and helpers, and the math functions.

### 3.1 The language subset

OpenCL C 1.2 is the most restrictive of the three languages, so it sets the subset ([OpenCL 1.2](#ref-opencl12), OpenCL C §6). A kernel source uses only:

- C99 statements and expressions, `const`, and fixed-size arrays in private memory;
- `struct`s without member functions, always declared as `typedef struct Name { … } Name;` (OpenCL C, like C, otherwise needs the `struct` keyword at every use);
- the scalar types `int` and `unsigned int` (32-bit) and `float`; for sample access, the dialect's fixed-width types; for buffer offsets, the dialect's 64-bit integer type (`OFXS_GPU_INT64`, below);
- floating literals with the `f` suffix only, and math functions called with `float` arguments only;
- the helpers of the dialect headers and the math functions listed in [Section 3.4](#34-math-functions).

The literal rule matters because the three languages read an unsuffixed literal differently.

- **OpenCL C**, without double support, converts it to float with a warning ("double precision constant requires cl_khr_fp64, casting to single precision", clang 1.2 mode).
- **MSL** types it as float: `sizeof(0.1)` is 4, and `x * 0.1` gives the same bits as `x * 0.1f`. This was measured on an Apple M5 Pro, macOS 27.3, MSL 3.0, in both safe and fast modes.
- **C++** computes in double.

So `v * 0.5`, or `v + 0.5` in a store, would make the C++ reference compute something other than the GPUs. The tests build the reference with the double-promotion warning as an error, and the OpenCL kernels with `-Werror` ([Section 11](#11-test-plan)), so that a slip fails CI.

Floating literals are also decimal. Hexadecimal floating literals are C99, OpenCL C and C++17, but not C++14, on which MSL 3.0, the version the layer compiles, is based: "Prior language versions of Metal [before Metal 4] are a C++14-based specification" ([MSL](#ref-msl), Section 1.5). Nine significant decimal digits identify every float, so nothing is lost.

A kernel source does not use:

- templates, references, overloaded functions, classes with methods, lambdas, namespaces, exceptions or C++ casts, none of which OpenCL C 1.2 has. The pointer casts of the fetch and store helpers are C-style casts. These are the one deliberate exception to the C++ Core Guidelines' [ES.48](https://isocpp.github.io/CppCoreGuidelines/CppCoreGuidelines#res-casts) and [ES.49](https://isocpp.github.io/CppCoreGuidelines/CppCoreGuidelines#res-casts-named), forced by OpenCL C and confined to those helpers.
- `double`: MSL has no double type, and double is optional in OpenCL 1.2 (`cl_khr_fp64`). Where double accuracy is needed, the float-float helpers of [Section 3.3](#33-dialect-helpers) provide it.
- `bool` in a kernel argument or in a parameter block. OpenCL forbids it as an argument, and its size differs between languages, so blocks use `int` flags.
- `half` arithmetic.
- vector types in shared code: their construction syntax differs (OpenCL C writes a vector literal as a cast of a parenthesised list, MSL as a constructor call).
- `size_t` or `long`: `long` is 32-bit on Windows C++.
- pointers to pointers, recursion, variable-length arrays, `goto` and function pointers.
- atomic operations, work-group barriers, local (shared) memory, and sub-group or SIMD-group operations. None of the basic kernels needs them, and atomic sums are forbidden ([R10](#1-requirements)). [Section 3.5](#35-local-memory-barriers-and-sub-groups) says how the kernels that need the others will use them.
- the built-in `min`, `max`, `fmin`, `fmax` and `clamp` on floats. OpenCL C 1.2 leaves the NaN behaviour of `min` and `max` undefined, and `fmin` and `fmax` return the non-NaN argument, which differs from SupportExt's CPU code. The dialect's comparison-based helpers replace them ([Section 3.3](#33-dialect-helpers)).
- reserved words of another backend as identifiers:
  - OpenCL C reserves `global`, `local`, `constant`, `private`, `kernel`, `read_only`, `write_only`, `read_write`, `half` and the vector type names (`float4`, `int2`, …).
  - MSL reserves `device`, `constant`, `thread`, `threadgroup`, `kernel`, `vertex` and `fragment`, and the type names `half` and the vector types, as OpenCL C does.
  - The Windows headers define the macros `near`, `far`, `small`, `min` and `max`.

  None of these names may be used for a variable, field or function.

SYCL 2020 device code accepts everything above, and adds rules that OpenCL C 1.2 doesn't enforce itself ([SYCL](#ref-sycl), §5.4, "Language restrictions for device functions"). A kernel source therefore also has:

- no function-local `static` variable. SYCL allows a variable of static storage duration only if it is `const` or `constexpr` and constant-initialized; the dialect has no use for even those;
- no program-scope variable but a read-only table, declared with `OFXS_GPU_TABLE` ([Section 3.2](#32-the-macros-of-the-compatibility-headers)), such as the exact window constants of the sinc filters;
- no virtual call, function pointer, recursion, exception or run-time type information, which OpenCL C 1.2 lacks anyway.

Since OpenCL C 1.2 has no generic address space, every pointer carries its address space through the dialect macros, both in kernel arguments and in helper function parameters. A helper that may receive pointers to different address spaces needs one variant per address space. The basic helpers take only global (buffer) and constant (parameter) pointers, and private arrays.

### 3.2 The macros of the compatibility headers

Each compatibility header defines the same macros. The backend is selected by defining exactly one of `OFXS_GPU_BACKEND_OPENCL`, `OFXS_GPU_BACKEND_METAL`, `OFXS_GPU_BACKEND_CPP`, `OFXS_GPU_BACKEND_CUDA`, `OFXS_GPU_BACKEND_HIP` or `OFXS_GPU_BACKEND_SYCL` to 1 before the dialect header is read. For the run-time compilers, the device layer prepends the definition to the source; for C++, CUDA, HIP and SYCL, the build defines it. The dialect header stops with an error if none, or more than one, is defined.

| Macro | Meaning | OpenCL C 1.2 | MSL 3.0 | C++17 |
|---|---|---|---|---|
| `OFXS_GPU_FUNC` | Qualifier of a helper function | `static inline` (internal linkage, so that C99 inline rules need no external definition; `static` is OpenCL C 1.2, not 1.1) | `static inline` | `inline` |
| `OFXS_GPU_GLOBAL` | A pointer into an image or a buffer | `__global` | `device` | empty |
| `OFXS_GPU_CONSTANT` | A pointer to the read-only parameter block | `__constant` | `constant` | empty (the pointer is to `const`) |
| `OFXS_GPU_PRIVATE` | A pointer to a function-local variable or array | empty (private is the default) | `thread` | empty |
| `OFXS_GPU_ZERO` | The zero initializer of a local struct, written `T v = OFXS_GPU_ZERO;` | `{ 0 }`, C's universal zero initializer | `{}` | `{}` (`{ 0 }` would leave the other members to `-Wmissing-field-initializers`) |
| `OFXS_GPU_KERNEL(name)`, `OFXS_GPU_KERNEL_IDS` | Declare the kernel entry point `name`, written `OFXS_GPU_KERNEL(name)(arguments OFXS_GPU_KERNEL_IDS)`: the first macro gives the qualifier, the return type and the name, the second, after the last argument, adds the work-item position | `__kernel void name`, and nothing | `kernel void name`, and the grid position as a parameter with the thread-position-in-grid attribute | `inline void name` (inline, so that several sources of one test program can include the same kernels), and `, [[maybe_unused]] int ofxsGPUIdX, [[maybe_unused]] int ofxsGPUIdY`, so that a 1D kernel that reads one index compiles under `-Wextra -Werror` |
| `OFXS_GPU_ARG_PARAMS(type, name)` | The parameter block, always argument 0 | a `__constant` pointer to `type` | a `constant` pointer to `type`, bound at buffer index 0 | a pointer to `const type` |
| `OFXS_GPU_ARG_BUFFER(type, name, index)` | A buffer argument at the given index (1, 2, …) | a `__global` pointer to `type` | a `device` pointer to `type`, bound at buffer index `index` | a pointer to `type` |
| `OFXS_GPU_ID_X`, `OFXS_GPU_ID_Y` | The work item's position in the launch grid, as `int`, from 0 | from the global id of dimensions 0 and 1 | from the grid position parameter | `ofxsGPUIdX`, `ofxsGPUIdY` |
| `OFXS_GPU_INT64`, `OFXS_GPU_UINT8`, `OFXS_GPU_UINT16` | Integer types of fixed width | `long`, `uchar`, `ushort` | `long`, `uchar`, `ushort` | `long long`, `unsigned char`, `unsigned short`, which the header checks are 8, 1 and 2 bytes |
| `OFXS_GPU_FLT_MAX`, `OFXS_GPU_FLT_MIN`, `OFXS_GPU_FLT_EPSILON`, `OFXS_GPU_INFINITY` | Float constants | the built-in constants | the MSL constants | the first three as decimal literals of nine significant digits, which the header checks against `<cfloat>`, and `HUGE_VALF` |
| `OFXS_GPU_TABLE` | The storage of a program-scope read-only table, written `OFXS_GPU_TABLE float name[n] = { … };` (`OFXS_GPU_TABLE const float` is also well-formed on every backend). Helpers read it directly or through an `OFXS_GPU_CONSTANT` pointer. | `__constant` (OpenCL C 1.2's program-scope variables are in the constant address space) | `constant` | `static constexpr` (not `static const`, which would make `const const` of the second spelling) |
| `OFXS_GPU_NAN` | A quiet NaN, for the results that the CPU code makes NaN | `NAN` | `NAN` | `NAN` |

Example: `OFXS_GPU_KERNEL(ofxsGPUCopyMaskMix)(OFXS_GPU_ARG_PARAMS(OfxsGPUCopyParams, p), OFXS_GPU_ARG_BUFFER(const OFXS_GPU_UINT8, src, 1), OFXS_GPU_ARG_BUFFER(const OFXS_GPU_UINT8, orig, 2), OFXS_GPU_ARG_BUFFER(const OFXS_GPU_UINT8, mask, 3), OFXS_GPU_ARG_BUFFER(OFXS_GPU_UINT8, dst, 4) OFXS_GPU_KERNEL_IDS)`, the kernel of [Section 9.3](#93-the-unpremultiply-mask-mix-and-premultiply-stage).

Every backend uses explicit buffer indices, rather than argument order alone, so that the host code binds arguments the same way on all of them: index 0 is the parameter block, and the other buffers follow. On Metal, the index is the buffer-index attribute. On OpenCL and CUDA, it is the argument position, which the macro order must match: a kernel's buffer arguments have the indices 1, 2, 3… in order.

`OFXS_GPU_ID_X` and `OFXS_GPU_ID_Y` may be used only in a kernel body; helpers receive coordinates as arguments.

**The C++-family backends.** The C++ reference, CUDA, HIP and SYCL share a base header, `gpu/ofxsGPUCompatCPPFamily.h`: pointers have no address space there, so `OFXS_GPU_GLOBAL`, `OFXS_GPU_CONSTANT` and `OFXS_GPU_PRIVATE` are empty, and the arguments are plain pointers. These macros qualify pointers only, never the storage of a variable, which matters on CUDA, whose `__constant__` is a storage class. The pointer, argument, integer and constant macros thus have one spelling for the four backends. The integer types are built-in types and the float constants decimal literals, so that the base includes no standard header: the layer compiles CUDA, HIP and SYCL ahead of time, and the inliner leaves their headers out ([Section 5](#5-embedding-the-kernels-with-cmake)), but a run-time CUDA or HIP compile (NVRTC, hiprtc) would have to inline the backend's header and this base, and its compiler might have no `<cstdint>` or `<cfloat>`. Each backend's header adds the rest. Each of them exists:

| Macro | CUDA | HIP | SYCL 2020 |
|---|---|---|---|
| `OFXS_GPU_FUNC` | `__device__ inline __attribute__((always_inline))`: the helpers forced inline (below) | as CUDA | `inline` |
| `OFXS_GPU_KERNEL(name)`, `OFXS_GPU_KERNEL_IDS` | `extern "C" __global__ void name`, so that `cuModuleGetFunction` finds the kernel by its plain name, and nothing | as CUDA, for `hipModuleGetFunction` | as the C++ reference: an inline function with the two indices last. For each kernel of a program, the build generates a host function that submits a `parallel_for` over a two-dimensional range and calls the kernel from a lambda |
| `OFXS_GPU_ID_X`, `OFXS_GPU_ID_Y` | `blockIdx.x * blockDim.x + threadIdx.x`, and the same in y, as `int` | as CUDA | dimension 1 of the work item's id for x, dimension 0 for y (below) |
| `OFXS_GPU_TABLE` | `static __device__ constexpr` | as CUDA | `static constexpr` |
| Math | float wrappers of the `f`-suffixed device functions (`sqrtf`, `fmaf`, …), as the C++ reference's wrap `std::` | as CUDA | float wrappers of the precise `sycl::` functions, never `sycl::native::` or `sycl::half_precision::` |

**Forced inlining on CUDA and HIP.** `OFXS_GPU_FUNC` forces inlining on CUDA, and on HIP, which shares its header, to avoid a defect of the PTX assembler of CUDA 13, NVIDIA's `ptxas`, which the driver's JIT compiler uses. Where clang 18 keeps some of `ofxsGPUTransformFeline`'s helpers as calls, at `-O1` to `-O3`, the driver's compilation of its PTX (driver 580.196.11 on an NVIDIA A10G, CUDA 13.0) gives a kernel in which the threads of one warp lose their pixel's store: in that warp, the lanes split between three paths (no footprint, an aligned footprint and the general probe path), and those of the general path never reach the final store after their call to `ofxsGPUFeline`. `functional_gpu_resample_device_cuda` found such pixels in 4 of its checks at `-O3` and in 63 at `-O1` and `-O2`. The same PTX, assembled ahead of time, gives every pixel with `ptxas` 12.9.86 (at its default level and at `-O0`) and with `ptxas` 13.5.79 at `-O0`; `ptxas` 13.0.88 and 13.5.79 at their default level lose 18 pixels of a reduced render, as the driver does, and 13.5.79 at `-O1` loses one. It is not the stack (the frame is statically sized, and a stack limit of 64 KB changes nothing) or the calls' `.uni` flag (plain calls give the same result); `compute-sanitizer`'s memcheck finds no error, and the C++ reference build of the same kernel shows no fault under AddressSanitizer and UndefinedBehaviorSanitizer (float-cast-overflow included). These runs used NVIDIA's tools as black boxes and read only the PTX of SupportExt's own source. The defect is described in [openfx-supportext#527](https://github.com/NatronGitHub/openfx-supportext/issues/527). Forced inlining gives the PTX another shape. On the reduced render (the failing Feline case alone, launched through the driver API), ptxas 12.9.86, 13.0.88 and 13.5.79 and the driver's JIT all assemble that PTX correctly; the full resampling tests have run with forced inlining only through the driver's JIT, where every check passes. Not every call goes: the math functions of LLVM libc that the kernels call (`ofxsCUDA_sinpif`, `ofxsCUDA_cospif` and `ofxsCUDA_logf`, which are not `OFXS_GPU_FUNC`) stay calls, 103 of them in the five resampling kernels (None 6, Supersampling 6, Exact 22, Rows 6 and Feline 63). Inlining also made the kernels' frames smaller (Feline's from 5,992 to 5,336 bytes, Exact's from 4,024 to 3,584, without spills either way), but the resampling kernels' PTX grew from 1.5 MB to 5.4 MB, which lengthens its first load ([Section 6.5](#65-cuda)). Since the user's driver assembles the PTX with its own `ptxas`, a later driver may bring the defect back with another kernel shape, which is why the CUDA kernels are run on a GPU for every change to them ([Section 11](#11-test-plan)). On HIP, the forced inlining is untested: no build compiles HIP yet. The OpenCL (on the same A10G) and Metal builds pass the same checks without it.

**The motion blur calls the sample at one place.** Since every call of a forced-inline function is a copy of its code, a kernel that calls a large one twice holds it twice, and clang and the driver each compile both. The motion blur kernels computed the sample at two places, the second with its limits where the first result is NaN: they now do it in a loop of two passes, which takes 38 to 50 % off their PTX ([doc/gpu-filters.md](gpu-filters.md), Section 7.4). The loop has a fixed number of passes, because with a `for (;;)` that the pixels leave at different passes, Metal on an Apple M5 Pro (macOS 27.3) gave wrong sums. A smaller kernel isn't always a better one, so each such change is timed. Two others were measured on the A10G and left out: one call of Exact's sum in Feline, which took a third of its PTX and made it 3 % slower on CUDA, and its motion blur about 9 %; and the box integral of Exact's box mean in a loop, which took 8 % of Exact's PTX and made it 23 % slower on OpenCL with Lanczos6.

**SYCL's dimension order.** In SYCL, the right-most term of a multi-dimensional range varies fastest in its linearization: an element `id{id0, id1}` of a `range{r0, r1}` is at `id1 + id0 · r1` ([SYCL](#ref-sycl), §3.11.1, "Linearization"). So x, which varies fastest in an image's rows, is dimension 1 and y dimension 0, or adjacent work items would read samples a row apart.

The dialect's macros are not variadic, and kernel sources must not define variadic macros either: OpenCL C 1.2 does not support them (Section 6.9 of the OpenCL C 1.2 specification, Restrictions). Some compilers reject them, while clang accepts them as an extension and warns only with `-pedantic`, which the dialect test therefore uses ([Section 11](#11-test-plan)). This is why the kernel's arguments follow `OFXS_GPU_KERNEL(name)` instead of being its arguments.

**The launch window.** Every parameter block begins with an `OfxsGPUWindow` member, `win`, holding the launch window $x_1, y_1, x_2, y_2$ in pixel coordinates. The layer fills it for each launch from the window it is given: usually the render window, or another rectangle for an intermediate pass ([Section 9.4](#94-the-separable-1d-pass)). A kernel computes its pixel as `win.x1` plus the x index and `win.y1` plus the y index. It returns at once when the pixel is at or beyond `win.x2` or `win.y2`, because OpenCL and CUDA may round the grid up to a multiple of the work-group size. No backend uses a grid offset: Metal's dispatch has none, and OpenCL's global work offset is not used, so that all backends compute pixels the same way.

In C++, the kernels and the dialect's helpers are compiled inside namespace `OFX::GPUReference`, so that their names cannot collide with the plug-in's. The namespace comes from where they are included ([Section 10](#10-the-c-reference-build)): the C++ compatibility header and `gpu/ofxsGPUParams.h` are included first, at global scope, because the compatibility header includes standard headers, which cannot be included inside a namespace. The kernel sources are then included inside the namespace, where the include guards skip those two headers. The parameter blocks are therefore the same global types on the host and in the reference. A kernel is then an ordinary function of its arguments and the two indices. The reference driver of [Section 10](#10-the-c-reference-build) calls it through a lambda.

### 3.3 Dialect helpers

The dialect header defines, once for every backend, the helpers whose semantics must not depend on a backend's built-ins. The first group reproduces exactly the C++ standard library behaviour that SupportExt's CPU code relies on.

| Helper | Definition | Why |
|---|---|---|
| `ofxsGPUMinF(a, b)` | `(b < a) ? b : a` | The result of `std::min(a, b)`, NaN included: `std::min(NaN, 1)` is NaN, and `std::min(1, NaN)` is 1. |
| `ofxsGPUMaxF(a, b)` | `(a < b) ? b : a` | The result of `std::max(a, b)`: `std::max(0, NaN)` is 0, and `std::max(NaN, 0)` is NaN. |
| `ofxsGPUClampToUnit(v)` | The result of `clampToUnit` of `ofxsNonFinite.h` (0 for NaN). | Used by the mask and mix code. |
| `ofxsGPUClampToFloatRange(v)` | The result of `clampToFloatRange` of `ofxsNonFinite.h`: NaN gives 0, and $\pm\infty$ gives ±FLT_MAX. | Used for the mask sample. |
| `ofxsGPUMinI`, `ofxsGPUMaxI`, `ofxsGPUClampI`; `ofxsGPUMinI64`, `ofxsGPUMaxI64`, `ofxsGPUClampI64` | Integer versions, for `int` and for `OFXS_GPU_INT64`: six names, since the dialect has no overloading. | Used for edge clamping. |

The argument order of `ofxsGPUMinF` and `ofxsGPUMaxF` matters, as it does for the standard library: each use in a ported function keeps the order of the CPU code it reproduces.

The second group is float-float arithmetic. A float-float value is an `OfxsGPUFF` pair $(h, l)$ of floats whose exact sum is the value, with $|l|$ at most half an ulp of $h$. It carries about 48 significant bits, close to double's 53. Two error-free transformations build it [(Muller et al. 2018, §4.3 and §4.4)](#ref-muller):

- **The product.** `ofxsGPUTwoProd(a, b)` returns $h = a \cdot b$ rounded, computed as $\mathrm{fma}(a, b, 0)$ for the reason given below, and $l = \mathrm{fma}(a, b, -h)$. When nothing overflows or underflows, $l$ is exactly the rounding error of the product.
- **The sum.** `ofxsGPUTwoSum(a, b)` returns $s = a + b$ rounded, and the exact rounding error from the six-operation sum of Knuth, which needs no ordering of $a$ and $b$.

On top of them, three helpers give the sums of [Section 8](#8-precision-nan-and-determinism):

- `ofxsGPUFFAdd` adds two float-float values with the accurate double-word addition, which renormalizes both parts and whose relative error is at most $3u^2/(1 - 4u)$, less than $3u^2 + 13u^3$, with $u = 2^{-24}$ [(Joldes, Muller and Popescu 2017, Algorithm 6 and Theorem 3.1)](#ref-joldes). That bound has since been proven formally, and shown to be asymptotically optimal [(Muller and Rideau 2022, Section 2.2 and Property 2.2, p. 9:5)](#ref-muller-rideau). The simpler (sloppy) addition has no relative bound when the two values have opposite signs, so it is not used.
- `ofxsGPUFFAddProd` adds an error-free product.
- `ofxsGPUFFToFloat` rounds $h + l$ once to float.

Each step is written as its own statement.

Error-free transformations rely on each operation being rounded as written. A compiler that contracts across statements would break them: GCC's default in its GNU modes, `-ffp-contract=fast`, and nvcc's `--fmad=true` may fuse the product $h = a \cdot b$ of `ofxsGPUTwoProd` into the addition that the caller then makes of $h$, so that $h$ is no longer the rounded product whose error is $l$. Near the float overflow, that turns a finite sum into an infinity: with the reference built by clang with `-ffp-contract=fast`, 46,551 of 2,000,000 random sums of taps near FLT_MAX overflowed where the CPU's sum is finite. The helpers are therefore written so that contraction cannot change them, with no compiler option, pragma or `volatile`:

- every product that feeds a sum is an explicit `fma`, which no compiler contracts further: `ofxsGPUTwoProd` computes $h$ as $\mathrm{fma}(a, b, 0)$, which is the rounded product, except that a product of $-0$ gives $+0$. Without fast math, a compiler cannot turn it back into $a \cdot b$, since the two differ in that sign. No caller distinguishes it, since every sum starts from $+0$;
- every other step is an addition or a subtraction of two values, or a product that feeds no addition (the final scaling by a power of two), which contraction leaves alone.

With that, the same fuzz gives no class difference with `-ffp-contract=fast` either, and the tests of the C++ reference pass with clang's `-ffp-contract=fast` (a check made by hand, not a build option) and with GCC 13 at `-O2 -march=x86-64-v3`, whose default contraction is `fast`.

The third group is the summation accumulator of [Section 8.2](#82-sums-of-many-terms), `OfxsGPUSum`. It is a struct with three members: `nanFlag` (an `int`, 1 once a NaN tap has been added), `m` (an `OfxsGPUFF`, the limit coefficient of the infinite taps) and `f` (an `OfxsGPUFF`, the finite part). Since the dialect has no methods, it is used through three functions:

- `ofxsGPUSumInit` starts a sum;
- `ofxsGPUSumAdd(OFXS_GPU_PRIVATE OfxsGPUSum* s, w, v)` adds the weight $w$ (a float-float pair, already scaled by the host) times the tap $v$;
- `ofxsGPUSumResult(s, scaleUp)` gives the float result, multiplied by the exact power of two `scaleUp`.

The 1D pass, the 2D gather and the later steps' gathers all use this accumulator.

### 3.4 Math functions

Kernels call the C99 single-precision names that OpenCL C and MSL share as overloaded built-ins for `float`: `fabs`, `floor`, `ceil`, `round`, `trunc`, `sqrt`, `exp`, `exp2`, `log`, `log2`, `pow`, `sin`, `cos`, `sinpi`, `cospi`, `atan2`, `copysign`, `fma`, `fmod`, `isnan`, `isinf`, `isfinite`, `signbit`.

- **MSL:** the compatibility header includes `<metal_stdlib>`, which declares them, and makes the `metal` namespace visible. MSL 3.0 does not find `isfinite`, `isnan` and the others without that include. Under the compile options of [Section 6.4](#64-metal), the unqualified names resolve to the precise variants.
- **C++:** the compatibility header defines float-only wrappers in the reference namespace, one per function, such as `float pow(float, float)`. It does not bring in the standard library's overload sets, whose integer overloads promote to double: with `using std::pow`, `pow(v, 2)` computes in double, while OpenCL and MSL convert the 2 to float. C++17 has no `sinpi` and `cospi`: the wrappers reduce $x$ exactly in double to $r \in [-1/2, 1/2]$ and round the double sine of $\pi r$ to float, which is within an ulp and exactly 0 at the zeros ([GPU filters and the Transform3x3 path, Section 4.1](gpu-filters.md#41-weights-in-the-kernel)).

No compatibility header replaces a function by a faster, less accurate variant.

`fma` is correctly rounded on every backend:

- **OpenCL C 1.2:** required by its ulp table (§7.4).
- **C++:** `std::fma` is correctly rounded, as in C99.
- **MSL:** measured bit-identical to a correctly rounded fma on 1,048,576 random triples, a third of them with cancellation ($c = -a b$), on an Apple M5 Pro, macOS 27.3, MSL 3.0, in safe mode (and also in fast mode).

`isnan` and `isinf` return an `int` in OpenCL C and a `bool` in MSL and C++; kernels use them only as conditions. A test kernel checks on every backend that `isnan`, `isinf`, comparisons with NaN, `copysign` on zeros, `fma`, and the division of a finite value by zero behave as IEEE 754 says ([Section 11](#11-test-plan)).

### 3.5 Local memory, barriers and sub-groups

The basic kernels use no local memory, barrier or sub-group operation, and the dialect forbids them for now. The kernels that will need them, such as reductions and tiled filters, follow this design, so that adding them changes no rule above.

- **Local memory** is declared as arrays of a compile-time size at kernel scope, which every backend allows, and passed to helpers as pointer arguments, qualified by a new macro for its address space: `__local` in OpenCL C, `threadgroup` in MSL, empty in the C++ family (CUDA declares the array `__shared__`, SYCL obtains it from the group). OpenCL C 1.2 requires its `__local` variables at kernel function scope ([OpenCL 1.2](#ref-opencl12), OpenCL C §6.5.2), so a helper never declares one. Apple's GPUs allow at most 32 KB of it per threadgroup ([Section 6.4](#64-metal)).
- **Barriers** go through one macro too, at the points where every work item of the group reaches them. The C++ reference runs one work item at a time, so the first kernel with a barrier also brings a reference that runs a group's work items phase by phase, between barriers.
- **Sub-groups.** The first kernel that uses sub-group operations brings three macros, defined on every backend at once: the width `OFXS_GPU_SUBGROUP_WIDTH` ($W$), never a literal 32; `OFXS_GPU_LANE_MASK`, the type of a mask of the lanes, an unsigned type at least as wide as `unsigned int`, so that `~` doesn't promote it to `int`; and `OFXS_GPU_LANE_MASK_BITS`, the width of that type in bits (32 or 64), a literal, since the preprocessor can't evaluate `sizeof`. An array sized by the number of sub-groups in a group needs $W$ at compile time, so it is a constant of each build, not a run-time query. A kernel whose layout depends on the width refuses the others with an `#error`. The width differs by device: 32 on CUDA; on AMD GPUs 64 for gfx9 and 32 for gfx10 and later, so that HIP's `warpSize` "should not be assumed" and, since ROCm 7.0, is not a compile-time constant on the host ([ROCm](#ref-rocm), built-in constants, `warpSize`), and each HIP code object, built for one GPU architecture, fixes its own; on Intel GPUs 8, 16 or 32, which the compiler chooses unless the kernel requires one ([Intel sub-groups](#ref-intel-sg)); on SYCL, the size that the kernel requires with `[[sycl::reqd_sub_group_size(N)]]`; on OpenCL C 1.2, which has no sub-groups, and in the C++ reference, which runs one work item at a time, 1. On Metal the SIMD-group width is known only from a built pipeline (`MTLComputePipelineState.threadExecutionWidth`; `MTLDevice` has no such property), so the device layer would build a first pipeline, read the width, and prepend the macro to the source of the real build, as it prepends the backend macro. Since `threadExecutionWidth` belongs to each pipeline, not to the device, the layer will then check that every pipeline of the real build has the prepended width, and refuse the device otherwise (`kOfxStatGPURenderFailed`, so that the render falls back to the CPU). Lane masks are 64-bit on HIP on every device, the high bits unused on 32-lane ones ([ROCm](#ref-rocm), warp cross-lane functions), and 32-bit on CUDA. Kernels follow four rules:
  - **Partial sub-groups.** The last sub-group of a work-group can be partial when $W$ doesn't divide the work-group size $G$ (OpenCL's `get_sub_group_size` can be less than `get_max_sub_group_size`, SYCL's `sub_group::get_local_range()` likewise, and a CUDA block whose size isn't a multiple of 32 ends with a partial warp). An array indexed by sub-group therefore has $\lceil G / W \rceil$ entries, and a kernel never assumes that every lane is present, unless its launch uses a work-group size that is a multiple of $W$.
  - **Any width.** A kernel doesn't assume that $W$ is a power of two: no API above promises it.
  - **The full mask.** The mask of all $W$ lanes is `~(OFXS_GPU_LANE_MASK)0 >> (OFXS_GPU_LANE_MASK_BITS - W)`, never `((OFXS_GPU_LANE_MASK)1 << W) - 1`, which is undefined when $W$ is the mask's width (32 on CUDA, 64 on AMD's wave64).
  - **The width fits the mask.** The dialect header will check `#if OFXS_GPU_SUBGROUP_WIDTH > OFXS_GPU_LANE_MASK_BITS` with an `#error`, since a device whose sub-groups are wider than the mask can't be described by it. The check is in the preprocessor because OpenCL C 1.2 has no `static_assert`, and MSL needs it too.

Atomic sums stay forbidden ([R10](#1-requirements)): a reduction combines its partial sums in a fixed order, through local memory and barriers.

## 4. Parameters, images and buffers

A kernel needs its numeric parameters, the descriptions of its images, and the buffers that hold the samples and the tables. A layer that compiles for many devices needs one way to reach parameters that works on all of them. Some devices hold parameters in a special constant memory, some in an argument structure, and the CPU in an ordinary structure. Here OpenCL C 1.2 decides, because it has no writable program-scope variables, so the parameters cannot be a global of the program. They are therefore one parameter block, passed as argument 0 of every kernel and as an explicit argument to every helper that needs it. The pointer to it carries the address space that the dialect macro gives. The same `p->field` syntax then reads it on every backend, with no accessor macro.

The explicit pointer is chosen over the two other ways in which multi-backend kernels reach their parameters. Module-level constant variables, written before each launch (CUDA's constant memory), are not reentrant when two renders share a context, and OpenCL C 1.2 can't write them. Wrapping the whole kernel source in a class whose members are the parameters, which MSL and SYCL would accept, doesn't compile as OpenCL C 1.2, which has no classes. The pointer costs one argument, which every helper that needs parameters takes anyway.

### 4.1 Parameter blocks and tables

Each kernel has its own parameter block type, declared in `gpu/ofxsGPUParams.h` so that the kernels and the host code share it. That header includes nothing and uses no dialect macro, so that the host's C++ includes it as it is. Its layout must be identical in C++ on the host and in every device language. Blocks therefore contain only 4-byte members: `int`, `unsigned int`, `float`, and fixed-size arrays and nested `typedef struct`s of them. They have no `bool`, pointer, `double`, 8-byte integer, vector type or padding.

The first member of every block is the `OfxsGPUWindow` of [Section 3.2](#32-the-macros-of-the-compatibility-headers). The host code checks the size and the offsets of every member with `static_assert` against the expected values, and each backend's test kernel reads a block back and compares it field by field ([Section 11](#11-test-plan)).

The host passes the block by copying it:

- **OpenCL:** in a small read-only buffer, taken from the pool of [Section 4.3](#43-scratch-and-uploaded-buffers) or created, and filled by a non-blocking `clEnqueueWriteBuffer` from a copy that the render keeps until the write has run, so the caller's block can go out of scope.
- **Metal:** with `setBytes`, which copies it into the command stream.
- **CUDA:** in a stream-ordered allocation, written on the stream by the upload kernel, which takes the words by value ([Section 6.5](#65-cuda)).

Blocks stay under 4 KB, checked by `static_assert`. That keeps them within Apple's guidance to use `setBytes` for single-use data under 4 KB, and far inside OpenCL's guaranteed minimum `CL_DEVICE_MAX_CONSTANT_BUFFER_SIZE` of 64 KB. The block is the only `__constant` argument of a kernel, well inside `CL_DEVICE_MAX_CONSTANT_ARGS`, whose minimum is 8.

Variable-length data goes in its own read-only global buffer argument, never in the block. Such data includes a filter's weights and a gather's taps, which are uploaded by the host ([Section 6.1](#61-the-interface)). Their layouts, also in `gpu/ofxsGPUParams.h`, follow the same 4-byte rule:

| Table | Entry layout |
|---|---|
| 1D weights | `OfxsGPUWeight`: `hi`, `lo` (float, float). The weight $w$, computed by the plug-in in double, is $hi + lo$ with $hi = \mathrm{float}(w)$ and $lo = \mathrm{float}(w - hi)$, so the GPU has about 48 bits of each weight. |
| 2D taps | `OfxsGPUTap`: `dx`, `dy` (int, int), `hi`, `lo` (float, float). |

Table lengths, radii and scales are members of the block.

### 4.2 Image descriptors

A parameter block describes each image by an `OfxsGPUImageDesc` with these members:

| Member | Meaning |
|---|---|
| `x1`, `y1`, `x2`, `y2` | The image's `kOfxImagePropBounds`, in pixels: $x_1 \le x \lt x_2$, $y_1 \le y \lt y_2$. Empty bounds, or no image (an unconnected clip), are $x_1 = x_2$, and every fetch is then black. |
| `rowStride` | The row bytes divided by the size of a sample: the distance, in samples, from a row to the row above it. Always positive for GPU buffers. |
| `nComponents` | 1 (Alpha), 2 (XY), 3 (RGB) or 4 (RGBA), from `OFX::Image::getPixelComponentCount()`. |
| `depth` | An `int` code of the dialect for 8-bit, 16-bit or float, from `OFX::Image::getPixelDepth()`. |
| `present` | 1 if the image exists, 0 for an absent image. |

An absent image binds no buffer:

- **OpenCL:** `clSetKernelArg` accepts a null value for a `__global` pointer argument ([OpenCL 1.2](#ref-opencl12), `clSetKernelArg`).
- **Metal:** binding nil at a buffer index that the kernel never reads was measured to work. The command buffer completed with no error, and with Metal API validation enabled it raised no report (Apple M5 Pro, macOS 27.3).

Kernels test `present` before any access to the buffer.

The sample $c$ of pixel $(x, y)$ is at this index from the start of the buffer:

```math
(y - y_1) \cdot \mathrm{rowStride} + (x - x_1) \cdot \mathrm{nComponents} + c
```

This is the same arithmetic as `getPixelAddress` of [ofxsPixelProcessor.h:134-153](#ref-supportext), with row 0 at the start of the buffer ([R9](#1-requirements)). The index is computed in `OFXS_GPU_INT64`, following the C++ Core Guidelines' [ES.103](https://isocpp.github.io/CppCoreGuidelines/CppCoreGuidelines#res-overflow): an 8K float RGBA image already has over $2^{27}$ samples, and a large image with padding can pass $2^{31}$.

The host code checks four things. The first two are checked when the `GPUImage` is built, the others at each launch, before it is enqueued:

- that the row bytes are positive, a multiple of the sample size, and at least a row of samples. Since every buffer is bound at offset 0, which each API aligns, every row then starts on a sample boundary, and the samples are aligned;
- that the image's depth is 8-bit, 16-bit or float and that it has 1 to 4 components;
- that the bounds of every image or scratch buffer that a launch writes contain its launch window. Inputs need no such check: the fetch makes every pixel outside their bounds black or clamps it ([Section 9.1](#91-pixel-fetch-and-store));
- that the buffer is large enough for the bounds. The buffer's size comes from `clGetMemObjectInfo` with `CL_MEM_SIZE` on OpenCL, from the buffer's `length` on Metal, and from `cuMemGetAddressRange` on CUDA.

If any check fails, the render fails with `kOfxStatGPURenderFailed` ([Section 7](#7-errors-and-fallback)).

The kernels read samples as scalars, not as vectors, so that RGB images and row strides that are not multiples of 16 bytes need no special case. Images are passed as byte pointers (`OFXS_GPU_UINT8`) with the depth in the descriptor. The fetch helper reads the sample at the right type through a cast of the pointer, which OpenCL C and MSL allow for global pointers.

### 4.3 Scratch and uploaded buffers

Multi-pass kernels need intermediate buffers on the device, and filters need their tables there. The render object of the device layer creates both on the device of the host's queue. It releases them without waiting for the queued work, in the way each API makes safe:

- **OpenCL:** reused, not released. The OpenCL specification says that a released memory object is deleted only once the commands that use it have completed ([OpenCL 1.2](#ref-opencl12), §5.4.1), so a release right after the enqueue would be safe, but NVIDIA's driver waits in `clReleaseMemObject` of any buffer that a command has used until the queue has run all its queued work, the host's included ([Section 6.3](#63-opencl)). Once the render's last command has completed (at the end of the render if it already has, else when a later GPU render of the same binary finds it so without waiting, [Section 7](#7-errors-and-fallback)), its buffers go to a pool of the context instead, tagged with the render's queue. A later render on the same queue takes a buffer from it before it allocates one: one of the same flags and of the same size class. The layer allocates every buffer at its size class, the smallest of $2^n$ and $2^{n+1/2}$ (rounded up to 256 bytes) that holds it, so that renders whose windows vary, as with pans, zooms and tiles, reuse a few classes, at most 41 % larger than they need from about 1 MB (below, the rounding to 256 bytes adds more: at most 1.5 times from 513 bytes). Only the render's own queue reuses a buffer: the in-order queue then orders its new commands after the old ones, whereas another queue, or another device of the context, would be ordered by nothing but the layer's poll, which is not a synchronization point ([OpenCL 1.2](#ref-opencl12), `clGetEventInfo`). A context's pool holds at most the larger of 256 MB and twice the largest working set (the bytes of all of a render's buffers) seen on it, and at most 1/8 of the device's memory (`CL_DEVICE_GLOBAL_MEM_SIZE`). Past that, it releases its oldest buffers, which may wait on NVIDIA, inside a render. Where one render's buffers alone exceed that 1/8, as a 4K multi-pass render's (about 530 MB) does on a 4 GB card (512 MB), every such render evicts, and waits on NVIDIA. A host that passes a new queue to every render gets no reuse at all: each render allocates, and the pool evicts once it reaches its cap. Evictions are not rare either when renders follow one another faster than the device runs them, since a render's buffers return to the pool only once its commands have completed, and the renders queued meanwhile allocate their own. On an NVIDIA A10G, in 70 runs of 200 back-to-back renders each (float RGBA scratch, a kernel of one busy iteration per pixel, on a queue that isn't held), a viewer's windows from 960x540 to 1920x1080 evicted 66 to 172 buffers per run, with at most 256 MB kept; most renders returned in 0.04 to 0.15 ms (the median), and the slowest in 15 to 35 ms, during which 46 to 103 buffers were evicted and at most one created: the slowest render waits in evictions, most likely at its start, when the poll hands the buffers of many finished renders to the pool at once (the counters span the whole render). Another job shared the A10G during these runs, so the times may be somewhat high. Random windows from 64x64 to 3840x2160 evicted 161 to 284 buffers per run, with a median of 0.12 to 0.19 ms and a slowest render of 23 to 68 ms (13 to 120 evictions during it). An allocation that fails for want of memory (`CL_MEM_OBJECT_ALLOCATION_FAILURE`, `CL_OUT_OF_RESOURCES`) at `clCreateBuffer` releases the context's pool, which may wait the same way, and is tried once more before the render fails with `kOfxStatGPUOutOfMemory`. A write or a kernel launch that fails so releases the pool too, but the render fails with `kOfxStatGPUOutOfMemory` without a retry; the host's retry, which OFX allows after that status, then finds the memory. The second case is NVIDIA's: its `clCreateBuffer` allocates no device memory, and the shortage shows at the first command that uses the buffer (on an A10G with 23 GB, buffers of 1 GB were all created, and the write or the kernel launch on the 23rd failed with `CL_MEM_OBJECT_ALLOCATION_FAILURE`). `ofxsGPUPurge()` and the last `ofxsGPUUnload()` release the whole pool, and may wait the same way; none of these releases runs code of the plug-in. Until then the pool holds device memory and a reference to the host's context: after a GPU render of a large image, its scratch buffers stay allocated while the host renders only on the CPU, until the plug-in's `purgeCaches()` calls `ofxsGPUPurge()`.
- **Metal:** a command buffer keeps a strong reference to the buffers that its encoders use, so the plug-in releases its reference after committing.
- **CUDA:** stream-ordered allocation and release on the host's stream, neither of which waits ([Section 6.5](#65-cuda)).
- **SYCL:** reused, as on OpenCL, with the same pool and rules, since `sycl::free` waits for the device's queued work ([Section 6.7](#67-sycl)).

A scratch buffer is float, with the number of components of the pass, whatever the depth of the images. A kernel sees it through an `OfxsGPUImageDesc` whose bounds are the window of the pass that writes it, with the float depth, so that a later pass fetches it like any image. The intermediate results are never quantized, as on the CPU. A scratch buffer is not zero-filled: every pass writes every sample of its launch window. On Metal it uses private storage with the default (tracked) hazard tracking.

An uploaded buffer is read-only on the device and is created from host memory during the render action:

- **OpenCL:** a `CL_MEM_READ_ONLY` buffer from the pool or `clCreateBuffer`, filled by a non-blocking `clEnqueueWriteBuffer` from a copy that the render keeps until the write has run. Never `CL_MEM_COPY_HOST_PTR`: NVIDIA's enqueue of a kernel that takes such a buffer waits until the queue has run its queued work ([Section 6.3](#63-opencl)).
- **Metal:** `newBufferWithBytes:length:options:`, which copies.
- **CUDA:** a stream-ordered allocation, written on the stream by the upload kernel, whose launches copy their arguments, so that the host memory need not outlive the call ([Section 6.5](#65-cuda)).

## 5. Embedding the kernels with CMake

OpenCL and Metal compile kernels from source at run time, and the plug-in must not depend on files installed next to it, so the kernel sources are compiled into the plug-in as strings ([R5](#1-requirements)). The run-time compilers cannot resolve quoted includes against SupportExt's source tree either, so those are resolved at build time. This section specifies the CMake helper that does both, and how the component `GPU` is built.

`cmake/SupportExt.cmake` gets the function `supportext_gpu_kernels(<target> <name> SOURCES <kernel source>... [INCLUDE_DIRECTORIES <dir>...])`. One call makes one embedded object, named `<name>` (a C++ identifier), from all the listed sources concatenated in order: one program, possibly with several kernels. For each call, the function adds a custom command. The command runs a CMake script at build time (`cmake -P`, so that no tool beyond CMake is needed), and the script does the following:

1. **Inlining.** It reads each source and replaces each line `#include "file"` by the content of that file. The file is looked up in the listed include directories and then in SupportExt's `gpu/` directory, recursively. A file is inlined only once per program: the dialect headers use include guards, and the inliner also skips a file it has already inlined. Lines `#include <…>` are left as they are. The MSL compatibility header needs `#include <metal_stdlib>`, which the Metal compiler resolves, and the OpenCL compiler never sees that line, because it sits inside the Metal-only `#if` block. A stray angle include elsewhere fails the PoCL or Metal build in CI.
2. **What is not inlined.** It does not inline `ofxsGPUCompatCPP.h`, `ofxsGPUCompatCUDA.h`, `ofxsGPUCompatHIP.h` and `ofxsGPUCompatSYCL.h`, which no run-time compiler uses: their include lines, inside inactive `#if` blocks, are left in place. A run-time CUDA or HIP compile would lift that exclusion, and also inline the C++-family base, which is why the base includes nothing. The inliner evaluates no `#if`, so this is a fixed list of file names.
3. **Line directives.** It surrounds each inlined file with `#line` directives that give the original file name and line number, so that a run-time compiler's error messages point at the real source. The names are relative to the include directory they were found in, never absolute build paths, so that builds stay reproducible and paths do not leak into the binary.
4. **The generated source.** It writes a C++ source file in the build tree. That file defines an object `OFX::GPUKernels::<name>` of type `OFX::GPUKernelSource`, which the plug-in's sources declare with `OFXS_GPU_DECLARE_KERNELS(<name>)` from `ofxsGPU.h`, with:
   - the text as an array of bytes ending in a NUL, rather than as a string literal, which MSVC limits in length;
   - the length of the text, without the NUL;
   - the SHA-256 of the text, computed with CMake's `string(SHA256)`.
5. **Dependencies.** It writes a depfile listing every inlined file, and the custom command declares it with `DEPFILE`, which the Ninja generator (the project's generator) supports at the helper's CMake 3.16 minimum. With other generators, which need a newer CMake for `DEPFILE`, the command instead depends on every file of the include directories and of `gpu/`, globbed at configure time with `CONFIGURE_DEPENDS`.

**A program holds no slow kernel that it doesn't launch.** A run-time compiler builds every kernel of a program before the first launch of any of them, and NVIDIA's OpenCL compiler takes tens of seconds for a large one: on a Tesla T4, with an empty driver cache, a program of `ofxsGPUResample.h` alone took 38.2 s when that header still defined the five resampling kernels below (the driver keeps the result in its disk cache, so that later processes take a fraction of a second). Without them, the header adds no kernel, and a program takes the time of its own kernels and of the functions that they call: on the same GPU, on a busy host, a program of three such kernels, which call the resampling functions, took 14 s of compile time instead of 83 s. So no kernel that a plug-in doesn't launch is in its program, but the small ones of `ofxsGPUBasics.h`, and the kernels of `gpu/` are in headers of their own, one kernel per header, named after the kernel: `ofxsGPUTransformNone.h`, `ofxsGPUTransformSuper.h`, `ofxsGPUTransformExact.h`, `ofxsGPUTransformFeline.h` and `ofxsGPUTransformRows.h`, the per-pixel paths of the resampling filters, and Transform3x3's motion blur, one kernel per path (`ofxsGPUTransformMotionBlurNone.h`, `ofxsGPUTransformMotionBlurSuper.h`, `ofxsGPUTransformMotionBlurExact.h` and `ofxsGPUTransformMotionBlurFeline.h`), and its copy of a pixel map, `ofxsGPUTransformPixelMap.h`. The headers of functions, such as `ofxsGPUResample.h` and `ofxsGPUTransform3x3.h`, define no kernel: a plug-in whose kernels call the resampling functions includes `ofxsGPUResample.h` and builds none of those kernels, and a plug-in that launches one of them lists its header in `SOURCES`. Kernels are left out by headers rather than by macros because the SYCL table of the kernels ([Section 6.7](#67-sycl)) is made from the lines that begin with `OFXS_GPU_KERNEL(`, without evaluating `#if`. `ofxsGPUBasics.h` keeps its four small kernels together (under a second, all four). No header of `gpu/` includes one that defines a kernel, which would put that kernel in the program of every source that includes it. The test `functional_gpu_kernel_headers` checks these rules on `gpu/`. A plug-in may embed several programs, one call of `supportext_gpu_kernels()` each (Transform3x3's render has eight, [doc/gpu-filters.md](gpu-filters.md), Section 7.4): the caches of [Section 6](#6-the-device-layer) key each by its own hash, a render builds a program at its first launch of one of its kernels, `ofxsGPUPurge()` releases no program, and the last `ofxsGPUUnload()` releases them all.

The function adds the generated source to `<target>`. The C++ reference build includes the kernel sources directly ([Section 10](#10-the-c-reference-build)), without the helper. At run time, the device layer prepends the backend macro (`#define OFXS_GPU_BACKEND_OPENCL 1` or the Metal one) to the text before compiling it, so one embedded string serves both run-time backends.

The component `GPU` of `supportext_add_sources()` adds `ofxsGPU.cpp`, adds `ofxsGPUOpenCL.cpp` on platforms other than Apple ([R1](#1-requirements)), and adds `ofxsGPUMetal.cpp` on Apple. All three are C++, so the consumer enables no other language: the Metal backend calls Metal through the Objective-C runtime's C functions ([Section 6.4](#64-metal)). On Apple, the component links the `Metal`, `Foundation` and `CoreFoundation` frameworks and the Objective-C runtime (`-lobjc`). Everywhere, it links `CMAKE_DL_LIBS` for the run-time loading of OpenCL, CUDA and HIP. It finds no package and needs no GPU header ([R4](#1-requirements)). A consumer that still enables `OBJCXX` for sources of its own builds as before: the component sets no Objective-C option.

The component `GPU_REFERENCE` adds the include directory of `gpu/` and the header-only reference driver to a test target, with `OFXS_GPU_BACKEND_CPP` defined on it.

The component `GPU_CUDA` adds `ofxsGPUCUDA.cpp` and defines `OFXS_GPU_HAVE_CUDA` on the target. It finds a clang with the NVPTX target (`SUPPORTEXT_CUDA_CLANG`) and stops with a message without one, and on Apple's platforms. It must come before `supportext_gpu_kernels()` on the target, which then also compiles the sources with clang (LLVM libc's float math into bitcode, then the kernels into PTX for `SUPPORTEXT_CUDA_PTX_ARCHITECTURE`, with depfiles under Ninja, then `cmake/SupportExtPTXCheck.cmake`), and embeds the PTX in the generated source as a 64-byte-aligned array of 8-byte words, which ends in a NUL (compilers take several times longer on an array of bytes) ([Section 6.5](#65-cuda)). With `SUPPORTEXT_USE_NVCC`, for private builds only, nvcc compiles them instead (`nvcc -fatbin`, `SUPPORTEXT_NVCC`) into a fat binary for `SUPPORTEXT_CUDA_ARCHITECTURES`, and CMake warns that such binaries must not be redistributed. The inliner leaves `ofxsGPUCompatCUDA.h` out of the text, as above.

The component `GPU_HIP` adds `ofxsGPUHIP.cpp` and defines `OFXS_GPU_HAVE_HIP` on the target, which must also define `OFXS_GPU_PROVISIONAL_APIS` itself ([Section 6.6](#66-hip)). It stops with a message on Apple's platforms. With `SUPPORTEXT_HIP_PLATFORM` `amd`, the default, it finds hipcc (`SUPPORTEXT_HIPCC`, else `HIP_PATH`, `ROCM_PATH`, `/opt/rocm` or the `PATH`); with `nvidia`, which needs `SUPPORTEXT_USE_NVCC` (private builds only), HIP's headers (`SUPPORTEXT_HIP_INCLUDE_DIR`, found from the same variables) and nvcc, as `GPU_CUDA` finds it. It must come before `supportext_gpu_kernels()` on the target, which then also compiles the sources for HIP and embeds the result next to CUDA's binary, if any.

The component `GPU_SYCL` adds `ofxsGPUSYCL.cpp`, defines `OFXS_GPU_HAVE_SYCL` on the target, which must also define `OFXS_GPU_PROVISIONAL_APIS` itself, finds AdaptiveCpp and makes `acpp` compile and link the whole target ([Section 6.7](#67-sycl)). It stops with a message on Apple's platforms, and must come before `supportext_gpu_kernels()` on the target, which then also writes the SYCL source of the kernels and adds it to the target.

## 6. The device layer

The device layer is the only code that talks to a GPU API. It is thin on purpose: a render object per render action, a program cache per device, and one implementation per backend behind the same interface. A layer that owned its devices would need an abstract device, a queue that enqueues kernels, and device memory objects, each implemented per backend. SupportExt needs much less, because the host owns the device, the context and the queue, and the plug-in only enqueues work on them.

### 6.1 The interface

The interface in `ofxsGPU.h`, in namespace `OFX`, is plain C++ ([C++ Core Guidelines I.4](https://isocpp.github.io/CppCoreGuidelines/CppCoreGuidelines#ri-typed) for its typed arguments). It includes no OpenCL, Metal or CUDA header, and passes the APIs' handles as `void*`.

| Name | Kind | Role |
|---|---|---|
| `GPUApiEnum` | enum class | `eGPUApiNone`, `eGPUApiOpenCL`, `eGPUApiMetal`, `eGPUApiCUDA`, and `eGPUApiHIP` and `eGPUApiSYCL`, provisional ([Sections 6.6](#66-hip) and [6.7](#67-sycl)). |
| `GPUApiSet` | class | A set of `GPUApiEnum` values, built from a list (`GPUApiSet{eGPUApiOpenCL, eGPUApiMetal}`). It and `GPUApiEnum` are in `ofxsGPUApi.h`, which `ofxsGPU.h` includes and which needs nothing else, so that `GPUInstanceDecision` takes a set without the layer. |
| `ofxsGPULoad()`, `ofxsGPUUnload()` | functions | Called from each plug-in factory's `load()` and `unload()`. A binary such as openfx-misc's holds many plug-ins that share SupportExt's statics, and each gets its own unload action, so the layer counts the calls. `ofxsGPULoad()` is the last statement of a factory's `load()`, so that a `load()` that throws before it adds no count, as the Support library's own count does for a failed load. `ofxsGPUUnload()` ignores an unload at a count of 0, which a host may send after a failed load. At the last unload, it releases every cached program and pipeline, the submissions kept and the OpenCL buffer pool ([Sections 4.3](#43-scratch-and-uploaded-buffers) and [7](#7-errors-and-fallback)). It never does so from a static destructor, because at process exit the GPU libraries may already be gone. The OpenCL and CUDA libraries are never unloaded, because the host keeps them loaded anyway. |
| `ofxsGPUPurge()` | function | Called from each plug-in's `purgeCaches()`. It releases the buffers that the layer keeps for reuse (the OpenCL pool of [Section 4.3](#43-scratch-and-uploaded-buffers); Metal keeps none) and the finished renders' submissions ([Section 7](#7-errors-and-fallback)). It may wait in the driver, since NVIDIA's release of a buffer waits until its queue has run its queued work, and runs no code of the plug-in. |
| `ofxsGPUDescribe(desc, apis)` | function | In describe: sets the "supported" property of each API in `apis` that is compiled in and not disabled by the environment variable: `kOfxImageEffectPropOpenCLRenderSupported`, `kOfxImageEffectPropMetalRenderSupported`, and `kOfxImageEffectPropCudaRenderSupported` with `kOfxImageEffectPropCudaStreamSupported`. It leaves `kOfxImageEffectPropCPURenderSupported` at "true" ([R11](#1-requirements)). It never sets `kOfxImageEffectPropOpenCLSupported` (OpenCL images) or `kOfxImageEffectPropMetalTextureSupported`. |
| `GPUInstanceDecision` (`ofxsGPUDecision.h`, component `GPU_DECISION`) | class | Sets the same properties on an instance ([R17](#1-requirements)), through the Support library's instance setters, which don't throw on a host that doesn't know them; the provisional HIP and SYCL properties, which have no setter, are set on the instance's property set directly, without throwing. It is the only writer of an instance's properties, as `ofxsGPUDescribe` is of the descriptor's. Its constructor is given the APIs that the plug-in version's describe declared, a `GPUApiSet` such as `Transform3x3GPUApis()` (the APIs of `ofxsGPUAvailable()`: the decision needs no backend, so the caller filters), or the empty set for a version that declares none. It doesn't read them from the instance: OFX 1.5.1 lists these properties on descriptors only, upstream OFX's `main` marks them optional on an instance, and OFX 1.5.1's HostSupport gives the instance "false" whatever the descriptor declared ([GPU filters and the Transform3x3 path, Section 9.1](gpu-filters.md#91-what-ofx-says-and-what-hosts-do)). It declares those APIs "false" while the instance's parameters select a CPU-only path, and "true" otherwise. It writes only the APIs of the set that it is given, and doesn't filter them, so an instance declares no API that its descriptor left out as long as its plug-in gives the decision the set that its describe gave to `ofxsGPUDescribe`. Upstream OFX allows this: its `main` says, for each of these properties, "An instance inherits the value set on the plug-in descriptor until the plug-in sets this property on the instance" ([OFX GPU](#ref-ofx-gpu)). OFX 1.5.1 doesn't say it: it lists the OpenCL, Metal and CUDA properties on "plug-in descriptor (read/write), host descriptor (read only)", and only the OpenGL one also on "plug-in instance change (read/write)" ([OFX 1.5.1](#ref-ofx-151)), so a host of OFX 1.4 or 1.5.1 may ignore the instance's value. Its rules are Choice options that need the CPU, or predicates of the render time with the parameters that they read; `changedParam` and `changedClip` update the properties. Its render check refuses a GPU render that the rules or the declared APIs don't allow, with `kOfxStatGPURenderFailed`, from the render arguments' enabled flags, whatever the instance's properties hold. It needs no backend ([GPU filters and the Transform3x3 path, Section 9](gpu-filters.md#9-the-per-instance-gpu-decision)). |
| `ofxsGPUApiFromArgs(args)` | function | In render: the API that the host enabled for this render, from `RenderArguments` (`isEnabledOpenCLRender`, `isEnabledMetalRender`, `isEnabledCudaRender`), or `eGPUApiNone` for a CPU render. It throws a `GPUError` with `kOfxStatGPURenderFailed` in these cases: a Metal texture render (`isEnabledMetalTextureRender`), checked first, since OFX has `kOfxImageEffectPropMetalEnabled` at 0 for such a render and its images are textures, which a CPU render must never read as pixels; more than one API enabled; an API that the plug-in did not declare, or that the environment variable disables (a host may reuse a description cached before the variable was set). An image passed as an OpenCL image (`getOpenCLImage()` not null) fails when its `GPUImage` is built, since the render arguments hold no image. The declared APIs are those of every `ofxsGPUDescribe` call in the binary, because the render arguments do not say which plug-in renders. |
| `GPURender` | class | One per GPU render action, built from the render arguments. Its constructor fails with `kOfxStatGPURenderFailed` where the API's library does not load or the device or queue fails the checks of its backend. It holds the host's queue or stream, the device found from it, and the render's scratch and uploaded buffers, and it launches the kernels. A second constructor takes the queue or stream itself, for the APIs whose queue the Support library's `RenderArguments` doesn't carry. It releases everything in its destructor, which does not throw, and which submits nothing that the API lets it withdraw when an exception unwinds the render ([Section 6.8](#68-the-render-flow)) ([C++ Core Guidelines R.1](https://isocpp.github.io/CppCoreGuidelines/CppCoreGuidelines#rr-raii) and [E.16](https://isocpp.github.io/CppCoreGuidelines/CppCoreGuidelines#re-never-fail)). Not copyable. |
| `GPUImage` | class | Built from an `OFX::Image*` (null for an absent image). It holds the buffer handle (`getPixelData()`, which is then a `cl_mem`, an `id<MTLBuffer>`, a CUDA or HIP device pointer, or a SYCL USM device pointer) and the descriptor of [Section 4.2](#42-image-descriptors), once that section's checks have passed. |
| `GPUBuffer` | class | A handle to a scratch or an uploaded buffer, owned by its `GPURender`. |
| `GPUArg` | class | An argument of a launch, made implicitly from a `GPUImage` or a `GPUBuffer`, or by `ofxsGPUOutput()` for one that the kernel writes. It refers to its image or buffer, so it lives only in a launch's brace list; its members are private. |
| `GPURender::scratch(bounds, nComponents)` | method | Returns a `GPUBuffer` for a float scratch buffer over `bounds`, with its descriptor ([Section 4.3](#43-scratch-and-uploaded-buffers)). Its size is checked against the device's allocation limit before it is computed, so that it can't wrap ([C++ Core Guidelines ES.103](https://isocpp.github.io/CppCoreGuidelines/CppCoreGuidelines#res-overflow)). |
| `GPURender::upload(const T* data, count)` | method template | Returns a `GPUBuffer` holding a copy of `count` table entries, for `T` one of the table types of [Section 4.1](#41-parameter-blocks-and-tables). |
| `GPURender::launch(source, kernelName, params, args, window)` | method template | Gets the program for the render's device from the cache, building it if needed. Fills `params.win` from `window` (an `OfxRectI`), binds `params` at index 0 and `args` (a brace list of `GPUImage` and `GPUBuffer`, the ones the kernel writes wrapped in `ofxsGPUOutput()`) at 1, 2, …, and enqueues a 2D grid of the window's size. It checks that each output's bounds contain the window and that each image's buffer holds its descriptor's extent. It is a template on the parameter block type, which must be trivially copyable and standard-layout, begin with its `OfxsGPUWindow win`, and be smaller than 4 kB, as the types of `gpu/ofxsGPUParams.h` are. An empty window enqueues nothing. |
| `GPURender::endGroup()` | method | Ends a group of launches that fits one launch budget, for a render whose launches together would exceed it. On Metal, it commits the launches so far in one command buffer, and the next launch starts another, which the queue executes after it ([Section 6.4](#64-metal)); on OpenCL, CUDA, HIP and SYCL, it does nothing, since each launch is already its own command of an in-order queue or stream. A later group may read the scratch buffers that an earlier group wrote, but no host image that it wrote. |
| `GPUError` | exception | Derives from `OFX::Exception::Suite`, with status `kOfxStatGPURenderFailed` or `kOfxStatGPUOutOfMemory` and a message, shared so that copying the exception can't throw ([C++ Core Guidelines E.16](https://isocpp.github.io/CppCoreGuidelines/CppCoreGuidelines#re-never-fail)). The Support library already catches that exception and returns its status to the host ([ofxsImageEffect.cpp:6065-6071](#ref-ofx-fork)), so a render needs no conversion code. |
| `GPUKernelSource` | struct | The embedded source of [Section 5](#5-embedding-the-kernels-with-cmake). |

The plug-in's render keeps its CPU branch. If `ofxsGPUApiFromArgs` gives `eGPUApiNone`, the plug-in renders on the CPU as before. Otherwise it fetches its images, whose data are then GPU handles, builds a `GPURender`, and calls the GPU functions of its kernels. A plug-in declares GPU support only for its latest major version, and never for compat options ([R15](#1-requirements)).

A separable blur, for example, renders its two passes like this; its factory calls `ofxsGPULoad()` last in `load()` and `ofxsGPUUnload()` in `unload()`, its effect overrides `purgeCaches()` to call `ofxsGPUPurge()` (every GPU plug-in does, so that a host's low-memory purge reaches the layer's buffers; `Transform3x3Plugin` does it for its subclasses), and its describe `ofxsGPUDescribe(desc, GPUApiSet{GPUApiEnum::eGPUApiOpenCL, GPUApiEnum::eGPUApiMetal})`:

```cpp
const GPUApiEnum api = ofxsGPUApiFromArgs(args);
if (api == GPUApiEnum::eGPUApiNone) {
    renderOnTheCPU(args);
    return;
}
std::unique_ptr<Image> srcImg( _srcClip->fetchImage(args.time) ), dstImg( _dstClip->fetchImage(args.time) );
const std::optional<GPUWeightTable> w = ofxsGPUWeightTable(weights); // the 2 radius + 1 weights, in double
if (!w) {
    throw GPUError(kOfxStatGPURenderFailed, "weights beyond the float range");
}
GPURender render(api, args); // every failure from here on throws a GPUError, which the Support library returns
GPUImage src( srcImg.get() ), dst( dstImg.get() );
GPUBuffer table = render.upload( w->weights.data(), w->weights.size() );
const OfxRectI edgeRect = srcImg->getBounds(); // (the source's region of definition, say)
const OfxRectI firstPass = ofxsGPUSeparableFirstPass(args.renderWindow, edgeRect, srcImg->getBounds(), radius, OFXS_GPU_EDGE_NEAREST);
GPUBuffer tmp = render.scratch(firstPass, 4);
OfxsGPUFilter1DParams h = {}; // the descriptors must match the arguments, in the kernel's order: nothing checks that
h.srcDesc = src.desc();
h.dstDesc = tmp.desc();
h.edgeRect = { edgeRect.x1, edgeRect.y1, edgeRect.x2, edgeRect.y2 };
h.edge = OFXS_GPU_EDGE_NEAREST;
h.axis = 0;
h.radius = radius;
h.reduction = OFXS_GPU_REDUCE_SUM;
h.scaleUp = w->scaleUp;
OfxsGPUFilter1DParams v = h;
v.srcDesc = tmp.desc();
v.dstDesc = dst.desc();
v.edgeRect = { tmp.desc().x1, tmp.desc().y1, tmp.desc().x2, tmp.desc().y2 };
v.axis = 1;
render.launch( GPUKernels::blurKernels, "ofxsGPUFilter1D", h, { src, table, ofxsGPUOutput(tmp) }, firstPass );
render.launch( GPUKernels::blurKernels, "ofxsGPUFilter1D", v, { tmp, table, ofxsGPUOutput(dst) }, args.renderWindow );
```

Here `blurKernels` is the plug-in's source, embedded with `supportext_gpu_kernels()` and declared with `OFXS_GPU_DECLARE_KERNELS(blurKernels)`, and the destructor of `render` submits both passes. The parameter blocks and the launches' argument lists are written separately, and must agree with the kernel's signature; typed launch helpers per basic kernel may come with the first ported plug-in.

The environment variable `OFXS_GPU_DISABLE` turns the layer off ([R14](#1-requirements)). Set to `1` or `all`, it makes the plug-ins declare no GPU API. Set to a comma-separated list of `opencl`, `metal`, `cuda`, `hip` and `sycl` (provisional APIs, Sections [6.6](#66-hip) and [6.7](#67-sycl)), in any case and with blanks around the names, it makes them leave out those APIs; an unknown name is reported once on the standard error. It is read once, at its first use, in `ofxsGPUAvailable`, which `ofxsGPUDescribe` and `ofxsGPUApiFromArgs` call, under a `std::call_once`, since a host may render with a description cached by an earlier process.

**A backend's operations.** Each backend, behind the internal interface of `ofxsGPUBackend.h`, does the following, and a new backend fills in the same list:

1. open from the host's queue or stream, and check the device and the queue;
2. check, and report in its errors and logs, the device's capabilities: correctly rounded division and square root, round to nearest, the single-allocation limit, the largest parameter block, the device's name (the device test also reports the driver's version, [Section 11](#11-test-plan));
3. get from the cache, or build, a program from an embedded source (on CUDA and HIP, its embedded binary) and its hash, with the backend's build options in the key;
4. allocate scratch buffers, and upload the tables and the parameter block;
5. launch a kernel by name over a two-dimensional window, with argument 0 the parameter block and arguments 1 to N buffers;
6. submit without waiting;
7. abandon the work on an exception;
8. log the faults that complete after the render;
9. release its cache at the last unload.

The common code marshals the arguments once, as the block's bytes and then the buffer handles with their role, written or read-only, and each backend translates that list into its API's form: `clSetKernelArg` per index on OpenCL, `setBytes` and `setBuffer` at explicit indices on Metal, and, when they come, an array of pointers for `cuLaunchKernel` and `hipModuleLaunchKernel`, or the captured values of a SYCL lambda. Each backend also maps its error codes into the two statuses of [Section 7](#7-errors-and-fallback).

### 6.2 Run-time loading

OpenCL, the CUDA driver and the HIP runtime are loaded the first time a GPU render of that API happens (SYCL's runtime is linked, [Section 6.7](#67-sycl)), and their functions are looked up by name ([R4](#1-requirements)). The library names are those that the host has already loaded, so that the plug-in gets the same library and its handles are valid:

- **Linux and the BSDs:** `dlopen("libOpenCL.so.1", RTLD_NOW | RTLD_LOCAL)`, the ICD loader, `libcuda.so.1` for CUDA, and `libamdhip64.so.7`, the runtime of ROCm 7, for HIP.
- **Windows:** `LoadLibraryExW` with `LOAD_LIBRARY_SEARCH_SYSTEM32` for `OpenCL.dll`, `nvcuda.dll` and `amdhip64_7.dll`, so that a library planted next to the host's executable is never loaded.

If loading fails, the GPU render fails with `kOfxStatGPURenderFailed`.

On Windows, with openfx's `OFX_EXTENSIONS_VEGAS` (on by default), `<windows.h>` reaches every source that includes `ofxsGPU.h`: the OpenFX C++ support's `ofxsImageEffect.h` includes it, with `NOMINMAX` (through `ofxsHWNDInteract.h`). So the host code, the `gpu/` headers and the kernel sources compiled as C++ avoid the names that the Windows headers define as macros (`small`, `near`, `far`, `min` and `max` unparenthesized), and the MSVC job checks it.

The plug-in needs the types, constants and function signatures of the APIs without their SDK headers. SupportExt declares the subset it uses itself, in its own words, from the public specifications ([OpenCL 1.2](#ref-opencl12), the [CUDA driver API](#ref-cuda) and the [HIP runtime API](#ref-hip)). The declarations cover the opaque handle types, the integer types, the constants of the queries and error codes it uses, and the function pointer types, with the calling convention of the specification. On 32-bit Windows that convention is `__stdcall`, but the plug-ins don't target 32-bit Windows, so it is the default convention on every supported platform. A comment next to each constant cites its section of the specification. The OpenCL test on PoCL catches a wrong value at run time. Metal is a system framework on macOS 14, the plug-ins' minimum, and is linked directly.

### 6.3 OpenCL

The host gives a `cl_command_queue` (`pOpenCLCmdQ`). The layer finds the context and the device with `clGetCommandQueueInfo` (`CL_QUEUE_CONTEXT`, `CL_QUEUE_DEVICE`). It checks, once per device, that the device has the full profile (`CL_DEVICE_PROFILE`, which also guarantees 64-bit integers) and supports OpenCL C 1.2 or later (`CL_DEVICE_OPENCL_C_VERSION`). It also checks, at each render, that the queue is in order (no `CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE` in `CL_QUEUE_PROPERTIES`). A device or queue that fails these checks fails the render with `kOfxStatGPURenderFailed`.

**Departures from OFX's "should".** OFX says that effects "should target OpenCL 1.1 API and OpenCL C kernel language support". The layer requires OpenCL C 1.2 instead, because the dialect needs `static` functions, which OpenCL C 1.1 does not have ([Section 3.2](#32-the-macros-of-the-compatibility-headers)), and because every current implementation is 1.2 or later: the GPU vendors' drivers and PoCL. A 1.1 device fails cleanly. OFX's "Assume an in-order command queue" is followed: the layer enqueues dependent passes one after the other, with no events or barriers, and refuses an out-of-order queue rather than handling it.

**Building.** The layer always builds its own programs ([R6](#1-requirements)). It calls `clCreateProgramWithSource` on the embedded source with the backend macro prepended, then `clBuildProgram` with these options:

- `-cl-std=CL1.2`. Without `-cl-std`, an OpenCL 2.x or 3.0 device compiles OpenCL C at the highest 1.x version it supports ([OpenCL 3.0](#ref-opencl30), `clBuildProgram`, `-cl-std`), so the option only makes that explicit.
- `-cl-fp32-correctly-rounded-divide-sqrt`. The layer requires a device that reports `CL_FP_CORRECTLY_ROUNDED_DIVIDE_SQRT` and `CL_FP_ROUND_TO_NEAREST` ([Section 8.1](#81-float-arithmetic-on-every-device)) in `CL_DEVICE_SINGLE_FP_CONFIG`, and fails the render of another with `kOfxStatGPURenderFailed`, so that the host can render it on the CPU. Without the option, OpenCL 1.2 allows 2.5 ulp for a division and 3 ulp for a square root, and that breaks the precision rule: an 8-bit copy with a mask far above 1 and no mask clamp, measured on an NVIDIA A10G without the option, amplifies one ulp of the division by the maximum code value into a full-range difference (255 against 0). The GPU vendors' desktop drivers and PoCL on x86-64 report the flag; PoCL's aarch64 CPU device (PoCL 5.0, Ubuntu 24.04) does not, and the layer refuses it.

The layer never passes any of the math options that relax IEEE semantics ([OpenCL 1.2](#ref-opencl12), §5.6.4.2 and §5.6.4.3): `-cl-fast-relaxed-math`, `-cl-finite-math-only`, `-cl-unsafe-math-optimizations`, `-cl-no-signed-zeros`, `-cl-mad-enable` and `-cl-denorms-are-zero` ([R3](#1-requirements)). With `-cl-no-signed-zeros`, for one, a compiler could turn `ofxsGPUTwoProd`'s `fma(a, b, 0)` back into a product and contract it ([Section 3.3](#33-dialect-helpers)). The options are one constant, which `functional_gpu_runtime` checks. On a build failure, it reads the build log (`CL_PROGRAM_BUILD_LOG`) and writes it once to the standard error, prefixed with `openfx-supportext: GPU:`.

**Cache.** OFX asks for "a separate set of kernels per OpenCL content", and also says "Do not retain OpenCL objects without a matching release within the render action". The layer follows the first: programs are cached in memory, keyed by the context, the device, the source's SHA-256 and the build options, so that a program built with other options is never reused. A cached program holds a reference to its context, so a context that the host releases stays alive until the last `ofxsGPUUnload()`. This departs from the second sentence, as do the event and the buffers that a render keeps (see "Objects kept past the render action" below).

Each program of the cache has its own mutex, held through a lock guard while it builds ([C++ Core Guidelines CP.20](https://isocpp.github.io/CppCoreGuidelines/CppCoreGuidelines#rconc-raii)): the first render that needs a program on a device builds it, the concurrent renders that need the same program wait for it, and the others go on in the layer; the cache's own mutex guards only its maps, and is never held through a build, which runs the driver's compiler for up to tens of seconds (Transform3x3's programs take 2 to 34 s each on NVIDIA's OpenCL with an empty driver cache, [doc/gpu-filters.md](gpu-filters.md), Section 7.4) ([CP.43](https://isocpp.github.io/CppCoreGuidelines/CppCoreGuidelines#rconc-time)). NVIDIA's OpenCL itself builds one program at a time in a process: a build that starts while another runs waits for it (measured on a Tesla T4: a small program that builds in 3.9 s alone took 22.3 s when started during the build of a larger one), so a render of one path can wait for another render's build of another path. A failed build is remembered, so that every later render fails at once instead of rebuilding, except one that failed for a shortage of memory (`CL_OUT_OF_RESOURCES`, `CL_OUT_OF_HOST_MEMORY`, `CL_MEM_OBJECT_ALLOCATION_FAILURE`), which a later render builds again: the host's retry after `kOfxStatGPUOutOfMemory`, after a device shortage (`CL_OUT_OF_RESOURCES`, `CL_MEM_OBJECT_ALLOCATION_FAILURE`) once it has released the buffer pool of [Section 4.3](#43-scratch-and-uploaded-buffers), which the layer does after leaving the program's mutex; a shortage of host memory (`CL_OUT_OF_HOST_MEMORY`) leaves the pool, whose release would free no host memory. Programs, kernels, events and memory objects are held by owning handles (`std::unique_ptr` with the library's release function as deleter) that release them in their destructors ([C++ Core Guidelines R.1](https://isocpp.github.io/CppCoreGuidelines/CppCoreGuidelines#rr-raii), [R.12](https://isocpp.github.io/CppCoreGuidelines/CppCoreGuidelines#rr-immediate-alloc)).

**Launching.** `cl_kernel` objects are not safe to share between threads that set their arguments ([OpenCL 1.2](#ref-opencl12), Appendix A.2), so the layer creates a kernel object per launch from the cached program (`clCreateKernel` is cheap). It writes the parameter block into a buffer ([Section 4.1](#41-parameter-blocks-and-tables)), sets the arguments and enqueues the kernel with `clEnqueueNDRangeKernel` over the launch window, with no global offset, and with a local size of 16 by 16 work-items, each side at most the device's `CL_DEVICE_MAX_WORK_ITEM_SIZES` for it (a larger one fails the launch with `CL_INVALID_WORK_ITEM_SIZE`, and some CPU devices allow only 1 in y), then halved (the larger side first) down to the kernel's `CL_KERNEL_WORK_GROUP_SIZE` on the device (`launchLocalSize()` in `ofxsGPUOpenCLAPI.h`); the global size is the window rounded up to whole work-groups, beyond which the kernels return ([Section 3.2](#32-the-macros-of-the-compatibility-headers)). The layer doesn't leave the local size to the driver: PoCL's CPU device then takes a small window (up to its 4096 work-items) as one work-group, which it runs on one thread with every work-item's private arrays on that thread's stack, so that a kernel with large private arrays overflows it (Exact's 386 weights per axis take about 3 KB per work-item: a 59 by 40 window crashed); and it compiles each kernel again for every local size, so for every window size. On a device of type `CL_DEVICE_TYPE_CPU`, the group has at most 64 work-items (8 by 8), since PoCL runs a group on one thread with every work-item's private arrays on its stack: the largest kernels, the motion blur's (`ofxsGPUTransformMotionBlurFeline` and the others), take about 8.4 KB per work-item (as NVIDIA's compiler reports it), so 64 work-items take about 0.54 MB, under Windows' default thread stack of 1 MB; GPUs keep 16 by 16. On an NVIDIA A10G, the resampling study's kernels (`functional_gpu_resample_device --study`) took 2 to 14 % less time with 16 × 16 work-groups than with the driver's choice, and 32 × 8 or 8 × 8 groups changed that by a few percent only (one run of each, on a shared host). It then releases the kernel object, since an enqueued kernel keeps what it needs. It never calls `clFinish`. It waits for an event only where a kept render is released, inside a render, before its writes have run, since those writes read host copies that are freed with it: when the list's bound of [Section 7](#7-errors-and-fallback) drops a running render; when a render's end can't keep its submission for want of memory; and when `clGetEventInfo` fails on a kept render's event, which a later render's start then releases. The last unload doesn't wait: it moves the copies of the renders still running into a holder that is never freed, so that the driver may read them however late ([Section 7](#7-errors-and-fallback)). To log faults that happen after the render action has returned, it keeps the last kernel's event, and polls it later without blocking, as [Section 7](#7-errors-and-fallback) describes: it registers no event callback (`clSetEventCallback`).

The render's memory objects (the parameter block of each launch, the scratch and uploaded buffers) are kept with that event, and go to the buffer pool of [Section 4.3](#43-scratch-and-uploaded-buffers) once the last kernel has completed; later renders reuse them. The specification defers the deletion of a released memory object until the commands that use it have finished ([Section 4.3](#43-scratch-and-uploaded-buffers)), and doesn't say whether the call itself waits. NVIDIA's driver waits, and not only for the commands that use the object. Measured on an NVIDIA A10G, with the queue held by a busy kernel of 1.5 s that uses none of the buffers: `clReleaseMemObject` of a buffer that no command has used returns at once, but that of a buffer used only by a read that has completed takes 1.5 s, until the busy kernel has run; and `clEnqueueNDRangeKernel` of a kernel that takes a new `CL_MEM_COPY_HOST_PTR` buffer waits as long, while a non-blocking `clEnqueueWriteBuffer` into a new or used buffer, and the enqueue of a kernel that takes it, return in 0.01 to 0.02 ms. With a kernel of about 11 ms over 1920x1080, `clReleaseMemObject` of the parameter block right after the enqueue took 10.9 ms, the time of the kernel, while `clCreateBuffer`, `clCreateKernel`, `clSetKernelArg` and `clReleaseKernel` take a few microseconds and `clEnqueueNDRangeKernel` 0.1 to 0.4 ms. Releasing a render's buffers, at the end of its launches, at its end or at a later render's start, would thus make a render wait for its own kernels and for whatever the host has queued, and the CPU and the GPU would take turns. With the pool and the writes, a render on a queue that a busy kernel holds returns in 0.03 to 0.09 ms, where the first render on it took the whole 1.5 s when it released the previous render's buffers. A release can still wait on NVIDIA, and it runs no code of the plug-in: inside a render, against OFX's "SHOULD NOT wait" ([Section 1](#1-requirements)), when a context's pool evicts its oldest buffers past its cap, when an allocation, a write or a launch that fails for want of memory releases the pool, and when the list's bound of [Section 7](#7-errors-and-fallback) drops a running render, which needs more than 64 renders unfinished; and outside one, at `ofxsGPUPurge()` and the last `ofxsGPUUnload()`. The waits for an event listed under "Launching" above add to these.

**Objects kept past the render action.** The OpenCL section of [ofxGPURender.h](#ref-ofx-gpu) says "Temporary buffers and images should not be kept past the render action" and "Do not retain OpenCL objects without a matching release within the render action". The layer keeps three things past the render action, against these two sentences:

- the cached programs, and through them the host's contexts, until the last `ofxsGPUUnload()` ("Cache" above);
- the last event of each render whose kernels haven't completed when it returns, so that their fault can be logged without a driver callback ([Section 7](#7-errors-and-fallback));
- that render's buffers, kept with its event, and then in the buffer pool for the later renders. On NVIDIA, releasing them within the render makes the render wait for its kernels and for the host's queued work, against the rule that the plug-in "SHOULD NOT wait for final asynchronous operations to complete before returning from the render action".

What is kept is bounded: the events and buffers of the renders whose kernels hadn't completed when they returned, at most 64, and per context a pool of at most the larger of 256 MB and twice the largest working set of a render, and at most 1/8 of the device's memory, all with a reference to the host's context. They stay until `ofxsGPUPurge()`, which each plug-in calls from `purgeCaches()`, the last `ofxsGPUUnload()`, or an allocation, a write or a launch that fails for want of memory ([Section 4.3](#43-scratch-and-uploaded-buffers)). The last unload also leaves, never freed, the host copies of the parameter blocks and uploads that the renders still running then are writing: the parameter blocks and uploaded tables of at most 64 renders, per last unload that finds work in flight.

A host that holds back the queue it passes, behind a user event of its own, must set that event before the render: while an enqueued command waits on an unset user event, releasing any OpenCL object other than an event is undefined behaviour ([OpenCL 1.2](#ref-opencl12), `clSetUserEventStatus`), and every render releases its kernel objects. That obligation is the host's under the specification; no plug-in that releases what it creates can avoid it.

### 6.4 Metal

The host gives an `id<MTLCommandQueue>` (`pMetalCmdQ`); the device is the queue's `device`. Images are `id<MTLBuffer>` objects, with row 0 at offset 0. The host owns its handles: the backend takes a reference of its own to the queue and the device for the render, and never releases one that it didn't take. (The one handle that it adopts without retaining is not the host's: the internal `keepSubmission()`, for the tests, takes over a reference that they give with `__bridge_retained`.)

**No Objective-C.** `ofxsGPUMetal.cpp` is C++. It sends each Metal message through `objc_msgSend`, cast to the method's own function type as the runtime requires ([Objective-C runtime](#ref-objc-runtime)): each method is declared once, with its selector from `sel_registerName` and its type as Metal's headers declare it, so that the arguments convert to the parameter types (a literal `0` is passed as an `NSUInteger`); `NSInteger` and `NSUInteger` come from the runtime's C header `objc/NSObjCRuntime.h`. It takes the two classes it instantiates, `MTLCompileOptions` and `NSAutoreleasePool`, from `objc_lookUpClass`. Metal's few constants and the `MTLSize` structure are declared in the source with their values from Metal's headers ([Metal headers](#ref-metal-headers)). It follows Cocoa's ownership rules by hand: an object from `alloc` or a `new…` method is adopted, a getter's result is retained (`CFRetain`), and each is released once (`CFRelease`); an autorelease pool (`NSAutoreleasePool`) at each entry point of the backend drains what is autoreleased in it (the getters' results, the error out-parameters, and what Metal autoreleases inside its methods) before it returns, since the host's thread may have none: the runtime would otherwise keep those objects until the thread exits, as it kept, among others, a compute context (Metal's compute command encoder) per render of the former Objective-C++ backend on a thread with no pool. `functional_gpu_runtime_pools` checks that the runtime reports no object autoreleased with no pool on the render thread ([Section 11](#11-test-plan)). It uses no block, since the layer gives Metal no completion handler ([Section 7](#7-errors-and-fallback)). So the binary that links it has no Objective-C metadata: no `__objc_*` section, which `functional_gpu_no_objc` checks with `otool -l` ([Section 11](#11-test-plan)). The metadata can keep an image loaded. openfx's plug-in unload test (`plugin-unload-test`) checks the unload of a bundle (`MH_BUNDLE`, as plug-ins are) with Objective-C metadata as of any other binary, and doesn't check that of a binary with Swift metadata, or of one with Objective-C metadata that isn't a bundle, which dyld never unloads: it reports "unload not checked" for them ([Unload test](#ref-unload-test)). On macOS 27.3, a dynamic library that has it stays loaded after `dlclose`, whereas a bundle, as a plug-in is, was unloaded, and on macOS 15 so was the test module of the former backend, a bundle; macOS 14 was not measured ([Measurements](#ref-measurements)). Without the metadata, the unload check runs, whatever the macOS version's rule.

**Metal's threads.** On the threads that the layer doesn't create, the runtime reports 41 or 42 objects autoreleased with no pool per run of `functional_gpu_runtime` under `OBJC_DEBUG_MISSING_POOLS`, all of them objects of the device's class ([Measurements](#ref-measurements)): about one per buffer that a render makes, since a program that renders 1000 times with one upload and one scratch buffer on a thread of its own gets 2004 reports on two threads that neither it nor the layer creates. Its idle main thread gets others, 363 with this release order and 236 with the variant below, which therefore don't come from the release order. A command buffer holds strong references to the resources it uses ([Metal command buffers](#ref-metal-command-buffers)), and the layer releases its own references to a render's buffers after the commit, so the command buffer holds the last references, and the buffers are released wherever Metal drops them, outside the layer's pools. Those objects are leaked only because that debug mode leaks what it reports ("just leaking", its report says): without it, the device's retain count and the process's footprint stay flat over 20000 renders. Keeping a render's buffers until a later poll finds its command buffer done, and releasing them there in a pool, removes the reports (1 per run), but each plug-in binary would then hold its last render's buffers while the host is idle, 266 MB of device memory after a 4K float render. So the layer doesn't.

**Building.** The library is built from the embedded source, with the backend macro prepended, by `newLibraryWithSource:options:error:` on the queue's device. The compile options are:

- `languageVersion` set explicitly to MSL 3.0, which macOS 13 and later have, and so the plug-ins' macOS 14 minimum;
- on macOS 15 and later, `mathMode` safe and `mathFloatingPointFunctions` precise;
- on macOS 14, `fastMathEnabled` NO ([R3](#1-requirements)).

The backend checks the OS version at run time (`__builtin_available`) and sends the messages by name, so it builds with any SDK, and sets `mathMode` and `mathFloatingPointFunctions` on macOS 15 and later whatever the SDK; `fastMathEnabled` is deprecated from macOS 15, and the Metal headers keep it as an alternative.

The SDK's header documents that `fastMathEnabled` defaults to YES and is deprecated from macOS 15 in favour of `mathMode` ([Metal headers](#ref-metal-headers)). It also documents that `mathFloatingPointFunctions` defaults to fast, and that the default of `mathMode` "depends on the language standard version". A test on an Apple M5 Pro (macOS 27.3) settles the rest:

- with `languageVersion` 3.0 and the compile options left at their defaults, `isnan(0.0f / 0.0f)` is false, so the default is fast;
- with `mathMode` safe, it is true;
- with `mathMode` fast, it is false again.

So `mathMode` takes effect with MSL 3.0, and leaving it unset is a bug. Each kernel's `MTLComputePipelineState` is created from the library with `newComputePipelineStateWithFunction:error:`.

**Cache.** Libraries and pipelines are cached in memory, keyed by the device's `registryID`, the source hash, the compile options (which differ between macOS 14 and later versions) and the kernel name. As on OpenCL, each entry has its own mutex, held while it builds, and the cache's mutex guards only the maps; failures are remembered, and the entries are released at the last `ofxsGPUUnload()`. There is no disk cache in the first step ([Section 13](#13-decisions)).

**Threadgroup memory.** No kernel uses threadgroup (local) memory yet ([Section 3.5](#35-local-memory-barriers-and-sub-groups)). When one does, it stays within 32 KB per threadgroup, the limit of the Apple4 to Apple11 GPU families, which include every M-series chip; Apple3 has 16 KB ([Metal feature set tables](#ref-metal-fst), GPU implementation limits, "Maximum total threadgroup memory allocation"). A device's own limit is `maxThreadgroupMemoryLength`.

**Errors.** A library or pipeline that fails to build is logged once with the error's full description (`[error description]`: its domain, code and user info, which holds the compiler's log), not its `localizedDescription`, which can be only "Compilation failed".

**Launching.** A render creates a command buffer from the host's queue, and one compute command encoder per command buffer, with the default (serial) dispatch type. Metal's watchdog measures a command buffer, not a dispatch (`MTLCommandBufferErrorTimeout`, "Execution of this command buffer took too long", in `MTLCommandBuffer.h`, [Metal headers](#ref-metal-headers)). A render whose launches exceed one launch budget, as the bands and sample batches of the GPU filters do ([GPU filters and the Transform3x3 path, Section 7.3](gpu-filters.md#73-limits-per-launch-bands-sample-batches-and-the-cost-cap)), calls `GPURender::endGroup()` after each group of launches that fits the budget: the backend ends the encoder and commits the command buffer, and encodes the next group into a new command buffer from the same queue, which executes them in the order of their commits. The encoder's memory barriers don't reach across command buffers, so a later group reads only the layer's scratch buffers from an earlier group, which Metal tracks (see below), and never reads or rewrites what an earlier group wrote to a host buffer: the GPU filters' bands write disjoint rows of the output, and their batches keep each pixel's state in scratch and write each output pixel once. A later port that needs more adds an event between the groups. Each pass:

- sets its pipeline;
- sets the parameter block with `setBytes` at index 0 and the buffers at 1, 2, …;
- dispatches the launch window with `dispatchThreads:threadsPerThreadgroup:`, so that the grid is exactly the window, with a threadgroup of the pipeline's `threadExecutionWidth` by `maxTotalThreadsPerThreadgroup / threadExecutionWidth`.

Between dependent passes, the encoder issues a buffer memory barrier (`memoryBarrierWithScope:` buffers), which is correct whether or not the buffers are tracked for hazards. The render ends the encoder and commits its last command buffer, and does not wait for any of them. To log a command buffer's error, it keeps each command buffer that it commits, those of the earlier groups included, and reads its status later without blocking, as [Section 7](#7-errors-and-fallback) describes: it adds no completed handler (`addCompletedHandler:`).

How the host's later work sees the results depends on the host's buffers. Metal orders the accesses of successive command buffers to resources whose hazards it tracks. For untracked resources, ordering is the job of their owner, here the host. The layer's scratch buffers are tracked, and the host's own buffers follow the host's own synchronization.

### 6.5 CUDA

The CUDA backend is the component `GPU_CUDA` of `supportext_add_sources()`, which needs the component `GPU` and is not built on Apple's platforms. Its host code, `ofxsGPUCUDA.cpp`, loads the CUDA driver at run time like OpenCL's ([Section 6.2](#62-run-time-loading)) and declares the subset of the driver API that it uses in `ofxsGPUCUDAAPI.h`. Its kernels are compiled ahead of time by clang into PTX, so that a plug-in built with it needs a clang with the NVPTX target on the build machine, no file of NVIDIA's, and nothing of CUDA at run time beyond the driver that the host has loaded. The host flow is written once, in `ofxsGPUCUDAFamily.h`, over an adapter of the driver's calls, so that HIP, whose module, stream and event API mirrors CUDA's, can reuse it.

**Properties and the stream.** `ofxsGPUDescribe()` sets `kOfxImageEffectPropCudaRenderSupported` and `kOfxImageEffectPropCudaStreamSupported` to "true" on the descriptor, and `GPUInstanceDecision` sets both on the instance. Neither property has a "needed" value in OFX, and the plug-in keeps its CPU render. The host gives a device pointer for each image and, if both host and plug-in support streams, a stream (`pCudaStream`). OFX documents it as a `cudaStream_t`, which is the same handle as the driver API's `CUstream`, since the CUDA runtime and driver APIs interoperate ([CUDA driver API](#ref-cuda), interoperability between runtime and driver APIs). With a stream, [OFX GPU](#ref-ofx-gpu) says that the plug-in "SHOULD NOT wait for final asynchronous operations to complete before returning from the render action, and SHOULD NOT call cudaDeviceSynchronize() at any time": the layer enqueues everything on that stream and returns. Without one, OFX says that the plug-in "SHOULD ensure that any asynchronous operations it enqueues have completed before returning from the render action": the layer then uses the legacy default stream of the current context (`CU_STREAM_LEGACY`, which keeps the synchronizing semantics of the NULL stream whatever the host's compilation options), and waits for it with `cuStreamSynchronize` at the end of the render. A render without a stream and without a current context fails with `kOfxStatGPURenderFailed`.

**Context.** The layer gets the stream's context (`cuStreamGetCtx`) and makes it current around each of its driver calls (`cuCtxPushCurrent`, `cuCtxPopCurrent`), restoring the host's. Its caches are keyed by the context's id (`cuCtxGetId`, CUDA 12.0), which unlike the context's address is never reused within a process. A device is used if it has stream-ordered allocation (`CU_DEVICE_ATTRIBUTE_MEMORY_POOLS_SUPPORTED`, CUDA 11.2) and unified addressing, so that the buffer size of an image's pointer comes from `cuMemGetAddressRange` ([Section 4.2](#42-image-descriptors)); other devices fail every render with `kOfxStatGPURenderFailed`, logged once. The images must be device memory of the stream's context; OFX says nothing more, and the host is responsible for them. OFX doesn't say how long a host's context lives either, and a host may destroy one after rendering on it: the layer enters a context only while `cuCtxGetId` still gives the id that it had at the render. `cuCtxGetId` fails on a destroyed context (`CUDA_ERROR_CONTEXT_IS_DESTROYED`), and gives a new id to a context reset, or created anew at the same address. A context that fails that check is not entered: its kept submissions and its modules are dropped without a call, since the driver released them with the context. The check matters because `cuCtxPushCurrent` of a destroyed context returns `CUDA_SUCCESS`: on the A10G, the calls that followed it failed with `CUDA_ERROR_CONTEXT_IS_DESTROYED`, and the process then aborted in the driver.

**Kernels: clang to PTX, with no NVIDIA code.** Kernels compiled by nvcc contain code of NVIDIA's CUDA Toolkit: nvcc links its device library, libdevice, which implements the math functions, into the kernels "during compilation to PTX" ([libdevice](#ref-libdevice)), and libdevice is under the CUDA Toolkit's licence, not the GPL: FFmpeg's build classes its nvcc option as "nonfree", and binaries built with it as "unredistributable" ([FFmpeg](#ref-ffmpeg)). So `supportext_gpu_kernels()` compiles the kernel sources of a target that has the component `GPU_CUDA` with clang instead, into PTX, and embeds it next to the kernels' text (`GPUKernelSource::binaries`), followed by the NUL that `cuModuleLoadData` needs to read PTX text. The build reads no file of NVIDIA's, as FFmpeg's clang build of its CUDA filters (`--enable-cuda-llvm`) does:

- **The compiler.** `SUPPORTEXT_CUDA_CLANG` is a clang 18 or later that has the NVPTX target (`-print-targets`): the C++ compiler if it is such a clang (not `clang-cl`, which takes cl's options), else the newest of `clang++-22` to `clang++-18` and `clang++` on the `PATH` and, on Windows, `clang++` in LLVM's default directory (`%ProgramFiles%\LLVM\bin`). LLVM's own Windows builds have the NVPTX target, except LLVM 19's ([LLVM releases](#ref-llvm-release)), and so has MSYS2's clang. Renders are tested with the PTX of clang 18, 19 and 20, and the build of the PTX alone with clang 22 too. Apple's clang has no NVPTX target. Without one, `supportext_add_sources()` stops with a message, and the CUDA tests are not defined.
- **No NVIDIA header or library.** The kernels are compiled as CUDA device code with `-x cuda --cuda-device-only -nocudalib -nocudainc -S`: neither libdevice nor the CUDA SDK's headers, and not clang's CUDA wrapper headers either, which map the math functions to libdevice ([Clang](#ref-clang), `--no-offloadlib`, `--no-offload-inc`). The generated wrapper defines `OFXS_GPU_CUDA_CLANG`, and `gpu/ofxsGPUCUDAClang.h`, which `gpu/ofxsGPUCompatCUDA.h` then includes, declares the little that the dialect uses, in its own words: the `__global__` and `__device__` qualifiers as clang's attributes, the work-item index from the PTX special registers through clang's NVVM builtins, the float bit casts as `__builtin_bit_cast`, and the math functions, under names of their own (`ofxsCUDA_expf`), since a standard name is a library builtin that clang may lower to an approximate instruction.
- **The math functions.** Those that are PTX instructions come from clang's builtins: `fabs`, `floor`, `ceil`, `round`, `trunc`, `copysign`, `fma` and `sqrt` (the correctly rounded `sqrt.rn.f32`); division is the correctly rounded `div.rn.f32`, clang's default ([PTX ISA](#ref-ptx), §9.7.3). The eleven others, `exp`, `exp2`, `log`, `log2`, `pow`, `sin`, `cos`, `sinpi`, `cospi`, `atan2` and `fmod`, come from LLVM libc's header-only shared math ([LLVM libc](#ref-llvm-libc)), which computes each correctly rounded, under the Apache License v2.0 with LLVM Exceptions, one of which lets a binary that embeds compiled portions of it "into an Object form" be redistributed "without complying with the conditions of Sections 4(a), 4(b) and 4(d)", that is, without the licence's text and notices; the licence defines that form as "any form resulting from mechanical transformation or translation of a Source form", which PTX is. Another lets it be combined with software under the GPLv2. `third_party/llvm-libc` holds the 190 files that its wrapper includes, unchanged, at llvm-project 030dab6f, with their licence, a NOTICE line and their list; `third_party/llvm-libc/refresh.sh` copies them from a checkout, and with `--check` checks that they are the complete closure of the wrapper. The wrapper, `gpu/cuda/ofxsGPULibm.cpp`, gives each function a C name and leaves out errno and the exception flags.
- **Two steps.** The wrapper is compiled as freestanding C++ for `nvptx64-nvidia-cuda` into LLVM bitcode (`-ffreestanding -nostdlibinc -DLIBC_FULL_BUILD -emit-llvm`, with the `assert.h` of `gpu/cuda/` for the C library's), which the kernels' compile links in with `-Xclang -mlink-builtin-bitcode`, the mechanism that clang uses for libdevice, so that only the functions that the kernels call stay, inlined where clang chooses. LLVM libc's headers can't be compiled as CUDA device code directly: the host side of a CUDA compile defines the host's `__float128`, and clang 18 rejects their variadic declarations in device code, even under `#pragma clang force_cuda_host_device`. The bitcode is built once per architecture in each CMake directory, by a custom target that every target of the directory with CUDA kernels depends on, so that no generator builds it twice in parallel. Then `cmake/SupportExtPTXCheck.cmake` checks the PTX: it fails if the PTX declares an external symbol (`.extern`, a function that nothing defines, which the module's load would not find), names a function of libdevice (`__nv_*`, `__nvvm_reflect`), is of a PTX ISA newer than 8.0, or holds an indirect branch (`brx.idx`, `.branchtargets`) in an ISA older than 6.0, which introduced it ([PTX ISA](#ref-ptx), §9.7.14.4). It writes the PTX that is embedded without the comments that clang puts in it, about a fifth of its size, and with LF line ends, where clang on Windows writes CR LF.
- **Options.** Each at clang's CUDA default, but spelled out: `-fno-gpu-flush-denormals-to-zero` (subnormals kept), `-fno-gpu-approx-transcendentals`, and `-ffp-contract=fast`, which contracts into fma as nvcc's `-fmad=true` and as OpenCL C and MSL do by default; the float-float helpers compute their error terms with an explicit `fma` ([Section 3.3](#33-dialect-helpers)). Never fast math. Three more make the PTX that a given clang writes independent of the build machine, and loadable by every driver that the layer supports. `--target=x86_64-unknown-linux-gnu`, on the kernels' command, names the host of the CUDA compile, from which device code takes its types: with a Windows clang's default host, whose `wchar_t` has 2 bytes, the link with LLVM libc's bitcode fails ("linking module flags 'wchar_size': IDs have conflicting values"). Nothing of that host is read. `--cuda-path=` an empty directory of the build tree: clang looks for a CUDA installation whatever `-nocudainc` and `-nocudalib` say, and, finding one, reads its version and writes a newer PTX ISA (8.3 for sm_50 with a CUDA 13 toolkit, which the check of 8.0 refuses). `-fno-jump-tables`: clang 20 compiles some of LLVM libc's `switch` statements into jump tables, indirect branches that the PTX ISA of sm_50 doesn't have. Both commands get the same two, and `SUPPORTEXT_CUDA_CLANG_FLAGS` adds options to both. `functional_gpu_ptx` checks the result ([Section 11](#11-test-plan)).

**One PTX module, and the oldest driver.** The PTX is for one compute capability, `SUPPORTEXT_CUDA_PTX_ARCHITECTURE`, by default 5.0 (Maxwell), the oldest that CUDA 12's drivers support, and at most 9.0. When the module first loads, the driver compiles the PTX for the device's GPU, whatever its generation, and caches the result on disk. clang 18 writes, for each target, the PTX ISA of the table below, and the layer already needs a driver of CUDA 12.0 or later (its newest driver function, `cuCtxGetId`), whose driver branch, r525, loads PTX up to ISA 8.0 ([PTX ISA](#ref-ptx), §13, the table of PTX ISA versions):

| Target | PTX ISA written by clang 18.1.3 | First CUDA release and driver branch of that ISA |
|---|---|---|
| sm_50 (the default) | 4.2 | CUDA 7.0, r346 |
| sm_60 | 5.0 | CUDA 8.0, r361 |
| sm_70 | 6.0 | CUDA 9.0, r384 |
| sm_75 | 6.3 | CUDA 10.0, r400 |
| sm_80 | 7.0 | CUDA 11.0, r445 |
| sm_86 | 7.1 | CUDA 11.1, r455 |
| sm_89, sm_90 | 7.8 | CUDA 11.8, r520 |

The ISA also depends on the CUDA installation that clang finds, which the build hides from it, and on jump tables, which the build turns off ("Options" above). Newer clangs write newer ISAs for newer targets, such as 8.7 for sm_120, which a CUDA 12.0 driver can't load; hence the limit of 9.0 and the check of 8.0. The plug-ins need a driver of branch r525 or later, which every GPU from Maxwell to Blackwell has. On the A10G (8.6), PTX for sm_50 and for sm_86 gave the same speed.

**Accuracy and speed of LLVM libc's functions.** On the A10G, `functional_gpu_runtime_cuda` compares the eleven functions, `sqrt` and the division with the CPU's in double on 2^20 inputs each ([Section 11](#11-test-plan)): every result equals the CPU's correctly rounded one, bit for bit. For comparison, nvcc 13.0's math functions, timed and compared as a black box on the same inputs, met R12 too, with 70 % to 100 % of their results equal to the correctly rounded ones. LLVM libc computes in double, which is slow on this GPU: a kernel that calls the nine functions that the layer had before `sinpi` and `cospi` (timed then, and not since) on 2^20 inputs took 0.824 ms, against 0.392 ms with nvcc's functions (2.1 times as long); one function per kernel, as memory-bound as the filters are, took 0.12 to 0.27 ms, against 0.17 to 0.21 ms. A kernel that turns out to be bound by these functions would get faster float versions on the PTX instructions `ex2.approx` and `lg2.approx` with range reduction, later, as a speed change within R12 and the bounds below, under the Maintainer Guide's rule for GPU renders ([Code (plug-ins)](https://natron.readthedocs.io/en/rb-2.6/maintainers/guidelines.html#code-plug-ins)).

**The first load.** The driver's compilation of the PTX happens at the module's first load in a process, then comes from its cache on disk. On the A10G (driver 580.196.11), a module of the nine functions alone loaded in 356 ms cold (`CUDA_CACHE_DISABLE=1`) and 1 ms from the cache; the test kernels' module (the basic kernels, the test kernels and LLVM libc's functions, 327 KB of PTX) gave a first render of 650 to 1,040 ms cold (once 3,783 ms, on a host that other jobs shared) and 15 to 17 ms from the cache, against 11 ms with nvcc's machine code. The resampling kernels' module is larger: its 5.4 MB of PTX, with the helpers forced inline ([Section 3.2](#32-the-macros-of-the-compatibility-headers)), took 27.0 to 28.6 s to load cold on the same A10G, against 12.3 s for the 1.5 MB of the same kernels without forced inlining (three loads each, `CUDA_CACHE_DISABLE=1`). It is now 4.5 MB, without comments; [doc/gpu-filters.md](gpu-filters.md), Section 7.4, has the times of each program of Transform3x3. Shipping machine code, which only NVIDIA's `ptxas` writes, is a separate decision.

A device that the PTX can't serve, or a driver older than its ISA, makes the module's load fail (`CUDA_ERROR_NO_BINARY_FOR_GPU`, `CUDA_ERROR_UNSUPPORTED_PTX_VERSION`, `CUDA_ERROR_INVALID_PTX`): the render fails with `kOfxStatGPURenderFailed`, and the layer logs the device's compute capability and the driver's CUDA version once. On the A10G, the subnormal probe of [Section 8.4](#84-division-subnormals-and-devices-that-flush) finds that the kernels keep subnormals, and the IEEE checks of [Section 11](#11-test-plan) pass.

**nvcc, for private builds only.** With `-DSUPPORTEXT_USE_NVCC=ON`, off by default, nvcc compiles the kernels instead, into a fat binary, and CMake warns that binaries built so contain NVIDIA SDK code (libdevice) and must not be redistributed: releases, weekly builds and CI use clang. HIP on NVIDIA compiles with nvcc too, and needs the same option ([Section 6.6](#66-hip)). nvcc is `SUPPORTEXT_NVCC`, else found in `CUDA_PATH`, `CUDA_HOME`, `/usr/local/cuda` or the `PATH`. The fat binary holds machine code (SASS) for each compute capability in `SUPPORTEXT_CUDA_ARCHITECTURES`, and PTX of the last one, which the driver compiles at load time for newer GPUs; the default list depends on the toolkit, since CUDA 13 dropped the architectures before Turing:

| nvcc | Default `SUPPORTEXT_CUDA_ARCHITECTURES` |
|---|---|
| 13.0 and later | 75 80 86 89 90 100 120 (Turing to Blackwell) |
| 12.9 | 50 60 70 75 80 86 89 90 100 120 |
| older | 50 60 70 75 80 86 89 90 |

nvcc 12.9 warns once per fat binary that "Support for offline compilation for architectures prior to '<compute/sm/lto>_75' will be removed in a future release": CUDA 13 "removed support for Maxwell, Pascal, and Volta GPUs" ([CUDA release notes](#ref-cuda-rn)). A 12.9 fat binary needs driver 575.51.03 or later on Linux and 576.02 or later on Windows ([CUDA release notes](#ref-cuda-rn), Table 3), or, for its machine code only, any 12.x driver from 525.60.13 on Linux (528.33 on Windows; Table 2), "with some feature limitations" ([CUDA compatibility](#ref-cuda-compat)). nvcc's options are spelled out at their documented defaults, never `--use_fast_math`, which "implies --ftz=true --prec-div=false --prec-sqrt=false --fmad=true" ([nvcc](#ref-nvcc), §4.2.7.7 to §4.2.7.11):

| Option | Effect ([nvcc](#ref-nvcc)) |
|---|---|
| `-ftz=false` | "preserves denormal values" in single precision (§4.2.7.8) |
| `-prec-div=true` | "enables the IEEE round-to-nearest mode" of single-precision division and reciprocals (§4.2.7.9) |
| `-prec-sqrt=true` | the same for the square root (§4.2.7.10) |
| `-fmad=true` | "the contraction of floating-point multiplies and adds/subtracts into floating-point multiply-add operations" (§4.2.7.11) |

`SUPPORTEXT_NVCC_FLAGS` adds options, never fast math.

**Modules.** The layer loads the PTX (or nvcc's fat binary) with `cuModuleLoadData` the first time a render of its source runs in a context, and keeps the module, per context and source hash, until the last `ofxsGPUUnload()`. A load that fails is remembered, as a failed OpenCL build is, except for want of memory; a source without a CUDA binary (built without `GPU_CUDA`) fails the same way. It looks up each kernel once with `cuModuleGetFunction`, and takes its block shape from `cuOccupancyMaxPotentialBlockSize`: rows of 32 threads (the warp), and as many rows as the suggested block size allows. Grids are rounded up, and the kernels return beyond the window ([Section 3.2](#32-the-macros-of-the-compatibility-headers)). A window taller than the grid's limit of 65,535 blocks fails the render.

**Parameter blocks, tables and memory.** Every buffer of a render (the parameter block of each launch, the uploaded tables, the scratch buffers) is a stream-ordered allocation on the render's stream (`cuMemAllocAsync`), freed on it at the end of the render (`cuMemFreeAsync`), after its last launch: the driver reuses the memory once the stream has run past the free, and neither call waits. The parameter block and the tables reach the device through the module's upload kernel, `ofxsGPUUploadWords` (`gpu/ofxsGPUCompatCUDA.h`), which takes up to 1,000 words by value and writes them to the buffer, enqueued on the stream before the launch that reads them: `cuLaunchKernel` copies its arguments when it is called ([CUDA driver API](#ref-cuda), execution control), so the host's memory need not outlive the call. This replaces a copy from host memory, which the driver "might" make "synchronous with respect to host" when the memory is pageable ([CUDA runtime API](#ref-cuda-rt), API synchronization behavior): on the A10G, an asynchronous copy of 64 bytes or 64 KB from pageable memory returned at once, but one of 4 MB waited until the stream had run its queued work. The kernels then read the block through a pointer, as on OpenCL and Metal ([Section 4.1](#41-parameter-blocks-and-tables)). A table of $n$ bytes costs $\lceil n / 4000 \rceil$ launches of the upload kernel, each of which returns in microseconds.

**Submissions and faults.** At the end of a render with a stream, the layer records an event on it (`cuEventCreate` with `CU_EVENT_DISABLE_TIMING`, `cuEventRecord`), polls it with `cuEventQuery`, and keeps it in the submissions of [Section 7](#7-errors-and-fallback) if the work hasn't completed. A later render, or the last unload, polls it without waiting, logs an error status (a kernel's fault, such as `CUDA_ERROR_LAUNCH_FAILED`) once, and destroys it; `cuEventDestroy` returns at once, and the driver releases the event once its work has completed. The driver gets no callback (`cuStreamAddCallback` and `cuLaunchHostFunc` are not used). A kernel's fault leaves the context unusable, so the host's next CUDA call reports it too; the layer then also drops that context's cached modules without unloading them (the driver releases them with the context), so that a later render there loads them anew. A render without a stream waits after each kernel, so that a fault fails that render with `kOfxStatGPURenderFailed`, and the host renders on the CPU; a fault that only the wait at the end of such a render finds is logged, as for a render with a stream.

**The waits that remain.** The layer's calls during a render, timed on the A10G with another stream of the context held by `cuStreamWaitValue32` (driver 580.196.11): `cuMemAllocAsync`, `cuMemFreeAsync`, `cuLaunchKernel`, the event calls, `cuModuleGetFunction`, `cuOccupancyMaxPotentialBlockSize`, `cuMemGetAddressRange` and the context calls return in microseconds. Loading code into a context waits until the context has run all its queued work, the host's included, through every API that the driver has for it: `cuModuleLoadData`, `cuLibraryLoadData` with eager loading, and `cuKernelGetFunction` or the first launch of a library's kernel with lazy loading (CUDA 12's default) all took the 2 s that the other stream was held. So do `cuModuleUnload`, `cuLibraryUnload` and `cuMemFree`. Hence two waits:

- the first render of each source in each context waits, in the module's load, for the work already queued on the context;
- the last `ofxsGPUUnload()` waits, in `cuModuleUnload`, for the work queued on each context where the layer loaded a module. If a render of the binary was still running at that unload (its event not complete), or a render's event was released before it completed because more than `Submissions::kMax` (64) renders were in flight, the layer keeps the modules loaded instead, never unloaded, so that the unload doesn't wait for a device that has hung; at most one module per context and source per such unload.

A render without a stream waits after each kernel and at its end, as OFX asks. Nothing else waits.

**What was tested.** On an NVIDIA A10G (compute capability 8.6, Linux, driver 580.196.11, CUDA 13.0), with the kernels built into PTX for sm_50 by clang 18.1.3, 19.1.1 and 20.1.2 (Ubuntu 24.04's), and, with `SUPPORTEXT_USE_NVCC`, by nvcc 13.0.88: `functional_gpu_runtime_cuda` (the tests of [Section 11](#11-test-plan), against the C++ reference at the threshold of [Section 8](#8-precision-nan-and-determinism), and the math functions against the CPU), its disabled twin, and `functional_gpu_unload_cuda`, which passes: the plug-in binary is unloaded while its kernel is queued, and nothing calls into it. Earlier versions of the backend also passed with nvcc 12.9.86. On a Tesla T4 (compute capability 7.5, Linux, the same driver), every CUDA test of [Section 11](#11-test-plan) passes with the PTX of clang 18.1.3. Each clang's PTX is the same, byte for byte, whether the build machine has a CUDA toolkit at `/usr/local/cuda` or none (an `ubuntu:24.04` container). A CI job without a GPU builds the CUDA tests with Ubuntu's clang 18, 19 and 20, so that the clang build, the PTX check and the CUDA backend's path without a driver are checked on every change: the tests must skip, and only for want of a CUDA driver. On Windows, CI builds the same tests with cl and LLVM's clang, and every week a PTX module with MSYS2's clang, also without a GPU. Not tested: a render on Windows (`nvcuda.dll`), renders with the PTX of clangs newer than 20, GPUs other than these two, drivers older than 580, multi-GPU hosts, and a real host's stream. The host code compiles on every platform in the compile check.

### 6.6 HIP

The HIP backend is the component `GPU_HIP` of `supportext_add_sources()`, which needs the component `GPU` and is not built on Apple's platforms. HIP is AMD's GPU API. Its kernel language is CUDA's, and its module, stream, event and memory functions mirror CUDA's one for one ([HIP](#ref-hip)), so the backend is CUDA's host flow (`ofxsGPUCUDAFamily.h`) over an adapter of HIP's calls, in `ofxsGPUHIP.cpp`, and its kernels are compiled ahead of time as CUDA's are. It loads the HIP runtime of ROCm 7 at run time, `libamdhip64.so.7` or `amdhip64_7.dll` ([Section 6.2](#62-run-time-loading)), calls `hipInit(0)`, and declares the subset of the runtime API that it uses in `ofxsGPUHIPAPI.h`, with the values of ROCm 7.2's headers. Other major versions of the runtime are not loaded, since HIP's ABI changes with them.

**Provisional properties.** OFX defines no HIP render. The backend uses three provisional names instead, modelled on CUDA's, which `ofxsGPUProvisional.h` defines only where `OFXS_GPU_PROVISIONAL_APIS` is defined:

| Name | Value | Modelled on |
|---|---|---|
| `kOfxImageEffectPropHIPRenderSupported` | `"OfxImageEffectPropHIPRenderSupported"`, a string, "false" or "true", on the descriptor and the instance | `kOfxImageEffectPropCudaRenderSupported` |
| `kOfxImageEffectPropHIPEnabled` | `"OfxImageEffectPropHIPEnabled"`, an int, 0 or 1, in the render arguments | `kOfxImageEffectPropCudaEnabled` |
| `kOfxImageEffectPropHIPStream` | `"OfxImageEffectPropHIPStream"`, a pointer, the `hipStream_t` that the render's work goes to | `kOfxImageEffectPropCudaStream` |

The names are a draft, not part of OFX: no host passes them, and they may change. No SupportExt build option defines `OFXS_GPU_PROVISIONAL_APIS`: a target defines it itself, and only SupportExt's tests do. `ofxsGPUHIP.cpp` doesn't compile without it, and `GPUApiEnum` has no `eGPUApiHIP` without it, so a plug-in that names HIP without the macro doesn't compile. With it, `ofxsGPUDescribe()` sets `kOfxImageEffectPropHIPRenderSupported` to "true" on the descriptor, and `GPUInstanceDecision` on the instance. Images are device pointers, as on CUDA.

**The stream.** The `RenderArguments` of the OpenFX C++ support library, which a plug-in's render receives, have no HIP fields, and SupportExt's openfx fork keeps to what OFX defines. So `ofxsGPUApiFromArgs()` never returns `eGPUApiHIP`, and `GPURender(eGPUApiHIP, args)` fails with `kOfxStatGPURenderFailed`. A HIP render is started with the second constructor, `GPURender(eGPUApiHIP, stream)`, given the stream that the host passed. A host that implements the provisional properties therefore also needs a change of the support library, one that reads `kOfxImageEffectPropHIPEnabled` and `kOfxImageEffectPropHIPStream` into the render arguments, before a plug-in can render with it. The stream is required, and a render without one fails: the draft has no case of a host without streams. The layer enqueues everything on the stream and returns, as CUDA's renders with a stream do.

**Device.** HIP's work goes to a device, through its primary context. The layer gets the stream's device (`hipStreamGetDevice`) and makes it current around its calls (`hipGetDevice`, `hipSetDevice`), restoring the host's; its caches are keyed by the device's index. A device is used if it has stream-ordered allocation (`hipDeviceAttributeMemoryPoolsSupported`) and unified addressing; other devices fail every render with `kOfxStatGPURenderFailed`, logged once. The blocks' rows are the device's warp size (`hipDeviceAttributeWarpSize`), 32 on NVIDIA's GPUs and 32 or 64 on AMD's. The host must not reset a device (`hipDeviceReset`) while a plug-in that rendered on it is loaded: HIP gives a device's primary context no id, as `cuCtxGetId` gives one to a CUDA context, and its context functions are deprecated, so the layer can't tell a reset device from the one it rendered on, and can't drop its kept events and modules as the CUDA backend does for a destroyed context ([Section 6.5](#65-cuda)).

**Kernels and precision.** `supportext_gpu_kernels()` compiles the kernel sources of a target that has the component `GPU_HIP` with `OFXS_GPU_BACKEND_HIP` defined, through the same wrapper as CUDA's. `gpu/ofxsGPUCompatHIP.h` includes HIP's runtime header and CUDA's compatibility header, and sets the sub-group width of the code object being compiled. `SUPPORTEXT_HIP_PLATFORM` picks the compiler:

- `amd`, the default: hipcc with `--genco` builds a code object bundle for the targets of `SUPPORTEXT_HIP_ARCHITECTURES`, by default gfx90a, gfx942 and gfx950 (CDNA 2, 3 and 4), gfx1030 (RDNA 2), gfx1100, gfx1101 and gfx1102 (RDNA 3), and gfx1200 and gfx1201 (RDNA 4). Its options are clang's, spelled out at their defaults for HIP, never `-ffast-math` ([Clang](#ref-clang)): `-fno-gpu-flush-denormals-to-zero` keeps subnormals (the option would "flush denormal floating point values to zero in CUDA/HIP device mode"), `-fhip-fp32-correctly-rounded-divide-sqrt` makes "single precision floating-point divide and sqrt" "correctly rounded", `-fno-gpu-approx-transcendentals` keeps the precise transcendental functions, and `-ffp-contract=fast-honor-pragmas`, HIP's default, contracts into fused multiply-adds, as nvcc's `-fmad=true` does. A GPU that the bundle has no code object for fails the module's load (`hipErrorNoBinaryForGpu`): AMD's code objects have no portable form, as PTX is for NVIDIA's.
- `nvidia`, for private builds only: HIP's NVIDIA platform is CUDA under HIP's names, in HIP's headers only, and needs `-DSUPPORTEXT_USE_NVCC=ON`, since nvcc compiles it, with CMake's warning that the binaries carry NVIDIA's libdevice and must not be redistributed ([Section 6.5](#65-cuda)). nvcc compiles the sources with HIP's platform macros (`__HIP_PLATFORM_NVIDIA__`, as `hipconfig --cpp_config` gives them) and headers (`SUPPORTEXT_HIP_INCLUDE_DIR`) into a CUDA fat binary for `SUPPORTEXT_CUDA_ARCHITECTURES`, with the options of [Section 6.5](#65-cuda). hipcc, which wraps nvcc on that platform, is not used: with `--genco`, it emits PTX only.

`SUPPORTEXT_HIP_FLAGS` adds options, never fast math. On the A10G, the subnormal probe finds that HIP's kernels keep subnormals, and the IEEE checks pass.

**Modules, memory and submissions.** They are CUDA's ([Section 6.5](#65-cuda)), through HIP's functions of the same names: `hipModuleLoadData` the first time a source renders on a device, kept until the last `ofxsGPUUnload()`; `hipModuleGetFunction`, `hipModuleOccupancyMaxPotentialBlockSize` and `hipModuleLaunchKernel`; `hipMallocAsync` and `hipFreeAsync` on the render's stream, and the upload kernel for the parameter blocks and tables; an event at the end of each render (`hipEventCreateWithFlags` with `hipEventDisableTiming`, `hipEventRecord`), polled with `hipEventQuery` by a later render or the last unload, and destroyed then. HIP documents that `hipEventDestroy` of an event that "has not completed recording" will "return immediately", its resources "released later, when the hipDevice is synchronized" ([HIP](#ref-hip), event management). The runtime gets no callback (`hipStreamAddCallback` and `hipLaunchHostFunc` are not used).

**The waits that remain.** On HIP's NVIDIA platform, each of these functions calls CUDA's of the same role, and the probe of [Section 6.5](#65-cuda), with another stream held 2 s by `hipStreamWaitValue32`, times them alike: `hipFreeAsync`, the event calls, `hipModuleGetFunction` and the occupancy query return in microseconds, and `hipMallocAsync` in 9 ms the first time, when it creates the device's pool, without waiting for the stream; `hipModuleLoadData`, `hipModuleUnload` and `hipFree` wait until the device has run its queued work. So the waits are CUDA's: the first render of each source on each device, and the last `ofxsGPUUnload()`, which keeps the modules loaded instead if a render was still running. On AMD's runtime, the waits have not been measured.

**What was tested.** HIP on NVIDIA's platform only. On the A10G (driver 580.196.11), with the headers of HIP 7.2 (HIP and hipother at rocm-7.2.4) and nvcc 13.0, `functional_gpu_runtime_hip` (the tests and thresholds of CUDA's), its disabled twin and `functional_gpu_unload_hip` pass. HIP's NVIDIA platform has no runtime library, so these tests load a stand-in for `libamdhip64.so.7` that exports HIP's functions, built from HIP's NVIDIA headers over the CUDA runtime and driver (`tests/cmake/functional/gpu_hip_nvidia_shim_*.cpp`, test-only). **HIP on AMD's GPUs is untested**: no AMD GPU or ROCm installation was available, so the hipcc build, AMD's code objects, the 64-wide wavefronts and AMD's runtime have never run. Windows is untested too. The host code compiles on every platform in the compile check.

### 6.7 SYCL

The SYCL backend is the component `GPU_SYCL` of `supportext_add_sources()`, which needs the component `GPU` and is not built on Apple's platforms. SYCL 2020 is Khronos' single-source C++ API for heterogeneous devices ([SYCL](#ref-sycl)): a kernel is a C++ function object, submitted to a queue, and compiled for the device with the program that submits it. The backend is written for AdaptiveCpp ([AdaptiveCpp](#ref-acpp)), an open-source SYCL implementation (BSD-2-Clause) that builds in user space against a system LLVM. Its host code, `ofxsGPUSYCL.cpp`, is SYCL code, and so are the kernels.

**Build.** The component finds AdaptiveCpp (`find_package(AdaptiveCpp CONFIG REQUIRED)`, through `AdaptiveCpp_DIR`) and calls its `add_sycl_to_target()` on the target. AdaptiveCpp sets its compiler, `acpp`, as the target's compile and link launcher, so `acpp` compiles every source of a plug-in that has the component, and the plug-in links AdaptiveCpp's runtime: unlike the other backends, nothing of SYCL is loaded at run time, since the host's queue is an object of that runtime ([R4](#1-requirements)). `ACPP_TARGETS` picks the device code; `generic`, AdaptiveCpp's single-pass compiler, embeds one LLVM IR of the kernels, which AdaptiveCpp's runtime compiles for the device at the first submission of each kernel (PTX for NVIDIA's GPUs, AMD's code objects, SPIR-V for Intel's, and the host's code for its OpenMP CPU device). `supportext_gpu_kernels()` writes a second source for a target with the component: the kernel sources, inlined as for the run-time compilers, with `OFXS_GPU_BACKEND_SYCL` defined, inside namespace `OFX::GPUDevice`, after `gpu/ofxsGPUCompatSYCL.h`; then a table of the source's kernels, one entry for each line that begins with `OFXS_GPU_KERNEL(name)`, with a function that submits it. That function, `OFX::GPUSYCL::Launch` of the compatibility header, casts the layer's argument pointers to the kernel's parameter types, and submits a `parallel_for` over a two-dimensional range of the window's size, whose lambda calls the kernel with the work item's indices, x from dimension 1 and y from dimension 0 ([Section 3.2](#32-the-macros-of-the-compatibility-headers)). The embedded source's `GPUKernelBinaries::sycl` points to the table.

**Precision.** The math functions are the precise `sycl::` ones ([Section 3.2](#32-the-macros-of-the-compatibility-headers)), and nothing passes `-ffast-math`. `acpp` compiles as clang's C++, whose default contraction is `on`, which "only fuses in the same statement" ([Clang](#ref-clang), `-ffp-contract`); the float-float helpers compute their error terms with an explicit `fma` ([Section 3.3](#33-dialect-helpers)). On the A10G and on AdaptiveCpp's CPU device, the subnormal probe finds that the kernels keep subnormals, and the IEEE checks pass. SYCL 2020 sets no accuracy for its math functions, leaving it to the backend (§4.17.4). On the A10G, AdaptiveCpp's `sycl::sqrt` is not correctly rounded: 10 % of the results of [Section 11](#11-test-plan)'s math check are 1 ulp from the correctly rounded square root, so the check allows 1 ulp there; its other functions are within OpenCL's bounds (at most 2 ulp), and on AdaptiveCpp's CPU device `sqrt` is correctly rounded. No kernel of the layer calls `sqrt`, and the float-float helpers use only sums, products and `fma`. The division, which the unpremultiply rules use, is correctly rounded on both devices: all 2^20 quotients of the check equal the correctly rounded ones, as on every other backend.

**Provisional properties and the queue.** OFX defines no SYCL render. The backend uses three provisional names, defined, like HIP's and like `GPUApiEnum`'s `eGPUApiSYCL`, only where `OFXS_GPU_PROVISIONAL_APIS` is defined ([Section 6.6](#66-hip)): `kOfxImageEffectPropSYCLRenderSupported`, a string as `kOfxImageEffectPropCudaRenderSupported`, set by `ofxsGPUDescribe()` and `GPUInstanceDecision`; `kOfxImageEffectPropSYCLEnabled`, an int of the render arguments; and `kOfxImageEffectPropSYCLQueue`, a pointer to the `sycl::queue` that the render's work goes to. The images are USM device pointers (`sycl::malloc_device`) of the queue's context. As for HIP, the Support library's `RenderArguments` carry none of them, and a SYCL render is started with `GPURender(eGPUApiSYCL, queue)`, given the `sycl::queue*` that the host passed; a host that implements the properties also needs a change of the support library. A `sycl::queue` is a C++ object, so the host and the plug-in must use the same SYCL implementation, built with compatible compilers. The queue must be in order (`sycl::property::queue::in_order`, checked with `is_in_order()`), which matches a CUDA or HIP stream: an out-of-order queue fails the render with `kOfxStatGPURenderFailed`.

**Device and images.** A device is used if it has USM device allocations (`sycl::aspect::usm_device_allocations`); its single-allocation limit is `max_mem_alloc_size`. SYCL 2020 tells the kind of a USM pointer (`sycl::get_pointer_type`) but not the size of its allocation ([SYCL](#ref-sycl), §4.8.4), so the layer checks that an image's pointer is device memory of the queue's context, and cannot check that it holds the image's bounds: that is the host's responsibility, as it is for CPU images. On a CPU device, AdaptiveCpp reports every pointer as host memory, a static array included, and the kernels read host memory there: the layer takes any pointer on a CPU device.

**Memory.** On the A10G, `sycl::free` waits until the device has run all its queued work, on every queue of the device, whether the memory was used or not: 2 s, the time that another queue was held. `sycl::malloc_device`, `malloc_host`, a `parallel_for`, an event's status and destruction, and a 64-byte `memcpy` return without waiting; on the CPU device, nothing waits. So the backend never frees during a render: every buffer of a render (the parameter block of each launch, the tables, the scratch buffers) comes from the pool of [Section 4.3](#43-scratch-and-uploaded-buffers), `ofxsGPUPool.h`, shared with OpenCL and with the same rules (size classes, the render's own queue, the caps, a release and one retry when an allocation fails), or from `malloc_device`; once the render's last command has completed, its buffers go back to the pool. The parameter blocks and the tables reach the device through an upload kernel, a `parallel_for` that takes up to 960 words by value, below the 4 KB of kernel arguments that every CUDA device takes, since AdaptiveCpp launches through CUDA's driver on NVIDIA's GPUs: a `memcpy` from host memory would need that memory until the copy has run.

**Submissions and faults.** A render's submission is the event of its last command, which the layer polls (`command_execution_status`) at the next render without waiting, as on the other backends. A SYCL event carries no error status: a kernel's fault reaches the host's queue through its asynchronous handler ([SYCL](#ref-sycl), §4.13), which belongs to the host, so the layer can't log it, and the host learns of it at its next `wait_and_throw()` or `throw_asynchronous()`.

**The waits that remain.** Measured on the A10G with another queue of the device held by a kernel that spins on a word of host memory:

- the first submission of each kernel on each device waits until the device has run its queued work: AdaptiveCpp compiles the kernel then, and the module's load is CUDA's, which waits ([Section 6.5](#65-cuda)). AdaptiveCpp keeps the compiled kernels on disk, in `$XDG_DATA_HOME/acpp` or `$HOME/.acpp` (`ACPP_APPDB_DIR` overrides it), so a later process compiles nothing;
- the last `ofxsGPUUnload()` waits for every render that is still queued. AdaptiveCpp's runtime holds each command's kernel launchers, objects of the plug-in's binary whose virtual functions it calls to submit the command and destroys once the command has run (`include/hipSYCL/runtime/kernel_launcher.hpp`, `backend_kernel_launcher`), so the binary must stay loaded until then. On the CPU device the kernels themselves are code of the binary, run by the runtime's threads. A host whose queue never runs makes that unload wait forever;
- `ofxsGPUPurge()`, the last unload, an allocation that fails, and the pool's evictions past its cap free buffers with `sycl::free`, and so wait for the device's queued work, as OpenCL's releases do on NVIDIA.

Nothing else waits: on the A10G, the slowest of the renders on a held queue returned in 0.07 ms.

**What was tested.** AdaptiveCpp 26.10.0, built in user space against Ubuntu's LLVM 18.1.3, with `ACPP_TARGETS=generic`, on Linux, on the A10G (driver 580.196.11, through AdaptiveCpp's CUDA backend, CUDA 13.0) and on its OpenMP CPU device: `functional_gpu_runtime_sycl` (the tests and thresholds of the other backends, against the C++ reference), its CPU twin `functional_gpu_runtime_sycl_cpu`, its disabled twin, and `functional_gpu_unload_sycl` and its CPU twin, which check that the last unload waits for a queued render, and that nothing calls into the binary after `dlclose()` while the host's queue goes on running work. Two checks of the other backends don't apply: a buffer smaller than its bounds (no size query), and a failed submission (no error in an event). Not tested: other SYCL implementations (Intel's DPC++ in oneAPI), AdaptiveCpp's targets other than `generic`, AMD's and Intel's GPUs, Windows, and a real host's queue. No CI job builds the component; the compile check compiles `ofxsGPU.cpp` with it, but not `ofxsGPUSYCL.cpp`, which needs AdaptiveCpp.

### 6.8 The render flow

The sequence below shows a GPU render and its failure path.

```mermaid
sequenceDiagram
  participant H as Host
  participant P as Plug-in render
  participant L as GPU layer
  participant G as GPU queue
  H->>P: render (OpenCL or Metal enabled, queue)
  P->>L: ofxsGPUApiFromArgs, GPURender, GPUImage
  L->>L: checks (device, queue, layout, depth, sizes)
  L->>L: program from cache, or build
  L->>G: upload tables, enqueue passes (no wait)
  P-->>H: kOfxStatOK
  Note over L,H: on any failure before return
  L-->>P: GPUError(status)
  P-->>H: kOfxStatGPURenderFailed or kOfxStatGPUOutOfMemory
  H->>P: render again on the CPU (Natron 2.6, Resolve)
```

The plug-in returns as soon as its work is enqueued. The checks of a render's images happen before its first launch, and the build of a source's program at its first launch, so a render whose passes share one source fails before anything is enqueued. A failure after the first launch (a later launch, an allocation, the build of a second source, or the plug-in's own exception) unwinds the render: `GPURender`'s destructor sees the exception (`std::uncaught_exceptions()`, compared with its value at construction) and tells the backend to submit nothing. On Metal, the current command buffer is then never committed: a render with one command buffer runs nothing, and a render that has already committed earlier groups of launches (`endGroup()`) is in the OpenCL case: those groups run. On OpenCL, the earlier passes are already enqueued and can't be withdrawn. Those passes write only into scratch buffers and the render's outputs, and the host renders the frame again on the CPU, so this is harmless on both. `functional_gpu_runtime` checks the three cases, and that a render split into groups gives the same bits as one group.

## 7. Errors and fallback

A GPU render can fail at three points: before anything runs (an unsupported image, a library that does not load, a build error), while enqueuing (out of memory), or after the render action has returned (a fault in a kernel). The layer turns every failure it can see into one of the two OFX statuses ([R7](#1-requirements)):

| Failure | Status |
|---|---|
| A request above the device's single-allocation limit, checked before allocating: `CL_DEVICE_MAX_MEM_ALLOC_SIZE` on OpenCL, `maxBufferLength` on Metal, the device's memory (`cuDeviceTotalMem`, `hipDeviceTotalMem`) on CUDA and HIP, `max_mem_alloc_size` on SYCL | `kOfxStatGPUOutOfMemory` |
| Allocation failures: OpenCL `CL_INVALID_BUFFER_SIZE`, `CL_MEM_OBJECT_ALLOCATION_FAILURE`, `CL_OUT_OF_HOST_MEMORY` and `CL_OUT_OF_RESOURCES` (which drivers report for memory exhaustion as well as for other limits; on OpenCL, `CL_MEM_OBJECT_ALLOCATION_FAILURE` and `CL_OUT_OF_RESOURCES` also release the context's buffer pool, [Section 4.3](#43-scratch-and-uploaded-buffers), and `CL_OUT_OF_HOST_MEMORY` doesn't, since releasing device buffers frees no host memory); Metal `newBufferWithLength` or `newBufferWithBytes` returning nil; CUDA `CUDA_ERROR_OUT_OF_MEMORY`; HIP `hipErrorOutOfMemory`; SYCL `malloc_device` returning null, twice, the second time after the context's pool has been released, or a `sycl::exception` of the `memory_allocation` error code | `kOfxStatGPUOutOfMemory` |
| A library that does not load, a missing function, an unsupported device, OpenCL version or queue, a build or pipeline failure, an unsupported depth, an OpenCL image or a Metal texture, an image layout that fails the checks, an API enabled that the plug-in did not declare or that the environment disables, and any other API error | `kOfxStatGPURenderFailed` |

Natron 2.6 and Resolve then render the frame on the CPU. OFX says that hosts "should" for OpenGL and "may" for OpenCL, so the tests check it on each host ([Section 11](#11-test-plan)).

The layer writes its own diagnostics, such as build logs and API error names, to the standard error, once per device and status, not once per frame. The Support library separately logs each returned status in its own log, which is outside the layer.

Some failures happen on the GPU after the render action has returned:

- an allocation that the driver made lazily and that failed at execution;
- a Metal command buffer's error status;
- an OpenCL execution fault.

These cannot be reported to the host, because the plug-in must not wait for its work. Nor can a completion callback log them: an OpenCL event callback or a Metal completed handler is code of the plug-in's binary, which the driver runs on its own thread after the render has returned, and a host can unload the binary while that work is still queued. openfx's hostDemo does: it unloads the plug-ins at exit, and on an NVIDIA driver the callback ran while the binary was being unloaded, which crashed the host in about one run in ten. With such callbacks, `functional_gpu_unload` ([Section 11](#11-test-plan)) crashed on every run, on NVIDIA's OpenCL driver and on Metal (Apple M5 Pro, macOS 27.3).

So the layer gives the driver no code of its own to run. At the end of each render, it polls the render's last submission, the last kernel's event on OpenCL (with the render's buffers, [Section 6.3](#63-opencl)) or the command buffer on Metal, and releases it at once if it has already completed. Otherwise it keeps it, holding a reference to it, in a list that the binary's renders share. At the start of each GPU render, and at the last `ofxsGPUUnload()`, it polls each one without waiting, with `clGetEventInfo` (`CL_EVENT_COMMAND_EXECUTION_STATUS`) or the command buffer's `status` and `error`. It logs a negative OpenCL status or a Metal error, once per status, and releases the submissions that have completed or failed; on OpenCL, the buffers of a completed one go to the pool of [Section 4.3](#43-scratch-and-uploaded-buffers). `ofxsGPUPurge()` does the same and then releases the pool. The last unload releases the rest and the pool, after moving the host copies that the running renders' writes read into a holder that is never freed ([Section 6.3](#63-opencl)). None of them waits for a queue in the layer, though the driver may in a release: NVIDIA's release of a buffer waits until its queue has run its queued work ([Section 6.3](#63-opencl)), and none of them runs code of the binary. The releases happen after the list's mutex is unlocked, so that a release that waits in the driver doesn't hold up the other renders. Since every render polls before it adds, finished submissions never pile up. The list's bound of 64 is for those that don't finish (a queue that the host never flushes or holds back, a hung device) and for the renders in flight: past it, the layer releases the oldest, after a poll. A fault is therefore logged at the end of its render, at a later GPU render or at the unload, or not at all if its submission was released first.

Neither the render nor `ofxsGPUUnload()`, which has no queue, may wait for the work. The kernels must therefore never read or write outside their buffers, which the index arithmetic and the descriptor checks of [Section 4.2](#42-image-descriptors) ensure.

The plug-in never returns `kOfxStatFailed` for a GPU-only problem. That status would tell the host that the render failed outright, rather than ask it to fall back.

## 8. Precision, NaN and determinism

The GPU render must match the CPU render within the tolerance of [R12](#1-requirements), and keep each pixel's NaN/infinity class. This section explains why that needs care, and what the kernels do.

With $g$ the GPU value and $c$ the CPU value of a sample of a float output, a finite sample passes when

```math
|g - c| \le \max\left(10^{-5}\,|c|,\ 10^{-6}\right)
```

A non-finite sample passes when $g$ is the same non-finite value as $c$: NaN, $+\infty$ or $-\infty$. A finite $c$ with a non-finite $g$, or the reverse, always fails. The sign of a NaN and of a zero is not compared.

For 8-bit and 16-bit outputs, $|g - c|$ must be at most one code value ([R12](#1-requirements)). This rule follows from R12 rather than being an exception to it. The integer store rounds to the nearest code ([Section 9.1](#91-pixel-fetch-and-store)), so a difference of one ulp before the store, well within R12, flips the output by one code wherever the value lies next to a rounding boundary. The store itself gives exactly the CPU's code, which a test of `ofxsGPUStore` against `ofxsClampIfInt` checks on every half-code boundary, so that the one-code rule cannot hide a store that truncates or rounds with a bias. Such differences are certain somewhere: FMA contraction, OpenCL's division accuracy, and the CPU's division of raw integers in the legacy unpremultiply ([ofxsMaskMix.h:658-669](#ref-supportext)) against the GPU's division of normalized values all produce them. The only exceptions to these rules are the subnormal alphas of [Section 8.4](#84-division-subnormals-and-devices-that-flush), on devices that flush subnormals.

### 8.1 Float arithmetic on every device

The kernels compute in single precision everywhere, because Metal has no double type, and double is optional in OpenCL 1.2 and slow on consumer GPUs. SupportExt's CPU code computes in float too, except in two places that use double for range or accuracy: the mix of two pixels (`ofxsMixValue`, [ofxsMaskMix.h:921-946](#ref-supportext)) and the weighted sums of the filters. The GPU code reproduces those places with the float-float arithmetic of [Section 3.3](#33-dialect-helpers). The same float code is the C++ reference, so the reference and the GPUs differ only by the rounding inside each device's arithmetic.

Every backend must round to nearest, ties to even. The error-free transformations of [Section 3.3](#33-dialect-helpers) give the exact rounding error only under that rounding mode, and MSL allows another: "Either round ties to even or round toward zero rounding mode may be supported for single-precision […] operations" ([MSL](#ref-msl), Section 8.2). C++ rounds to nearest by default. OpenCL requires round to nearest of the full profile only: for `CL_DEVICE_SINGLE_FP_CONFIG`, "For the full profile, the mandated minimum floating-point capability is: CL_FP_ROUND_TO_NEAREST | CL_FP_INF_NAN", while the embedded profile's minimum is "CL_FP_ROUND_TO_ZERO or CL_FP_ROUND_TO_NEAREST" ([OpenCL 3.0](#ref-opencl30), `clGetDeviceInfo`). So the layer checks `CL_FP_ROUND_TO_NEAREST` in `CL_DEVICE_SINGLE_FP_CONFIG` when it selects an OpenCL device, with the correctly rounded division of [Section 6.3](#63-opencl), and refuses a device without it with `kOfxStatGPURenderFailed`. Metal has no such query. The device tests check it on every device, which is the only check on Metal (the high part of `ofxsGPUTwoProd` and of `ofxsGPUTwoSum` against the correctly rounded product and sum computed in double, on random pairs and on ties), so a device that rounds toward zero fails them ([Section 11](#11-test-plan)). The Apple M5 Pro rounds to nearest: its `fma` matched a correctly rounded, round-to-nearest fma bit for bit ([Section 3.4](#34-math-functions)).

Compilers may fuse a multiplication and an addition within an expression into a fused multiply-add, on every backend: OpenCL's default contraction, clang's default for C++, and possibly MSL. This changes ordinary results by about an ulp and is allowed; no kernel tries to prevent it. The float-float helpers are written so that no contraction, within an expression or across statements, can change them ([Section 3.3](#33-dialect-helpers)).

### 8.2 Sums of many terms

A filter sums $n$ products $w_k v_k$. The CPU filters of SupportExt compute that sum in double. Only where it gives a NaN do they compute it again with a limit arithmetic, `OfxsFilterLimit` ([ofxsFilter.h:724-821](#ref-supportext), applied by `ofxsFilterWeightedSumLimit`, [ofxsFilter.h:1113-1131](#ref-supportext)). The limit arithmetic treats every infinite sample as the same huge value $M$. A zero weight then ignores its sample, opposite infinities of exactly equal weights cancel, and otherwise the larger weight wins; a NaN sample stays NaN.

The result of the CPU filter is therefore, exactly:

- NaN if a tap is NaN;
- otherwise, with $m = \sum_{k : v_k = \pm\infty} w_k \cdot \mathrm{sign}(v_k)$ the coefficient of $M$, $+\infty$ if $m \gt 0$ and $-\infty$ if $m \lt 0$;
- otherwise the double sum $f$ of the finite terms, converted to float.

Where the double sum is not NaN, it equals this limit value, so the two-step rule and the limit value are the same thing.

The accumulator `OfxsGPUSum` reproduces this value in float-float arithmetic, in one pass over the taps:

- **NaN.** A flag records whether any tap was NaN.
- **Infinite taps.** For an infinite tap, the accumulator adds $\pm(hi + lo)$ of its weight to the coefficient $m$, kept as a float-float value, and adds nothing to the finite part.
- **Finite taps.** For a finite tap, it adds the product of the scaled weight and the tap to the finite part $f$, a float-float value. The product is error-free: `ofxsGPUTwoProd` on $hi$, plus the product with $lo$.
- **Scaling.** The host scales the weights by $2^{-s}$, with $s = \max(0, \lceil \log_2 (2 \sum_k |w_k|) \rceil)$ (and $s = 0$ for zero weights), so that $s \ge 0$ and $2^s \ge 2 \sum_k |w_k|$: one bit of headroom. It writes the table already scaled: $hi$ and $lo$ of $w_k \cdot 2^{-s}$, computed in double. It passes $2^s$ in the parameter block as an exact float, `scaleUp`, which the result multiplies by; the kernel computes no power of two, since `exp2` is not exact on OpenCL. A table with $s \gt 127$ ($\sum_k |w_k| \gt 2^{126}$), whose `scaleUp` is not a float, fails with `kOfxStatGPURenderFailed`. The same applies to the gather's tap table. No exact partial sum can then exceed half the largest finite tap in magnitude. The headroom is needed because the float-float addition adds the rounded high parts of its operands first: without it, two high parts whose exact sum is within half an ulp of FLT_MAX can round to $+\infty$, and the next step computes $\infty - \infty$, a NaN, where the CPU gives FLT_MAX. A normalized blur ($\sum_k |w_k| = 1$) of taps near FLT_MAX did so in 0.74 % of random cases before the headroom was added. With it, no step overflows, whatever the weights: derivative and sharpening kernels with $\sum_k |w_k| \gt 1$, a centre weight above 1, or float weights that sum to slightly more than 1.
- **Result.** NaN if the flag is set. Otherwise $\pm\infty$ by the sign of $m$ when $m$ is non-zero. Otherwise $f$ rounded once to float, then multiplied by `scaleUp` $= 2^{s}$, which is exact, or $\pm\infty$ exactly when the scaled value times $2^s$ is beyond the float range. Rounding at the scaled binade gives the same bits as rounding the unscaled value, except where the scaled value is subnormal, far below the tolerance's absolute floor.

The CPU's sum carries 53 bits, and this one about 48. For $n$ taps, the error of the float-float sum is bounded by about $5 n u^2 \sum_k |w_k v_k| \approx n 2^{-45.7} \sum_k |w_k v_k|$, with $u = 2^{-24}$: per tap, $u^2$ for the split of the weight into its pair, $u^2$ for the rounding of the product of its low part, and $3u^2 + 13u^3$ for the double-word addition ([Section 3.3](#33-dialect-helpers)), rather than $n u \sum_k |w_k v_k|$ in float; the error of the CPU's double sum is bounded by about $n 2^{-53} \sum_k |w_k v_k|$. Even for $n = 181$, both are below $10^{-11} \sum_k |w_k v_k|$. Where the result is not much smaller than its terms, as for a Gaussian of positive data, this is far inside R12.

Under strong cancellation, it is not. R12 is relative to the result, and both errors are relative to $\sum_k |w_k v_k|$, which can be many orders of magnitude larger. For example, a box filter of three taps $-3 \cdot 10^{38}$, $1000$ and $3 \cdot 10^{38}$, each of weight $1/3$, has the exact value $333.33\ldots$. The CPU's double sum gives 0 where the compiler rounds each product, and about $7.04 \cdot 10^{21}$ where it fuses the product into the sum (clang on arm64, or GCC with `-march=x86-64-v3`): the spacing of doubles near $10^{38}$ is about $1.9 \cdot 10^{22}$, so either result is the rounding noise of the large terms, no closer to the exact value than the other. The float-float sum gives 0, one value of that noise. No comparison relative to the result can accept both, and neither is a defect.

The tests therefore compare a filter result $g$ with the CPU's $c$ by R12, or, when both are finite, by

```math
|g - c| \le \max(10^{-5} |c|, 10^{-6}) + n \, 2^{-44} \sum_k |w_k v_k|,
```

where the sum runs over the finite taps. The second term bounds the errors of both sums, $n 2^{-53}$ and about $n 2^{-45.7}$ of $\sum_k |w_k v_k|$, with a margin of about 3; the first term is R12, which covers the result's final rounding to float. For two passes, $n$ is the number of taps of both passes, and the sum is that of the second pass's terms plus each first-pass row's sum weighted by the absolute value of its vertical weight, since the first pass's error carries into the second. The bound depends only on the taps, not on the plug-in, so a Gaussian of mixed-sign high-dynamic-range data, or a Laplacian of values in the thousands, still needs no per-plug-in exception. The tests count the samples accepted by the second term only, which are the synthetic cancellation cases of [Section 11](#11-test-plan), and bound their number ([Section 10](#10-the-c-reference-build) gives the counts measured).

Two rare cases remain:

- **The coefficient $m$.** The CPU computes it from double weights, and the GPU from 48-bit ones. When opposite infinite taps have weights that are equal in their first 48 bits but differ in double, the GPU gives the finite part where the CPU gives $\pm\infty$. Symmetric kernels give mirrored taps exactly equal weights on both sides, so this cannot happen for them.
- **The overflow threshold.** A result within the sum's error bound above of the float overflow threshold, $2^{128} - 2^{103}$, may be finite on one side and infinite on the other.

The tests report both cases separately ([Section 13](#13-decisions)).

### 8.3 The mix near the float overflow

`ofxsMixValue` ([ofxsMaskMix.h:921-946](#ref-supportext)) computes $t\alpha + (1 - \alpha)s$, where $t$ is the processed sample, $s$ the source sample and $\alpha$ the weight. Its double products decide four cases. The GPU helper decides the same four cases, with $\beta = 1 - \alpha$ computed in float as on the CPU, and the conditions stated, as on the CPU, on the exact products $t\alpha$ and $s\beta$.

| Case | Condition | Result |
|---|---|---|
| A | Both exact products are infinite, with opposite signs. Since a product of two finite floats is always finite, this means that each product has an infinite factor and a non-zero factor. The weights may be infinite too, which an overflowing mask times Mix gives with the Mix clamp "none". | The product whose weight has the larger magnitude: $t\alpha$ if $\lvert\alpha\rvert \gt \lvert\beta\rvert$, $s\beta$ if $\lvert\beta\rvert \gt \lvert\alpha\rvert$. $0$ if $\lvert\alpha\rvert = \lvert\beta\rvert$, infinite magnitudes included. |
| B | Not A; one exact product is infinite (an infinite factor times a non-zero one), or both are, with the same sign; and neither is NaN. | That infinity. The float expression gives it too, except where the other product is finite but overflows in float to the opposite infinity: $\infty - \infty$ then gives a NaN, so 0, where the compiler rounds each product, and the infinity where it fuses one product into the sum. Deciding the case from the exact products, on both sides, removes that dependence. |
| C | Not A or B; neither exact product is infinite; and at least one of them is at least $2^{128} - 2^{103}$ in magnitude, so that its float product overflows although its factors are finite. | The exact sum, rounded once to float: $\pm\infty$ beyond the float range, and $0$ if it is NaN. |
| D | Otherwise | The float expression $t\alpha + \beta s$, and $0$ if it is NaN. |

In float, case B is detected from the signs of the infinite exact products, as case A is, and from whether the other exact product is NaN (a NaN factor, or an infinite factor times 0). Case C is detected as: $t$, $\alpha$, $s$ and $\beta$ all finite, and $t\alpha$ or $s\beta$ infinite in float. Round to nearest makes a float product infinite exactly when its exact value reaches the threshold.

The result of case C is computed in float-float arithmetic on scaled factors. Each of the four factors, $t$, $\alpha$, $s$ and $\beta$, is multiplied by $2^{-65}$. An exact product of two floats is below $2^{256}$, which the CPU's double holds, so every scaled product is below $2^{126}$ and the sum of two is below $2^{127}$: nothing overflows, even with both factors of a product near FLT_MAX. The products of the scaled $t$ and $\alpha$, and of the scaled $s$ and $\beta$, are each formed exactly with `ofxsGPUTwoProd`. Their four parts are summed with error-free sums, and the pair is rounded once to float. The result is then multiplied by $2^{65}$ twice; each step is exact, or overflows to $\pm\infty$ exactly when the sum is beyond the float range.

A product that triggers case C is at least $2^{128} - 2^{103}$, so it scales to at least about $2^{-2}$, and its error term stays a normal float. A product small enough to underflow after scaling, or to be flushed on a device that flushes subnormals, is negligible beside the one that triggered case C. The result agrees with the CPU's to within an ulp, cancellation included, though the roundings differ: the CPU rounds the exact sum to double and then to float. The only exception is a sum within about $3u^2 \approx 2^{-46.4}$ relative of the overflow threshold, the bound of the double-word addition ([Section 8.2](#82-sums-of-many-terms)).

A NaN product (a NaN factor, or an infinite factor times zero) beside a finite one falls through to case D and gives 0, as on the CPU. `ofxsMixNoSourceValue` ([ofxsMaskMix.h:951-957](#ref-supportext)) needs no double, and is ported as it is.

### 8.4 Division, subnormals and devices that flush

OpenCL 1.2 allows 2.5 ulp for a float division and 3 ulp for a square root, unless the correctly-rounded option is given. Those errors would be inside the tolerance on their own, and change no NaN or infinity class, but a later factor can amplify them beyond it, as a mask far above 1 does: the layer therefore always gives the option, and refuses devices that don't support it ([Section 6.3](#63-opencl)).

Subnormals are the sharper risk. The reference (un)premultiply rule divides by every alpha $b$ with $0 \lt b \lt 1$, subnormals included, and multiplies back by the same $b$ ([ofxsMaskMix.h:88-109](#ref-supportext)). On the CPU, for $`0 \lt b \lt \mathrm{FLT\_MIN}`$, the quotient is huge: infinite for $b$ below about $2.9 \cdot 10^{-39}$ when $|c| \le 1$, finite but huge above it. The premultiply then multiplies that quotient by $b$, which gives back about the colour, or an infinity. A device that flushes subnormals sees such a $b$ as 0, and its result is black.

Every alpha in $`(0, \mathrm{FLT\_MIN})`$ therefore gives a different pixel on such a device. The difference is in value (a finite colour against 0) and, below about $2.9 \cdot 10^{-39}$, in class too ($\pm\infty$ against 0). The legacy rule ignores alphas below FLT_EPSILON. A subnormal mask sample is read as 0 too, and such a device outputs the original image where the CPU mixes in the source with a tiny weight, so the two differ in class wherever a sample is infinite or NaN (measured on an Apple M5 Pro).

Subnormal inputs are not the only cause, since such a device also flushes results. A normal colour divided by an alpha near FLT_MAX, as the reference rule divides, gives a subnormal quotient: the premultiply multiplies it back to about the colour on the CPU, and to 0 on such a device. A subnormal colour multiplied by an alpha or a mask sample near FLT_MAX gives a normal result on the CPU, and 0 there. Which pixels differ therefore depends on the values that the kernel computes, not only on which inputs are subnormal.

**Measured on Apple GPUs.** An Apple M5 Pro, under macOS 27.3, MSL 3.0, `mathMode` safe and `mathFloatingPointFunctions` precise, flushes float subnormals both on input and on results:

- with $s = 10^{-40}$, read from a buffer, $s$ times a run-time 1 gives 0;
- $s$ plus 0 gives 0;
- $s \gt 0$ and $s \ne 0$ are both false;
- $10^{-20}$ times $10^{-20}$ gives 0;
- $\mathrm{fma}(s, 1, 0)$ gives 0;
- $0.5 / s$ gives $+\infty$.

A copy, `fabs` and negation keep the bits of $s$, as bit operations do. The same holds in fast mode. The C++ reference build of the kernels, run with the CPU's flush-to-zero mode, gives the M5 Pro's result at every sample of the copy and of the pixel functions, at the standard rule and with the same class. These are black-box measurements of one device and OS; other Apple GPUs are expected to behave the same, and the probe below checks each one.

OpenCL 1.2 makes subnormal support optional for float: `CL_FP_DENORM` in `CL_DEVICE_SINGLE_FP_CONFIG`.

**The rule** ([R13](#1-requirements)). A device that flushes is a documented per-device difference, and the kernels add no emulation. A probe kernel, `ofxsGPUProbeSubnormals`, defined once in `gpu/ofxsGPUBasics.h` and so the same on every backend, writes the results of $s \gt 0$, of $s$ times a run-time 1, and of a product of two normal floats with a subnormal result. Its input is a subnormal $s$ read from a buffer. The test suite runs the probe on each device it tests, and records the device as flushing if any result is flushed.

On such a device, the tests model it as the CPU with flush-to-zero: the C++ reference build of the kernels, run with the CPU's flush-to-zero mode, which reads and writes subnormal floats as 0 (FTZ and DAZ in MXCSR on x86-64, FPCR.FZ on arm64), gives the device's results. Following the project's pairing of known differences, `functional_gpu_runtime` compares the float copy and the pixel functions on a flushing device in two ways, with the subnormal samples in their inputs: a strict comparison with the C++ reference in its default mode, at the standard rule, which is an expected failure there (it fails the test if it passes, so that a device or kernel change that removes the difference is seen), and its twin, which passes only if every sample equals the reference run with flush-to-zero, at the standard rule and with the same NaN, $+\infty$, $-\infty$ or finite class. The probe, not the platform, decides which reference applies. On a platform where the tests can't set the flush-to-zero mode, they say so, and keep only the strict comparison, as an expected failure, without a twin. On the devices that keep subnormals (PoCL's CPU device in the Linux CI job) and in the C++ reference, every check compares with the default mode. The test output names the device and the probe's result. The render path runs no probe.

### 8.5 Determinism

Every output sample is computed by exactly one work item, in a fixed order of operations that does not depend on the work-group size, the grid's tiling or the scheduling. No kernel uses atomics, reductions across work items, or results of other work items of the same pass ([R10](#1-requirements)). On one device with one driver, a render is therefore bit-identical from run to run, which a test checks ([Section 11](#11-test-plan)). Between devices, results differ by rounding, within the tolerance.

## 9. The basic kernels

The first step provides the building blocks that the ported plug-ins share. Each is specified by the SupportExt CPU code it reproduces. The implementers may read that code, since it is our own, and each GPU helper reproduces its decisions one for one, except where [Section 8](#8-precision-nan-and-determinism) allows a float method in place of double.

### 9.1 Pixel fetch and store

**Fetch.** `ofxsGPUFetch(img, buf, x, y, c, edge, edgeRect)` reads sample $c$ of pixel $(x, y)$ of an image, as a float. Samples of integer depths are normalized to $[0, 1]$, divided in float by 255 or 65535, as `sampleToFloat` of [ofxsNonFinite.h:119-124](#ref-supportext) does. Float samples are returned as stored, NaN and infinities included.

The fetch's edge modes are those of SupportExt's filters, Black Outside and its absence ([ofxsFilter.h:1936-1985](#ref-supportext), and the tap clamping of [ofxsFilter.h:2066-2088](#ref-supportext)), and of the plug-ins' Border Conditions:

| Edge mode | Meaning |
|---|---|
| `OFXS_GPU_EDGE_BLACK` | Outside the edge rectangle, the pixel is black and transparent: every sample is 0. |
| `OFXS_GPU_EDGE_NEAREST` | Outside the edge rectangle, the coordinates are clamped to it, independently in $x$ and $y$: the nearest edge pixel is repeated. |

The edge rectangle defaults to the image's bounds. A caller may give another one, such as the region of definition, for plug-ins whose edges are those of the image's extent rather than of the fetched window.

After the edge mode is applied, a pixel is black if it lies outside the image's bounds, in an absent image, or in an image with empty bounds, as `getPixelAddress` returns no pixel there ([ofxsPixelProcessor.h:134-153](#ref-supportext)) and the filter taps then read black ([ofxsFilter.h:1976-1985](#ref-supportext)). The coordinates are clamped in 64-bit arithmetic, so that $x$ plus a large filter radius cannot overflow.

An input smaller than the render window, or offset from it, is therefore no special case. The kernel's grid covers the launch window, and each fetch decides by itself whether its pixel is inside the source.

A helper, `ofxsGPUFetchPixel`, reads the whole pixel as four floats, with the component expansion of `ofxsToRGBA` ([ofxsMaskMix.h:533-570](#ref-supportext)):

- Alpha gives $(0, 0, 0, a)$;
- XY gives $(x, y, 0, 1)$;
- RGB gives $(r, g, b, 1)$;
- a missing pixel gives $(0, 0, 0, 0)$.

**Store.** `ofxsGPUStore(img, buf, x, y, c, v)` writes a float $v$ to the sample:

- Float samples are stored as they are, NaN included, as `ofxsPix` does ([ofxsMaskMix.h:848-857](#ref-supportext)).
- For integer depths, $v$ is in $[0, \mathrm{maxValue}]$ before clamping. Integer samples are clamped to $[0, \mathrm{maxValue}]$ and rounded half away from zero with `round`, which gives exactly what `ofxsClampIfInt` gives by adding $0.5$ in double and truncating ([ofxsMaskMix.h:519-531](#ref-supportext)). Adding $0.5$ in float would not: the float just below $0.5$ plus $0.5$ rounds to 1.
- A NaN destined for an integer sample is stored as 0 on the GPU. Its conversion is undefined in C++ on the CPU, so the tests do not compare it.

Kernels write only the pixels of their launch window, which must lie inside the output's bounds. The host code checks this, as `PixelProcessor::process` does ([ofxsPixelProcessor.h:290-302](#ref-supportext)), and an empty window enqueues nothing.

### 9.2 The mask sample

The mask is read as `ofxsMaskMixWeight` reads it ([ofxsMaskMix.h:1021-1051](#ref-supportext)):

- the first sample of the mask pixel at $(x, y)$ (in a multi-planar effect, a mask may have more than one component);
- normalized by its depth's maximum;
- made finite: NaN gives 0, and $\pm\infty$ gives ±FLT_MAX;
- 0 where there is no mask pixel, outside its bounds or without a mask.

The mask has no edge mode.

### 9.3 The unpremultiply, mask, mix and premultiply stage

This stage turns a processed pixel into the output pixel, as the CPU processors do through `ofxsMaskMix.h`. Its GPU helpers carry the same parameters, packed into an `OfxsGPUMaskMixParams` member of the parameter block:

- `premult`, `premultChannel` (the channel that holds the alpha under the legacy rule, 3 by default), `premultInvert` and `premultRule` (legacy or reference);
- `domask`, `maskInvert`, `maskFringe`, `maskClamp` (none, weight, mask) and `mixClamp` (clamp, weight, none), as `int` codes with the values of the CPU enums;
- `mix`, as a float.

Each GPU helper reproduces one CPU function:

| GPU helper | CPU function it reproduces | Lines |
|---|---|---|
| `ofxsGPUUnPremult` | `ofxsUnPremult`: normalize, then divide by alpha, by $1 - \alpha$ with Invert, or by the reference factor, with its thresholds (`FLT_EPSILON`, an infinite alpha taken as FLT_MAX) | [ofxsMaskMix.h:584-676](#ref-supportext) |
| `ofxsGPUPremultReferenceFactor` | `ofxsPremultReferenceFactor` | [ofxsMaskMix.h:124-131](#ref-supportext) |
| `ofxsGPUPremult` | `ofxsPremult` (legacy, with Invert) and its reference-rule overload, through `ofxsPremultByInput`: multiply back and denormalize, with the signed zeros of `copysign` | [ofxsMaskMix.h:688-752](#ref-supportext), [766-793](#ref-supportext), [800-822](#ref-supportext) |
| `ofxsGPUMaskFringe` | `ofxsMaskFringe` | [ofxsMaskMix.h:310-317](#ref-supportext) |
| `ofxsGPUMaskFringeUnclamped` | `ofxsMaskFringeUnclamped`, Fringe on the raw mask, for the mask clamp "weight" (added after the cited commit) | `ofxsMaskMix.h` |
| `ofxsGPUMixClamped` | `ofxsMixClamped` (float) | [ofxsMaskMix.h:403-415](#ref-supportext) |
| `ofxsGPUMaskClampedWeight` | `ofxsMaskClampedWeight` (since the cited commit, Fringe applies to the raw mask with the mask clamp "weight") | [ofxsMaskMix.h:432-450](#ref-supportext) |
| `ofxsGPUMaskMixWeight` | `ofxsMaskMixWeight`, with the mask sample of [Section 9.2](#92-the-mask-sample) | [ofxsMaskMix.h:1021-1051](#ref-supportext) |
| `ofxsGPUMixValue`, `ofxsGPUMixNoSourceValue` | `ofxsMixValue` (by the method of [Section 8.3](#83-the-mix-near-the-float-overflow)) and `ofxsMixNoSourceValue` | [ofxsMaskMix.h:921-957](#ref-supportext) |
| `ofxsGPUMaskMixPix` | `ofxsMixPix` (no mask) and `ofxsMaskMixPix`: the shortcuts for weight 0 (the source, or 0 without a source pixel) and weight 1 (the processed pixel), and the mix otherwise | [ofxsMaskMix.h:962-1002](#ref-supportext), [1056-1102](#ref-supportext) |
| `ofxsGPUPremultMaskMixPix` | `ofxsPremultMaskMixPix`: premultiply by input, mask and mix, then keep the input alpha under the reference rule (`ofxsPremultKeepInputAlpha`) | [ofxsMaskMix.h:1112-1138](#ref-supportext), [828-845](#ref-supportext) |

The comparisons with 0 and 1 in the shortcuts are float comparisons, as on the CPU.

The pixel arrays are private `float[4]` arrays, indexed by a component count that is a run-time value from the descriptor. The CPU templates' compile-time branches on `nComponents` become run-time branches. These are uniform across a launch and cost nothing measurable.

The source pixel of the mix is fetched only where the CPU fetches it: when masking, or when Mix is not 1 (`ofxsMaskMix`, [ofxsMaskMix.h:1192-1217](#ref-supportext)). The legacy unpremultiply of an integer image divides the raw samples by the raw alpha on the CPU ([ofxsMaskMix.h:658-669](#ref-supportext)). The GPU divides the normalized values instead, which gives the same quotient up to rounding.

**The first kernel.** `ofxsGPUCopyMaskMix` is the GPU twin of `PixelCopierPremultMaskMix` ([ofxsCopier.h:636-765](#ref-supportext)), the CPU copier that premultiplies an unpremultiplied processed image, then masks and mixes it with the original image. Its buffers are:

| Index | Buffer | Role |
|---|---|---|
| 0 | `p`, an `OfxsGPUCopyParams` | The parameter block. |
| 1 | `src` | The processed image, unpremultiplied: it gives $t$. It is read at the output pixel's coordinates, under the block's source boundary. |
| 2 | `orig` | The original image: the mix's source $s$, and, for an RGBA output, the input alpha of the reference rule (`ofxsPremultInputAlpha`, 0 where it has no pixel). It is read at the output pixel's coordinates, with no boundary. |
| 3 | `mask` | The mask, read as [Section 9.2](#92-the-mask-sample) says, at the output pixel's coordinates. |
| 4 | `dst` | The output. |

Any of `src`, `orig` and `mask` may be absent, by the rule of [Section 4.2](#42-image-descriptors). The block `OfxsGPUCopyParams` holds, after its window `win`:

- `srcDesc`, `origDesc`, `maskDesc` and `dstDesc`, the `OfxsGPUImageDesc` of the four images;
- `srcBoundary`: 0 for black, where a missing source pixel makes the output pixel 0 in every component, with no mask or mix, as on the CPU; 1 for nearest, which clamps the coordinates to the source's bounds. As on the CPU, a source with empty bounds is treated as black;
- `mm`, the `OfxsGPUMaskMixParams` above.

For each pixel, the kernel follows the CPU copier's steps:

1. It fetches the source pixel, normalized and expanded to four floats ([Section 9.1](#91-pixel-fetch-and-store)).
2. It picks the input alpha as the copier does: for an RGBA output with an original image, the original pixel's alpha; otherwise, for an RGBA source, the source's alpha; otherwise none.
3. It premultiplies with `ofxsGPUPremult`.
4. It masks and mixes with `ofxsGPUMaskMixPix`.
5. With premultiply on and the reference rule, for an RGBA output with an input alpha, it writes the input alpha back, as `ofxsPremultKeepInputAlpha` does.

The fetch normalizes integer samples by dividing by the maximum value, as `sampleToFloat` does. The copier multiplies by the float reciprocal instead. The two differ by at most an ulp, within R12 and the integer rule.

The CPU copier has no Mix clamp argument, and uses the default clamp, so the kernel's comparison with the copier uses `mixClamp` clamp. The other Mix clamps, and `ofxsGPUUnPremult`, which the copier doesn't call, are tested against loops over the CPU functions ([Section 11](#11-test-plan)).

**Not ported in this step.**

- *Mixed formats.* Source, original and output must have the same depth and the same number of components. The copier allows a source of another depth or component count, but no plug-in's GPU path needs that yet.
- *The periodic boundary.* The copier's source boundary 2 (periodic repeat) is not ported.
- *Two-component (XY) images.* The copier handles 1, 3 and 4 components only, so an XY image has no CPU twin.

Nothing in the layer checks these cases: the kernel reads any `srcBoundary` other than 1 as black, and takes the output's depth for the original image's samples. A plug-in whose parameters select the periodic boundary or mixed formats therefore declares no GPU support on that instance ([R17](#1-requirements)), and renders on the CPU if a host still enables the GPU for it.

### 9.4 The separable 1D pass

`ofxsGPUFilter1D` convolves an image along one axis with a table of weights; it is the building block of the separable blurs. Its parameters are:

- the axis;
- the radius $r$, and the $2r + 1$ weights $w_{-r} \dots w_{r}$, an uploaded `OfxsGPUWeight` table computed by the plug-in in double;
- the exact float `scaleUp` $= 2^s$ of [Section 8.2](#82-sums-of-many-terms), the weights being uploaded already scaled by $2^{-s}$;
- the edge mode and the edge rectangle;
- the input and output descriptors;
- the reduction: sum, minimum or maximum.

For the sum, an output sample along $x$ is

```math
o(x, y) = \sum_{k=-r}^{r} w_k \, v(x + k, y)
```

where $v$ is the fetch of [Section 9.1](#91-pixel-fetch-and-store), summed in the order $k = -r \dots r$ with the accumulator of [Section 8.2](#82-sums-of-many-terms). The weights are general, not assumed symmetric, so the same pass also serves the derivatives.

For the minimum and the maximum, the weights are ignored, and the pass folds the taps in the same order:

- with `ofxsGPUMinF(acc, v)` or `ofxsGPUMaxF(acc, v)`, starting from the first tap, by default;
- with the argument order reversed, when the parameter block asks for it.

The plug-in that uses this mode, a dilate or an erode, chooses the order that its CPU path has.

The output is float, written to a scratch buffer or to the output image.

**Two passes.** For a 2D separable filter, the first pass writes an intermediate float buffer, and the second pass reads it. The first pass uses the filter's edge rectangle as it is, as the single pass and the gather do: nearest edges clamp to the rectangle, and the fetch reads black outside the source's bounds. A rectangle larger than the bounds, such as the plug-in's region of definition over a cropped input image, therefore gives the same result in one pass, in two passes and in the gather. `ofxsGPUSeparableFirstPass(renderWindow, edgeRect, srcBounds, r, edge)` returns the first pass's window. Let the edge rectangle have the rows $[e_1, e_2)$ (for black edges, intersected with the source's bounds, since the rows outside them are black either way). Let the render window have the rows $[Y_1, Y_2)$. Then:

- **Nearest edges.** The first (horizontal) pass is launched over the rows from $\mathrm{clamp}(Y_1 - r, e_1, e_2 - 1)$ to $\mathrm{clamp}(Y_2 - 1 + r, e_1, e_2 - 1)$, both included. The second (vertical) pass clamps its row coordinates to that range. Every clamped row of the 2D filter lies in that range, even when the source lies entirely above or below the render window extended by $r$. So clamping in two passes is the same as clamping each 2D tap $(x + i, y + j)$ to the rectangle in both axes. Rows of the rectangle outside the source's bounds are computed, and are black, so that the second pass clamps to them as the single pass does. The window is left empty when the rectangle, the source or the render window is empty, and every output sample is then 0.
- **Black edges.** The first pass is launched over the rows of $[\max(e_1, Y_1 - r), \min(e_2, Y_2 + r))$, and the second pass reads the rows outside that range as black. If the range is empty, every output sample is 0.

In both cases, the first pass covers the columns of the render window, and the second pass covers the render window.

The intermediate values are floats, so a first-pass result that is $\pm\infty$ carries no limit coefficient into the second pass. The two-pass result is the 1D rule applied twice, which is what SupportExt's CPU two-pass filters do: their vertical pass recomputes the limits of the first pass's values (`verticalPassLimit` in `ofxsFilter.h`). The tests compare against that rule ([Section 11](#11-test-plan)).

The plug-ins' own CPU filters, such as Blur 5's FIR Gaussian, define which rectangle their edges use and how their weights are built. Those choices belong to the plug-in's port, which passes them to this pass.

### 9.5 The 2D gather

`ofxsGPUGather2D` sums, for each output pixel, the weighted samples at a table of integer offsets, with the same edge modes:

```math
o(x, y) = \sum_k w_k \, v(x + dx_k, y + dy_k)
```

The taps are an uploaded `OfxsGPUTap` table, and they are summed in table order with the accumulator. The gather covers non-separable kernels, such as a disc or a custom convolution. It is also the template for the gathers of later steps, whose taps are computed per pixel: motion-blur samples, and transformed and filtered positions. Those later gathers reuse the fetch and summation helpers.

The filters of `ofxsFilter.h` and their weights are computed in the kernel, never by a texture unit, whose interpolation precision is unspecified.

## 10. The C++ reference build

The C++ build of the kernels runs the same source with no GPU. It tests the kernels on every CI machine against SupportExt's CPU functions, and it gives each GPU backend a reference that computes the same float arithmetic.

`ofxsGPUReference.h` is used with `OFXS_GPU_BACKEND_CPP` defined. It provides the driver `OFX::GPUReference::forEachPixel(window, f)`, a function template. It loops over the rows and columns of `window` (an `OfxRectI`) in a single thread, and calls `f(ix, iy)` with the indices from 0. A test includes `ofxsGPUReference.h`, which includes the C++ compatibility header and `gpu/ofxsGPUParams.h` at global scope, then includes the kernel sources inside `namespace OFX { namespace GPUReference { … } }` ([Section 3.2](#32-the-macros-of-the-compatibility-headers)). It calls each kernel through a lambda, for example `[&](int ix, int iy) { OFX::GPUReference::ofxsGPUCopyMaskMix(&p, src, orig, mask, dst, ix, iy); }`. The test passes the parameter block and plain host buffers laid out as [Section 4.2](#42-image-descriptors) says; it fills the block's window itself, as the layer does on the GPU.

The reference compiles as C++17, C++20 and C++23. It uses the same floating-point flags as the production plug-ins, without fast math ([R3](#1-requirements)), plus the double-promotion warning as an error. It is linked only into tests: plug-ins render on the CPU with their CPU processors, as before. Consumers get it through the component `GPU_REFERENCE` ([Section 5](#5-embedding-the-kernels-with-cmake)), so that the tests of a later step in openfx-misc can run that step's kernels in C++.

**Contraction.** The reference keeps the compiler's default contraction, with no `-ffp-contract` option: a flag whose only effect would be to make GCC contract like clang and the GPU compilers is the kind of parity code that the project guidelines forbid [(Maintainer Guide, Reference host)](https://natron.readthedocs.io/en/rb-2.6/maintainers/guidelines.html#reference-host-its-features-not-its-bugs), and the float-float arithmetic needs none, since contraction cannot change it ([Section 3.3](#33-dialect-helpers)). GCC's default in its GNU modes is `fast`, clang's is `on`, and GCC before version 14 treats `on` as `off` [(GCC manual)](#ref-gcc).

**The mix bound.** Contraction still changes ordinary float expressions by about an ulp, on either side. Where a result cancels, that ulp is large beside the result, and the tests allow for it: the sums by the bound of [Section 8.2](#82-sums-of-many-terms), and the mix as follows. In the mix $t \alpha + s (1 - \alpha)$, a compiler may fuse a product into an addition on one side and not on the other: GCC's default fuses the CPU's product of Mix and the mask sample into $1 - \alpha$, for example. Where the two terms cancel, the results then differ by up to an ulp of a term. The tests accept two finite mix results within R12's bound plus $2^{-22} M (2 |\alpha| + 1)$, with $M$ the largest finite sample of the same channel that feeds the two terms and $|\alpha|$ bounded by $|\mathrm{Mix}| (1 + |m|)$ for the mask sample $m$ (an infinite one counts as FLT_MAX, since both sides clamp it to the float range). The class must always be the same: an infinite result is never accepted against a finite one, nor against the opposite infinity, and a NaN never is.

**Measurements.** On 2026-12-25, of nearly 12 million checks, the mix's cancellation term was needed by no sample with Apple clang on arm64 and with GCC 13 at `-O2`, and by 30 to 256 float samples per family with GCC 13 at `-O2 -march=x86-64-v3`, whose fused multiply-adds change the CPU side; the sums' term by 96 (clang) or 36 (GCC) samples of the 1D pass, 18 or 0 of the two passes, and 0, or 12 with GCC `-march=x86-64-v3`, of the gather. These counts are an indication, not a specification: the tests bound each family's count just above them ([Section 11](#11-test-plan)).

The same kernel sources therefore compile in three ways: as C++ in the tests, as OpenCL C on PoCL and GPUs, and as MSL on the Mac. A construct outside the dialect fails at least one of these builds in CI.

## 11. Test plan

The tests check three things:

- that the dialect compiles on every backend;
- that the kernels match SupportExt's CPU functions within the tolerance and with the same NaN/infinity class;
- that the device layer handles the host's objects and errors correctly.

The tests run where they can, and say why they skip.

| Test | Where | What it checks |
|---|---|---|
| C++ reference against the CPU functions | Every CI job (Linux, Windows, macOS), in `tests/cmake/functional` | `ofxsGPUCopyMaskMix` against `PixelCopierPremultMaskMix`, over 1, 3 and 4 components, depth, premultiply rule and Invert, premultiply channel, mask clamp, Fringe and Invert Mask, with and without an original image and a mask, with black and nearest source boundaries, and with Mix in $`\{0, 0.3, 1, 2, -1, \mathrm{NaN}\}`$. The three Mix clamps are tested against a test-side loop over `ofxsPremultMaskMixPix` and `ofxsMaskMixPix`, which take the Mix clamp, through a test kernel that calls `ofxsGPUPremultMaskMixPix` and `ofxsGPUMaskMixPix`. That test kernel also tests `ofxsGPUUnPremult` against a loop over `ofxsUnPremult`. The sample sweeps include 0, subnormals, values near FLT_MAX, $\pm\infty$ and NaN. The 1D pass against the CPU 1D rule in double with its limit arithmetic, including taps $+\infty$ and $-\infty$ with different weights, a zero weight on an infinite tap, weights above 1 on taps near FLT_MAX, and mixed-sign data with cancellation. The mix near the float overflow, through `ofxsGPUCopyMaskMix` with float RGBA images, premultiply off, a float mask of FLT_MAX with the mask clamp "none", and Mix 0.3. With a source sample $t = 3 \cdot 10^{38}$ and an original sample $s = 2 \cdot 10^{38}$, the output is $+\infty$, and with the two swapped, $-\infty$. The two-pass filter against the 1D rule applied twice. The 2D gather against a direct double sum with the same limit rule. The minimum and maximum reductions against `std::min` and `std::max` folds. All with Black and Nearest edges, inputs smaller than the window, inputs offset beyond the window plus the radius, absent inputs and empty bounds. The rules of [Section 8](#8-precision-nan-and-determinism) apply, the integer rule included. |
| Parameter block layout | Every CI job, and every backend | The host's `static_assert`s, and a kernel that copies a block's fields to a buffer, compared field by field. |
| Subnormal probe | Every backend | `ofxsGPUProbeSubnormals`, whose result selects the reference of [Section 8.4](#84-division-subnormals-and-devices-that-flush). The test output reports it with the device's name. |
| Math functions | Every backend | `exp`, `exp2`, `log`, `log2`, `pow`, `sin`, `cos`, `sinpi`, `cospi`, `atan2`, `fmod` and `sqrt` of the dialect, and the division `x / y` (`sxGPUTestMath`), on 2^20 inputs each, a quarter each in [-100, 100], of magnitude 2^-20 to 2^20 with both signs, in [0, 10] (the positive bases of `pow`), and pairs of 16 special values (zeros, infinities, NaN, subnormals, FLT_MAX), against the CPU's in double rounded to float, at R12 with the same NaN and infinity class; on a device that flushes subnormals, a result may also be that of R13's model, the inputs and the result flushed to zero. Each function's finite results must also be within its bound in ulps of the CPU's correctly rounded result: those of OpenCL 1.2's full profile ([OpenCL 1.2](#ref-opencl12), §7.4, Table 7.1: 3 ulp for `exp`, `exp2`, `log` and `log2`, 4 for `sin`, `cos`, `sinpi` and `cospi`, 6 for `atan2`, 16 for `pow`, `fmod` exact), on every backend but Metal, where those of MSL's precise math apply ([MSL](#ref-msl), §8.4, Table 8.1: 4 ulp for `exp`, `exp2`, `log` and `log2`, the others as OpenCL's); the division correctly rounded everywhere, as the unpremultiply rules need ([Section 8.4](#84-division-subnormals-and-devices-that-flush)); `sqrt` correctly rounded everywhere but on SYCL, whose specification leaves the functions' accuracy to the backend ([SYCL](#ref-sycl), §4.17.4), and where AdaptiveCpp's `sqrt` on the A10G is within 1 ulp, its bound ([Section 6.7](#67-sycl)). On a device that flushes subnormals, the bound applies against R13's model where an input is subnormal, and only a result whose reference is below FLT_MIN is left to R12, so that an early underflow to 0 fails; a check on the CPU shows that it does. The test prints how many results equal the CPU's correctly rounded one, and the largest distance in ulps: all of them on CUDA, whose functions are LLVM libc's ([Section 6.5](#65-cuda)). |
| IEEE semantics | Every backend | `isnan`, `isinf`, comparisons with NaN, `copysign` on zeros, `fma`, and division by zero: this checks that fast math is off. Round to nearest, ties to even, of products and sums (`sxGPUTestRounding`) ([Section 8.1](#81-float-arithmetic-on-every-device)). |
| OpenCL on PoCL | The Linux x86-64 CI job (on arm64, the layer refuses PoCL's device: [Section 6.3](#63-opencl)), with PoCL's CPU device and the ICD loader installed from the distribution's packages at run time (no headers); and the Windows MSYS2 job, with MSYS2's PoCL registered with the runner's ICD loader | The same cases through `ofxsGPU.h`, with a test-created context and in-order queue standing in for the host. Also: the program cache (one build per device), the refusal of an out-of-order queue, and determinism (two renders, bit-identical). |
| Metal | The maintainer's Mac, and the macOS CI job on the runner's paravirtual device | The same cases, with the system default device and a new queue. Also: the compile options (the IEEE test above), nil binding of absent images, and determinism. |
| Error paths | Every backend | An unsupported depth or layout gives `kOfxStatGPURenderFailed` before anything is enqueued. A build failure is reported once and remembered. A request above the single-allocation limit gives `kOfxStatGPUOutOfMemory`. |
| Dialect compile | Every backend, and the compile check | Every kernel source builds as OpenCL C 1.2 (`-cl-std=CL1.2 -Werror` with clang's OpenCL front end), as MSL 3.0, and as C++17, C++20 and C++23 with the double-promotion warning as an error. The compile check also compiles each `gpu/*.h` on its own with `OFXS_GPU_BACKEND_CPP`, and `ofxsGPU.h` and the `GPU` sources both with and without the `OFX_EXTENSIONS_*` definitions, since the GPU API is standard OFX 1.5. |
| Host fallback (before the first ported plug-in ships) | hostDemo, Natron 2.6 and Resolve, black-box | That each host renders on the CPU after `kOfxStatGPURenderFailed` and `kOfxStatGPUOutOfMemory`. That it respects an instance's "supported" property ([R17](#1-requirements)). |
| End to end (later steps) | openfx-misc | hostDemo with `--gpu=opencl` and `--gpu=metal` on the ported plug-ins, and `rendertest.sh` with `RENDERTEST_GPU=opencl` or `metal`, against the CPU render. |

In `tests/cmake/functional`, three tests run the rows that need no device:

- `functional_gpu_reference` runs the C++ reference against the CPU functions, the parameter block layout kernel, the IEEE semantics and the subnormal probe on the CPU, the weight and tap tables of `ofxsGPU.h`, and two direct tests: `ofxsGPUStore` against `ofxsClampIfInt`, exactly, and the accumulator's float-float accuracy without R12's relative term. It prints, for each family, how many samples only the cancellation terms of the mix (Section 10) and of the sums (Section 8.2) accepted, and fails above a ceiling set just above the largest count measured on the CI platforms, so that a loss of accuracy that still fits within those terms is seen; CI prints these counts in a step of its own;
- `functional_gpu_dialect_opencl` compiles the basic kernels and the test kernels as OpenCL C 1.2 with clang's OpenCL front end (`-x cl -cl-std=CL1.2 -Wall -pedantic -Werror`, so that clang's extensions, such as variadic macros, fail as they do on other OpenCL compilers), which needs no OpenCL runtime;
- `functional_gpu_dialect_metal`, defined on macOS only, compiles them as MSL 3.0 with Xcode's `metal` compiler (`-std=metal3.0 -Wall -Werror`).

Each dialect test is defined only where CMake finds its compiler (on Windows, the OpenCL one: the MSYS2 job runs it with MSYS2's clang, and the MSVC job with the runner's LLVM clang). It first compiles a trivial kernel, and skips, printing why, where that fails: for Metal, an Xcode without its Metal toolchain component.

Two more tests run the rows that need a device, through `ofxsGPU.h` and the backend of the platform: Metal on macOS, OpenCL elsewhere. `functional_gpu_runtime` opens a device and a queue that stand in for the host's: Metal's system default device and a new queue, or, with an in-order queue, the first device of the first platform (of the platforms whose name contains `SX_OPENCL_PLATFORM`, if that variable is set) whose first device gives a context and a queue. It then checks:

- the embedded source of [Section 5](#5-embedding-the-kernels-with-cmake): its length, the form of its SHA-256, the inlined includes, each file once, the `#line` directives and their relative names;
- the render arguments: the API of a render, the refusal of two APIs, of a Metal texture render and of an API that no describe declared, and the "supported" properties of a descriptor (an instance's are `functional_gpu_decision`'s);
- the parameter block layout, the IEEE semantics and the subnormal probe on the device, which the test prints with the device's name;
- the math functions on 2^20 inputs each against the CPU's, as the table above says;
- `ofxsGPUCopyMaskMix` on 8-bit, 16-bit and float images, against the C++ reference, with and without a mask (an absent image binds as null), with both source boundaries, both premultiply rules, premultiplied or not, the three mask clamps and three Mix values;
- the two-pass filter through a scratch buffer and the 2D gather against the reference, each rendered twice to check that the results are bit-identical;
- the pixel functions, through the test kernel of the C++ reference;
- the error paths: an output that doesn't contain the window, an image whose bounds exceed its buffer, row bytes that are odd or negative, a half-float image, a source that doesn't build, a kernel name that the source doesn't have, an empty table, a scratch buffer above the allocation limit and one whose size would wrap in 64 bits, an out-of-order OpenCL queue, a missing queue, and a Metal texture render as OFX defines it (the texture flag alone);
- a render that fails after its first pass, in the layer's checks of a second launch and in a later allocation: on Metal, nothing of it runs; on OpenCL, the test prints whether the first pass ran;
- the program cache, through an internal build counter: a second render of a source builds nothing, a failed build is not tried again, and a render after the last `ofxsGPUUnload()` and a new `ofxsGPULoad()` builds again;
- on OpenCL, that the build options name no relaxed-math option. On Metal, the IEEE checks above fail with fast math, as measured;
- that a render returns before its kernel has run: a busy kernel over 1920x1080 is made longer until the render and the wait after it take 40 ms, and the best of four renders of it must return in less than half of its time (a render that waits never does; another process's work on the device can stall one). Where even the longest kernel takes less, the test prints that it measured nothing. On an NVIDIA A10G, the return took the whole kernel time when the layer released its buffers at the end of the render;
- the submissions of [Section 7](#7-errors-and-fallback), through internal counters: a render releases the submissions that have completed; renders on a queue that the test holds return, and keep their queued submissions, and none of them waits, the first included, whose start releases the previous render's submission (each must return within 100 ms; they return in 0.03 to 0.09 ms on an NVIDIA A10G, where the first took the whole hold before the buffer pool of [Section 4.3](#43-scratch-and-uploaded-buffers)); on OpenCL, the finished renders' buffers are kept in the pool, and `ofxsGPUPurge()` releases them and the finished submissions; at most 64 submissions are kept, and the last `ofxsGPUUnload()` releases them all, the queued ones too, without waiting for their events; a failed submission (a user event set to an error, or an object that answers a command buffer's error) is logged at the next render. The queued and failed submissions are stand-ins that no command waits on. The test holds an OpenCL queue with a busy kernel, calibrated to about 1.5 seconds on the device, and a Metal queue with a command buffer that waits for a shared event. It never holds an OpenCL queue with a user event: releasing an OpenCL object other than an event while a command waits on an unset user event is undefined behaviour ([OpenCL 1.2](#ref-opencl12), `clSetUserEventStatus`), and every render releases its kernel objects. If the hold has ended by the time the renders have returned, because the device ran the busy kernel faster than its calibration or because a render waited for it, the test tries once more with a hold twice as long, and then fails. On Metal, a watchdog thread ends the hold after 20 seconds, so that a render that waits fails the test instead of hanging it.
- on CUDA, the host's own contexts: renders on a context that the test creates, one of them kept on a held stream, then that context destroyed (`cuCtxDestroy`) and a render on another context, and the last unload: neither touches the destroyed context ([Section 6.5](#65-cuda)); near the end of the test, before that destroyed context, a reset of the primary context (`cuDevicePrimaryCtxReset`), whose handle stays and gets another id, after a render whose submission is kept: the next render must drop that submission's event without calling into its context (an internal counter) and keep nothing of it, which only the layer's id check gives, since pushing the reset context succeeds; and a render without a stream whose kernel faults (an internal switch) fails with `kOfxStatGPURenderFailed`, and the next one succeeds;
- on OpenCL, the buffer pool of [Section 4.3](#43-scratch-and-uploaded-buffers): every size class holds its size and is at most $2^{1/2}$ times larger (past the rounding to 256 bytes), over 100,000 sizes from 1 byte to 2 GB, and both kinds of classes occur; a render of a window of the same classes as a finished one creates no buffer; a render on a second queue of the context takes none of the first queue's buffers, while a render on the first queue reuses them; an allocation that fails for want of memory once (an internal switch makes the layer's next allocations fail) releases the pool and succeeds on its retry, and one that fails twice fails the render with `kOfxStatGPUOutOfMemory`; a write that fails so (another switch) fails the render with `kOfxStatGPUOutOfMemory` and releases the pool. On a GPU, or with `SX_GPU_POOL_STUDY=1`, the test also renders 200 random windows from 64x64 to 3840x2160 and 200 of a viewer's windows from 960x540 to 1920x1080, and prints the median and the slowest render's time, the buffers evicted and created during the slowest, the buffers evicted past the cap and the most the pool kept (the numbers of [Section 4.3](#43-scratch-and-uploaded-buffers) on an NVIDIA A10G); it checks nothing there, and a CPU device (PoCL) skips it, which would hold gigabytes of host memory.

Two things are not tested, because no test device can be made to produce them on demand: the statuses of the backends' own allocation failures (a nil Metal buffer; OpenCL's allocation error codes only through the layer's switches above), which map to `kOfxStatGPUOutOfMemory` as [Section 7](#7-errors-and-fallback) lists, and leaks of the backends' objects.

At the end, the test writes a device report, `gpu_device_report.json` in its working directory (or the file that `SX_GPU_DEVICE_REPORT` names). The jobs of `build-one.yml` keep it as an artifact, so that a driver or runner-image update that changes results shows up as a difference between two runs, not only as a failure; the Ubuntu arm64 job of `ci.yml` keeps none. It is a JSON object with these keys:

| Key | Type | Meaning |
|---|---|---|
| `backend` | string | `"OpenCL"`, `"Metal"`, `"CUDA"`, `"HIP"` or `"SYCL"` |
| `device` | string | the device's name, as the layer reports it; empty when the layer refuses the device |
| `driver` | string | on OpenCL, `CL_DRIVER_VERSION` and `CL_DEVICE_VERSION`, joined by a comma; on Metal, `"macOS "` and the OS version, major.minor.patch; on CUDA, `"CUDA "`, the driver's CUDA version (`cuDriverGetVersion`) and the device's compute capability, as `"CUDA 13.0, sm_86"`; on HIP, `"HIP driver "`, `hipDriverGetVersion`'s number and the compute capability; on SYCL, the device's version and driver version and the platform's name |
| `subnormalProbe` | array of 3 integers | the three results of `ofxsGPUProbeSubnormals` ([Section 8.4](#84-division-subnormals-and-devices-that-flush)), 1 where the device keeps the subnormal; -1 when the probe didn't run |
| `flushesSubnormals` | boolean | whether any probe result is 0 (false when the probe didn't run) |
| `firstRenderMs` | number | the time of the first render, with the program's build, in milliseconds; -1 when no render ran. It varies from run to run: it is informative, and a comparison of two reports leaves it out |
| `cancellationOnly` | object of integers | for every family of checks that ran, named as the test's groups are (such as `"ofxsGPUCopyMaskMix, 8 bits"`), the number of samples accepted only by a cancellation bound, 0 included; on a flushing device, the float copy families and the pixel-function family count the twin's comparison with the flush-to-zero reference, not the strict comparison, and count 0 where the tests can't set the flush-to-zero mode; renaming a group renames its key |
| `refused` | string | the layer's reason when it refuses the device, empty otherwise |
| `failures` | integer | the number of failed checks of the run |

The counts are exact for a passing run only: a check that fails can skip the checks after it in the same expression. When no device opens, no report is written; when the layer refuses the device, the report has the backend, the driver, the reason and the checks so far, and nothing else. A report that can't be written is said in the test's output, without failing it.

The test prints the time of its first render, which builds the program, for the record of [Section 13](#13-decisions), and CI prints that line, the device's name and its subnormal probe (or why the test skipped) in a step of its own, from ctest's log of the run (`Testing/Temporary/LastTest.log`): a second run would find the drivers' caches warm. Its ctest timeout is 15 minutes, since run-time Metal compilation can take minutes on the macOS runners. The two-pass filter and the gather are rendered with the source's bounds as the edge rectangle and with a larger one.

`functional_gpu_runtime_disabled` and `functional_gpu_runtime_disabled_list` check that `OFXS_GPU_DISABLE=1`, and a list of the APIs' names as they are written (` Metal, OpenCL `), leave every API out. The runtime test skips, and prints why, where no device opens or the layer refuses the device, unless `SX_GPU_REQUIRE_DEVICE=1`, where it fails.

`functional_gpu_unload`, on Linux and macOS, checks that the layer runs no code of a plug-in's binary after the host unloads it ([Section 7](#7-errors-and-fallback)). A module with its own copy of the layer, exported as a plug-in is, renders once, which builds its program, so that no compile happens while the queue is held. It then renders a kernel on a queue that the test holds, as `functional_gpu_runtime` does (a busy kernel on OpenCL, a shared event on Metal), and calls `ofxsGPUUnload()`. The test then unloads the module with `dlclose`, checks that it is no longer loaded (with `dlopen` and `RTLD_NOLOAD`, and on macOS also in dyld's image list) and that the hold still lasts, lets the queue run and waits for it. A completion callback registered by the render would call unmapped code, and the test would crash, as it did on every run with the former OpenCL event callback (NVIDIA A10G) and Metal completed handler (Apple M5 Pro). If the hold ended before the render returned, the render waited for it or the busy kernel was too short: the test tries once more with a hold twice as long, and then fails. The layer's last unload waits for no event: it keeps the host copies that the queued render's writes read ([Section 6.3](#63-opencl)). NVIDIA's driver, though, waits in its release of the queued render's buffers until the hold has run, so the kernel has run before the `dlclose` and the case can't be exercised there: when the unload returns only once the hold has ended, twice, the test checks that nothing crashed and skips with the line "SKIPPED: dlclose with pending work: not exercised on this driver", which ctest reports as a skip. It exercises the case on Metal (Apple M5 Pro), where a wait in the unload fails it, after the same 20-second watchdog. CI's OpenCL device for it is PoCL, whose release should not wait now that the layer's unload doesn't: that is not verified locally, and the CI log shows which of the two lines it printed. Then, as a host's plug-in rescan does, it loads the module again, checks that the new copy starts from fresh static state (a count of its preparations, 0 and then 1), renders, unloads the layer and the module, and checks that the module is unloaded again. It also fails if the module lacks its entry points. It skips without a device, unless `SX_GPU_REQUIRE_DEVICE=1`, where a missing or refused device fails it. Where the system keeps the module loaded, it skips on Linux and fails on macOS, whose dyld unloads a bundle ([Section 6.4](#64-metal)).

`functional_gpu_no_objc`, on macOS, checks with `otool -l` that the binaries that link the component `GPU` (the module of `functional_gpu_unload`, and `functional_gpu_plugin`, a plug-in with that component alone) have no `__objc_*` section ([Section 6.4](#64-metal)), and `functional_gpu_plugin_unload` runs openfx's `plugin-unload-test` on `functional_gpu_plugin`, which fails on "unload not checked" as the other plug-ins' unload tests do.

`functional_gpu_runtime_pools`, on macOS, runs `functional_gpu_runtime` with `OBJC_DEBUG_MISSING_POOLS=YES`, with which the Objective-C runtime reports each object autoreleased on a thread that has no autorelease pool, and fails if one is reported on the thread that renders, which the program prints. The test's Metal device gives each of its methods a pool of its own, so that a report on that thread is the layer's; reports on the threads that the layer doesn't create are counted, not failed, since that debug mode alone leaks them ([Section 6.4](#64-metal)). The program also autoreleases one plain `NSObject` on that thread at startup, outside any pool, and the test requires exactly one report of it, so that a runtime whose reports it no longer recognises fails the test rather than passing it.

A backend test that cannot run, for lack of an OpenCL loader or a Metal device, skips and prints that reason, so that a CI job whose GPU tests never run is visible. The Linux jobs install PoCL, and the Windows MSYS2 job installs MSYS2's PoCL and registers it with the runner's OpenCL loader. The Linux x86-64 job and the MSYS2 job set `SX_GPU_REQUIRE_DEVICE=1`, so that the OpenCL tests always run there, and fail if PoCL gives no device that the layer accepts. On the arm64 job, the layer refuses PoCL's device, which has no correctly rounded division ([Section 6.3](#63-opencl)): the test checks that a render then fails with `kOfxStatGPURenderFailed`, and for that reason (`SX_GPU_EXPECT_REFUSAL=CL_FP_CORRECTLY_ROUNDED_DIVIDE_SQRT`: a device that doesn't open, or a refusal for another reason, fails), and skips. A check that fails before a skip fails the test instead. The CUDA backend has its own programs, `functional_gpu_runtime_cuda`, `functional_gpu_runtime_cuda_disabled` and `functional_gpu_unload_cuda`, the same sources linked with the component `GPU_CUDA` and a CUDA device (the primary context of device 0, or of `SX_CUDA_DEVICE`, and a non-blocking stream for the host's), defined with `-DSX_GPU_CUDA=ON` (which needs the component's compiler: a clang with the NVPTX target, or nvcc with `SUPPORTEXT_USE_NVCC`), on Linux, the BSDs and Windows (`functional_gpu_unload_cuda` not on Windows); the `cuda` CI job builds them with Ubuntu's clang, and the `msvc` job with cl and LLVM's clang, and both run them without a driver, where they skip. There, a stream is held by `cuStreamWaitValue32` on a word of host memory, and the checks of the OpenCL buffer pool are left out; a render without a stream must return only once its kernel has run. They ran on an NVIDIA A10G and a Tesla T4 ([Section 6.5](#65-cuda)); no CI job has an NVIDIA GPU. `functional_gpu_ptx` needs no device: it builds one program of Transform3x3 into PTX, and checks in the compilers' depfiles that every file included is SupportExt's, the build tree's or clang's own, in the commands that the one bitcode file linked in is LLVM libc's math (clang links libdevice as bitcode, which no depfile lists), and that the PTX is the same, byte for byte, when clang's default host is Windows, MSVC's or MinGW's.

**CUDA kernels on a GPU.** Every change to the CUDA kernels (`gpu/*.h`) or to the CUDA dialect is tested on a machine with an NVIDIA GPU before its push, and the kernels are tested again before each release, because CI's CUDA tests can only skip: no CI job has an NVIDIA GPU, and the `cuda` job builds the CUDA tests with clang's PTX and checks that they skip for lack of a driver. The user's driver compiles that PTX with its own assembler, whose defects depend on the kernel's shape ([Section 3.2](#32-the-macros-of-the-compatibility-headers)), so only a run on a GPU tests it. The test runs every CUDA test (`ctest -R "_cuda"`: `functional_gpu_runtime_cuda`, `functional_gpu_unload_cuda`, `functional_gpu_resample_device_cuda` and `functional_gpu_transform3x3_device_cuda`), configured with `-DSX_GPU_CUDA=ON` and clang for the PTX (`SUPPORTEXT_CUDA_CLANG`), and its pull request records the GPU, the driver's version and the CUDA version that the driver reports (`nvidia-smi`), the version of the `ptxas` that its JIT compiler uses.

Two GPUs cover the range that matters most: a Tesla T4 (compute capability 7.5, Turing), the oldest generation that CUDA 13 still supports, and an A10G (8.6, Ampere), both found in cloud machines. On each, from a clone of SupportExt with openfx next to it, with the driver and clang 18 or later installed, and no CUDA toolkit needed:

```sh
cmake -S tests/cmake -B /tmp/sx-cuda -G Ninja -DCMAKE_BUILD_TYPE=Release -DOPENFX_DIR=<openfx> \
  -DSX_GPU_CUDA=ON -DSUPPORTEXT_CUDA_CLANG=$(command -v clang++-18)
cmake --build /tmp/sx-cuda --target functional_gpu_runtime_cuda functional_gpu_unload_cuda \
  functional_gpu_unload_cuda_module functional_gpu_resample_device_cuda functional_gpu_transform3x3_device_cuda \
  functional_objects_gpu_cuda
SX_GPU_REQUIRE_DEVICE=1 ctest --test-dir /tmp/sx-cuda -R '_cuda' --output-on-failure
nvidia-smi
```

`SX_GPU_REQUIRE_DEVICE=1` makes a test that finds no device fail instead of skipping, and `SX_CUDA_DEVICE` chooses another device than the first.

## 12. What the layer provides for later steps, and what is left out

The first step builds only the basics, but the later steps' needs shape its interface. Several large-renderer mechanisms are deliberately left out.

**Provided for the Blur 5 family and the transforms.**

- **Launches over any window.** The window of every launch is a parameter, so a plug-in can run a pass over a reduced or enlarged image, as Blur 5's Quality path does (reduce, blur, enlarge). The reduction and enlargement kernels themselves belong to that step.
- **Minimum and maximum folds.** The 1D pass has them, for CImgDilate and CImgErode.
- **Float-float arithmetic.** The transforms need source coordinates accurate to a small fraction of a pixel at $x \approx 8000$, where float spacing is about $5 \cdot 10^{-4}$ pixel. The float-float helpers give them that accuracy. Two conventions are reserved for that step: coordinates relative to the window's origin, and matrices applied to offsets from a reference point computed by the host in double. The dialect keeps its ban on `double`. Where a later step needs more than float-float, a variant using `cl_khr_fp64` on OpenCL is a decision for that step.
- **Buffer reuse.** Every render allocates and frees its scratch buffers. A pool reused across the passes and renders of a frame is a later optimization, to be measured on a project with many blurs per frame.

**Left out.**

- **Fast math and fast math functions.** Production renderers often compile their GPU kernels with fast math, and map the trigonometric, exponential and logarithm functions to the hardware's approximate versions. SupportExt's NaN handling and float-float arithmetic depend on IEEE semantics, so neither is used ([R3](#1-requirements)).
- **Hardware texture sampling.** Texture units filter with an unspecified interpolation weight, often 8-bit fixed point. Filter weights are always computed in the kernel.
- **Atomics, warp-level and SIMD-group reductions, work stealing and sorting.** These are the tools of a path tracer's wavefront scheduler. Image filters need none of them, and atomic sums would break determinism ([R10](#1-requirements)).
- **Specialization at build time.** A renderer may compile a variant of its kernels per feature set, through preprocessor definitions or Metal function constants. The basic kernels take components and depths as run-time parameters instead. A later step may add variants if a measurement shows a gain.
- **Ahead-of-time device binaries, disk caches and the host's program suite.** Shipping one binary per GPU architecture, keeping compiled programs on disk, or using the host's OpenCL program suite all save start-up time, for kernels that take seconds to compile. SupportExt's kernels are small, and the in-memory cache builds them once per process.
- **OpenCL images, Metal textures, half floats, OpenCL on macOS, and OpenGL.** Buffers cover every host that renders with these APIs. Half-float images fail with `kOfxStatGPURenderFailed` in the first version, which makes Natron 2.6 and Resolve render them on the CPU.

## 13. Decisions

The design left four questions to the maintainer, who decided them as follows.

1. **The two boundary cases of float-float sums are accepted as documented limits** ([Section 8.2](#82-sums-of-many-terms)): opposite infinite taps whose weights are equal in 48 bits but not in double, and results within the sums' error bound of the float overflow threshold. Carrying weights in three floats would cost every tap for cases that symmetric kernels and data below FLT_MAX / 2 never reach. The tests report both cases separately.
2. **No disk cache for programs in the first step.** The in-memory cache builds each program once per process and device, and the drivers cache compiled programs on disk themselves, as the measurements below show. A disk cache (OpenCL program binaries, Metal binary archives, keyed by device, driver or OS version, and source hash) is added only if a ported plug-in's kernels take long enough to be noticed. Transform3x3's did, on NVIDIA's OpenCL with an empty driver cache (78 to 95 s for its one program): they were first split into programs that a render builds only when it launches their kernels ([Section 5](#5-embedding-the-kernels-with-cmake); 2 to 34 s each, [doc/gpu-filters.md](gpu-filters.md), Section 7.4), and the driver's disk cache serves the later processes; a disk cache of the layer's own stays a later step. `functional_gpu_runtime` prints the time of its first render, which builds the test program (the basic kernels and the test kernels) and its first kernels (measured 2026-12-25, in milliseconds; a warm run is a second process, which may use the driver's own cache):

   | Backend and device | Cold | Warm |
   |---|---|---|
   | Metal, Apple M5 Pro (macOS 27.3) | 111 (a source the system's shader cache hasn't seen) | 8 |
   | OpenCL, NVIDIA A10G (Linux driver, ec2) | 1,466 (`CUDA_CACHE_DISABLE=1`); 906 on the next run | 8 |
   | CUDA, NVIDIA A10G (Linux driver 580, ec2; measured 2026-12-27) | 650 to 1,040, once 3,783 on a shared host (`CUDA_CACHE_DISABLE=1`: the driver compiles clang's PTX; 11 to 15 with nvcc's machine code, measured 2026-12-26) | 15 to 17 |
   | HIP on NVIDIA, the same A10G (nvcc's machine code, a private build; measured 2026-12-26) | 11 (as CUDA's: HIP's module load is CUDA's) | the same |
   | SYCL, AdaptiveCpp 26.10.0 `generic` on the same A10G (measured 2026-12-27) | 1,053 (an empty AdaptiveCpp cache: its JIT compiles each kernel) | 6 |
   | OpenCL, PoCL 5.0 CPU device (AMD EPYC 7R32, ec2, at nice 19 on a loaded host) | 1,526 (an empty `POCL_CACHE_DIR`) | 53 |

   About a second and a half without a cache, once per process, is noticeable but rare: the drivers' own caches (the system's Metal shader cache, NVIDIA's compute cache, PoCL's kernel cache) already bring the later processes down to milliseconds. The macOS runner's time is printed by its CI job: 615 ms on its paravirtual device in the weekly run of 2026-12-26.

3. **The environment variable is `OFXS_GPU_DISABLE`**, as [Section 6.1](#61-the-interface) describes; the hosts' own preferences remain the main switch.
4. **Metal runs in the macOS CI job, on the runner's paravirtual device.** On the macos-15 arm64 runners (checked 2026-11-11), `MTLCreateSystemDefaultDevice()` returns "Apple Paravirtual device", which supports the Mac2 family but not Apple7 or Metal3, and on which MSL 3.0 and `MTLMathModeSafe` work. Its back-end compiler can fail where real GPUs don't (`newComputePipelineStateWithFunction` reporting "Compilation failed", `CompilerError` 2), and run-time compilation can take minutes on heavily inlined code. So `functional_gpu_runtime` runs in the macOS job and skips only without a device; it prints the device's name and the subnormal probe (the paravirtual device flushes subnormals: probe 0 0 0 in the weekly run of 2026-12-26); the backend logs the full error description of a failed build ([Section 6.4](#64-metal)); the test has a 15-minute ctest timeout, and the first-render time it prints, read from ctest's log of that run, shows whether compilation is slow there (the basic kernels' helpers are small; a ported plug-in whose kernels compile slowly on the runner moves its large helpers out of line); and any later use of an Apple7 or Metal3 feature checks `supportsFamily` first (the basic kernels use none). The runner image has `xcrun metal`, and `functional_gpu_dialect_metal` runs there; it compiles a trivial kernel first and skips where that fails, as on an Xcode without its Metal toolchain component (which comes from `xcodebuild -downloadComponent MetalToolchain`).

## References

<a id="ref-ofx-gpu"></a>**[OFX GPU]** Academy Software Foundation, OpenFX, `include/ofxGPURender.h`, `main` at commit 1a3e44e7e8f743ff948d15f88a3d3f51340e4e70 (2026-12-24), https://github.com/AcademySoftwareFoundation/openfx/blob/1a3e44e7e8f743ff948d15f88a3d3f51340e4e70/include/ofxGPURender.h. Line ranges:

- status codes, lines 222-243;
- CUDA, lines 602-703;
- Metal buffers and textures, lines 704-892;
- OpenCL and the program suite, lines 893-1018;
- the OpenCL render notes (fallback, in-order queue, OpenCL 1.1, retaining objects, kernels per context), lines 1040-1080.

The NatronGitHub fork, https://github.com/NatronGitHub/openfx at 0da426945cb8ff6b2adde0b7e68dfbf20553ed32, defines the same properties. ↩ [§1](#1-requirements), [§6.3](#63-opencl)

<a id="ref-ofx-image"></a>**[OFX image]** Academy Software Foundation, OpenFX, `include/ofxImageEffect.h`, same commit, `kOfxImagePropData` (lines 1540-1565) and `kOfxImagePropRowBytes` (lines 1601-1615), https://github.com/AcademySoftwareFoundation/openfx/blob/1a3e44e7e8f743ff948d15f88a3d3f51340e4e70/include/ofxImageEffect.h. ↩ [§1](#1-requirements)

<a id="ref-ofx-151"></a>**[OFX 1.5.1]** Academy Software Foundation, OpenFX release 1.5.1, tag `OFX_Release_1.5.1`, `include/ofxGPURender.h` and `include/ofxImageEffect.h`, https://github.com/AcademySoftwareFoundation/openfx/tree/OFX_Release_1.5.1/include. ↩ [§1](#1-requirements)

<a id="ref-ofx-fork"></a>**[OFX fork]** NatronGitHub, openfx, `master` at 0da426945cb8ff6b2adde0b7e68dfbf20553ed32: `Support/include/ofxsImageEffect.h` (`RenderArguments`, the "supported" setters), and `Support/Library/ofxsImageEffect.cpp` (the catch of `OFX::Exception::Suite`, lines 6065-6071), https://github.com/NatronGitHub/openfx/tree/0da426945cb8ff6b2adde0b7e68dfbf20553ed32/Support. ↩ [§6.1](#61-the-interface)

<a id="ref-opencl12"></a>**[OpenCL 1.2]** Khronos Group, *The OpenCL Specification*, version 1.2, including OpenCL C 1.2 (its §6), the build options (§5.6.4), `clSetKernelArg`, memory object release (§5.4.1), user events (§5.9, `clSetUserEventStatus`), the ulp table (§7.4, Table 7.1, the single-precision functions of the full profile) and thread safety (Appendix A.2), https://registry.khronos.org/OpenCL/specs/opencl-1.2.pdf. ↩ [§3.1](#31-the-language-subset), [§4.2](#42-image-descriptors), [§4.3](#43-scratch-and-uploaded-buffers), [§6.2](#62-run-time-loading), [§6.3](#63-opencl), [§11](#11-test-plan)

<a id="ref-opencl30"></a>**[OpenCL 3.0]** Khronos Group, *The OpenCL API Specification*, version 3.0, `clBuildProgram`, option `-cl-std`; `clGetDeviceInfo`, `CL_DEVICE_SINGLE_FP_CONFIG` and its mandated minimum per profile, https://registry.khronos.org/OpenCL/specs/3.0-unified/html/OpenCL_API.html. ↩ [§6.3](#63-opencl), [§8.1](#81-float-arithmetic-on-every-device)

<a id="ref-metal-headers"></a>**[Metal headers]** Apple, Metal framework, `MTLLibrary.h`, macOS SDK 27.3 (`MTLCompileOptions`: `fastMathEnabled`, `mathMode`, `mathFloatingPointFunctions`, `languageVersion`; `MTLMathMode`; `MTLLanguageVersion3_0`, available from macOS 13), `MTLCommandBuffer.h` (`MTLCommandBufferErrorTimeout`, `MTLCommandBufferStatus`), and the values that the backend declares itself: `MTLResource.h` (`MTLResourceStorageModeShared` and `Private`), `MTLCommandEncoder.h` (`MTLBarrierScopeBuffers`) and `MTLTypes.h` (`MTLSize`), with the framework reference at https://developer.apple.com/documentation/metal/mtlcompileoptions and the Metal Shading Language Specification at https://developer.apple.com/metal/Metal-Shading-Language-Specification.pdf. ↩ [§6.4](#64-metal)

<a id="ref-objc-runtime"></a>**[Objective-C runtime]** Apple, the headers `objc/message.h` (`objc_msgSend`: "These functions must be cast to an appropriate function pointer type before being called") and `objc/runtime.h` (`sel_registerName`, `objc_lookUpClass`) of the macOS SDK 27.3, and the Objective-C Runtime reference, https://developer.apple.com/documentation/objectivec/objective-c-runtime; the ownership rules, *Advanced Memory Management Programming Guide*, "Memory Management Policy", https://developer.apple.com/library/archive/documentation/Cocoa/Conceptual/MemoryMgmt/Articles/mmRules.html. ↩ [§6.4](#64-metal)

<a id="ref-unload-test"></a>**[Unload test]** NatronGitHub, openfx, `master` at commit d9b4d00581d5c5a7b1b3ac685f809ae414291b5c, `Support/tests/regression/PluginUnloadTest.cpp` (`objcNeverUnloadReason()`, lines 74-103, and the "unload not checked" line, 180-183), https://github.com/NatronGitHub/openfx/blob/d9b4d00581d5c5a7b1b3ac685f809ae414291b5c/Support/tests/regression/PluginUnloadTest.cpp. ↩ [§6.4](#64-metal)

<a id="ref-msl"></a>**[MSL]** Apple, *Metal Shading Language Specification*, version 4.1 (2026-06-04), Section 1.5, Section 8.2, "Rounding Mode", and Section 8.4, Table 8.1, the accuracy of the single-precision functions in precise math, https://developer.apple.com/metal/Metal-Shading-Language-Specification.pdf. ↩ [§3.1](#31-the-language-subset), [§8.1](#81-float-arithmetic-on-every-device), [§11](#11-test-plan)

<a id="ref-cuda"></a>**[CUDA]** NVIDIA, *CUDA Driver API*, https://docs.nvidia.com/cuda/cuda-driver-api/: module management (`cuModuleLoadData`), execution control (`cuLaunchKernel`), event management (`cuEventQuery`, `cuEventDestroy`), stream memory operations (`cuStreamWaitValue32`), the stream-ordered memory allocator, and interoperability between the runtime and driver APIs. ↩ [§6.2](#62-run-time-loading), [§6.5](#65-cuda)

<a id="ref-cuda-rn"></a>**[CUDA release notes]** NVIDIA, *CUDA Toolkit 12.9 Release Notes*, https://docs.nvidia.com/cuda/archive/12.9.0/cuda-toolkit-release-notes/index.html: Table 2 (minor version compatibility: 12.x from Linux driver 525.60.13, Windows 528.33), Table 3, "CUDA Toolkit and Corresponding Driver Versions" (12.9 GA: Linux >= 575.51.03, Windows >= 576.02), "CUDA Driver" (backward compatibility), §1.5.2 (Maxwell, Pascal and Volta "feature-complete"); and the CUDA 13 notes, https://docs.nvidia.com/cuda/cuda-toolkit-release-notes/index.html ("Removed support for Maxwell, Pascal, and Volta GPUs"). ↩ [§6.5](#65-cuda)

<a id="ref-cuda-compat"></a>**[CUDA compatibility]** NVIDIA, *CUDA Compatibility*, https://docs.nvidia.com/deploy/cuda-compatibility/index.html ("with some feature limitations"), and its page *Minor Version Compatibility*, https://docs.nvidia.com/deploy/cuda-compatibility/minor-version-compatibility.html ("Applications that compile device code to PTX will not work on older drivers"), read 2026-12-27. ↩ [§6.5](#65-cuda)

<a id="ref-cuda-rt"></a>**[CUDA runtime API]** NVIDIA, *CUDA Runtime API*, https://docs.nvidia.com/cuda/cuda-runtime-api/, "API synchronization behavior" (memcpy: "For transfers from pageable host memory to device memory, … might be synchronous with respect to host"). ↩ [§6.5](#65-cuda)

<a id="ref-nvcc"></a>**[nvcc]** NVIDIA, *NVIDIA CUDA Compiler Driver*, 13.5, https://docs.nvidia.com/cuda/cuda-compiler-driver-nvcc/, §4.2.7.7 to §4.2.7.11 (`--use_fast_math`, `--ftz`, `--prec-div`, `--prec-sqrt`, `--fmad`). ↩ [§6.5](#65-cuda)

<a id="ref-libdevice"></a>**[libdevice]** NVIDIA, *libdevice User's Guide*, introduction, https://docs.nvidia.com/cuda/libdevice-users-guide/introduction.html (libdevice is linked into the NVVM IR "during compilation to PTX"). ↩ [§6.5](#65-cuda)

<a id="ref-ffmpeg"></a>**[FFmpeg]** FFmpeg, `configure` at `master` (read 2026-12-27), https://github.com/FFmpeg/FFmpeg/blob/master/configure (`HWACCEL_LIBRARY_NONFREE_LIST="cuda_nvcc cuda_sdk"`, "nonfree and unredistributable", and `--enable-cuda-llvm`, "CUDA compilation using clang", which compiles with `-nocudalib -nocudainc --cuda-device-only -S`), and commit 01994c93db43e50c01349203a76c0b7111d1d2f3, "build: add support for building CUDA files with clang" ("This avoids using the CUDA SDK at all"). ↩ [§6.5](#65-cuda)

<a id="ref-ptx"></a>**[PTX ISA]** NVIDIA, *Parallel Thread Execution ISA*, version 9.5, https://docs.nvidia.com/cuda/parallel-thread-execution/index.html, read 2026-12-27: §9.7.3 (`div.rn.f32`, `sqrt.rn.f32`, `ex2.approx.f32`, `lg2.approx.f32`) and §13, the table of PTX ISA versions with their CUDA releases and driver branches ("PTX ISA 4.2 CUDA 7.0, driver r346" … "PTX ISA 7.8 CUDA 11.8, driver r520", "PTX ISA 8.0 CUDA 12.0, driver r525"). ↩ [§6.5](#65-cuda)

<a id="ref-llvm-release"></a>**[LLVM releases]** LLVM Project, `llvm/utils/release/build_llvm_release.bat` at tag llvmorg-20.1.8, https://github.com/llvm/llvm-project/blob/llvmorg-20.1.8/llvm/utils/release/build_llvm_release.bat (`-DLLVM_TARGETS_TO_BUILD="AArch64;ARM;X86;BPF;WebAssembly;RISCV;NVPTX"`; `"AArch64;ARM;X86"` at llvmorg-19.1.7, and no list, which means every target, at llvmorg-18.1.8); MSYS2's clang is built with every target, https://github.com/msys2/MINGW-packages/blob/master/mingw-w64-llvm/PKGBUILD, read 2027-01-01.

<a id="ref-llvm-libc"></a>**[LLVM libc]** The LLVM Project, LLVM libc, `libc/` of https://github.com/llvm/llvm-project at commit 030dab6fb7fee30e87fab64d9ba34ddbc280e89a (2026-12-27), Apache License v2.0 with LLVM Exceptions (https://llvm.org/LICENSE.txt): the header-only shared math (`libc/shared/math/*.h`, over `libc/src/__support/math/`), and its GPU documentation, https://libc.llvm.org/gpu/using.html. ↩ [§6.5](#65-cuda)

<a id="ref-hip"></a>**[HIP]** AMD, *HIP runtime API reference*, ROCm 7.2, https://rocm.docs.amd.com/projects/HIP/en/latest/doxygen/html/modules.html: device management (`hipDeviceGetAttribute`, `hipSetDevice`), stream management (`hipStreamGetDevice`), stream-ordered memory allocator (`hipMallocAsync`, `hipFreeAsync`), module management (`hipModuleLoadData`, `hipModuleLaunchKernel`), event management (`hipEventDestroy`, https://rocm.docs.amd.com/projects/HIP/en/latest/doxygen/html/group___event.html); the headers `hip_runtime_api.h` (the values of `ofxsGPUHIPAPI.h`) and, for the NVIDIA platform, `nvidia_detail/nvidia_hip_runtime_api.h` of https://github.com/ROCm/hipother, tag rocm-7.2.4 (MIT licence). ↩ [§6.6](#66-hip)

<a id="ref-clang"></a>**[Clang]** LLVM, *Clang command line argument reference*, https://clang.llvm.org/docs/ClangCommandLineReference.html: `-fgpu-flush-denormals-to-zero`, `-fhip-fp32-correctly-rounded-divide-sqrt`, `-fgpu-approx-transcendentals`, `-ffp-contract` ("Default is 'fast' for CUDA ..., 'fast-honor-pragmas' for HIP, and 'on' otherwise"); and its option definitions, `clang/include/clang/Options/Options.td` of https://github.com/llvm/llvm-project at `main` (read 2026-12-27): `-nocudalib`, an alias of `--no-offloadlib`, "Do not link device library for CUDA/HIP/SYCL device compilation", `-nocudainc`, an alias of `--no-offload-inc`, "Do not add include paths for CUDA/HIP and include the default CUDA/HIP wrapper headers", and the `-cc1` option `-mlink-builtin-bitcode`; the wrapper headers that `-nocudainc` leaves out map the math functions to libdevice (`clang/lib/Headers/__clang_cuda_math.h`). ↩ [§6.5](#65-cuda), [§6.6](#66-hip), [§6.7](#67-sycl)

<a id="ref-muller"></a>**[Muller et al. 2018]** J.-M. Muller, N. Brunie, F. de Dinechin, C.-P. Jeannerod, M. Joldes, V. Lefèvre, G. Melquiond, N. Revol and S. Torres, *Handbook of Floating-Point Arithmetic*, 2nd ed., Birkhäuser, 2018, §4.3 (the 2Sum algorithm) and §4.4 (computing products exactly with an FMA), https://doi.org/10.1007/978-3-319-76526-6. ↩ [§3.3](#33-dialect-helpers)

<a id="ref-joldes"></a>**[Joldes, Muller and Popescu 2017]** M. Joldes, J.-M. Muller and V. Popescu, "Tight and rigorous error bounds for basic building blocks of double-word arithmetic", *ACM Transactions on Mathematical Software* 44(2), 2017, pp. 1-27, https://doi.org/10.1145/3121432, open-access copy https://hal.science/hal-01351529: the accurate double-word addition (Algorithm 6) and its error bound (Theorem 3.1). ↩ [§3.3](#33-dialect-helpers)

<a id="ref-muller-rideau"></a>**[Muller and Rideau 2022]** J.-M. Muller and L. Rideau, "Formalization of double-word arithmetic, and comments on 'Tight and rigorous error bounds for basic building blocks of double-word arithmetic'", *ACM Transactions on Mathematical Software* 48(1), February 2022, article 9, pp. 9:1-9:24, https://doi.org/10.1145/3484514, open-access copy https://hal.science/hal-02972245 (pages as in the journal, 9:N): a Coq proof of the bound $3u^2 + 13u^3$ of the accurate addition (their Algorithm 4), and an example whose error approaches $3u^2$ (Property 2.2, p. 9:5). ↩ [§3.3](#33-dialect-helpers)

<a id="ref-gcc"></a>**[GCC manual]** GNU Project, *Using the GNU Compiler Collection*, Optimize Options, `-ffp-contract`, https://gcc.gnu.org/onlinedocs/gcc/Optimize-Options.html. ↩ [§10](#10-the-c-reference-build)

<a id="ref-supportext"></a>**[SupportExt]** NatronGitHub, openfx-supportext, `master` at commit 4cfc5a9f81761f2d0f40c352138bcd33130a6e7e (2026-12-24), https://github.com/NatronGitHub/openfx-supportext/tree/4cfc5a9f81761f2d0f40c352138bcd33130a6e7e: `ofxsMaskMix.h`, `ofxsCopier.h`, `ofxsNonFinite.h`, `ofxsFilter.h`, `ofxsPixelProcessor.h`, `ofxsThreadSuite.cpp`, `cmake/SupportExt.cmake` and `CMakeLists.txt`. Line ranges in the text are at this commit. ↩ [§2](#2-architecture), [§4.2](#42-image-descriptors), [§8](#8-precision-nan-and-determinism), [§9](#9-the-basic-kernels)

<a id="ref-sycl"></a>**[SYCL]** Khronos Group, *SYCL 2020 Specification*, §3.11.1 "Linearization", §4.8.4 "Unified shared memory pointer queries", §4.13 "Error handling", §4.15.3 "Atomic references", §4.17.4 "Math functions" and §5.4 "Language restrictions for device functions", https://registry.khronos.org/SYCL/specs/sycl-2020/html/sycl-2020.html; its source, https://github.com/KhronosGroup/SYCL-Docs (`adoc/chapters/architecture.adoc` and `device_compiler.adoc`, branch `main`, read 2026-12-26). ↩ [§3.1](#31-the-language-subset), [§3.2](#32-the-macros-of-the-compatibility-headers), [§6.7](#67-sycl)

<a id="ref-rocm"></a>**[ROCm]** AMD, *HIP C++ language extensions*, "Built-in constants" (`warpSize`) and "Warp cross-lane functions" (64-bit masks), https://rocm.docs.amd.com/projects/HIP/en/latest/how-to/hip_cpp_language_extensions.html, read 2026-12-26. ↩ [§3.5](#35-local-memory-barriers-and-sub-groups)

<a id="ref-acpp"></a>**[AdaptiveCpp]** AdaptiveCpp contributors, *AdaptiveCpp*, release v26.10.0, BSD-2-Clause licence, https://github.com/AdaptiveCpp/AdaptiveCpp: its CMake integration (`cmake/adaptivecpp-config.cmake.in`, `add_sycl_to_target`), its generic single-pass compiler (`doc/compilation.md`), its kernel launchers (`include/hipSYCL/runtime/kernel_launcher.hpp`) and its kernel cache directory (`src/common/filesystem.cpp`). ↩ [§6.7](#67-sycl)

<a id="ref-intel-sg"></a>**[Intel sub-groups]** Intel, *oneAPI GPU Optimization Guide* 2024.2, "Sub-Groups and SIMD Vectorization", https://www.intel.com/content/www/us/en/docs/oneapi/optimization-guide-gpu/2024-2/sub-groups-and-simd-vectorization.html, read 2026-12-26. ↩ [§3.5](#35-local-memory-barriers-and-sub-groups)

<a id="ref-metal-command-buffers"></a>**[Metal command buffers]** Apple, Metal framework, `MTLCommandQueue.h`, macOS SDK 27.3, `commandBuffer`: "Returns a new autoreleased command buffer used to encode work into this queue that maintains strong references to resources used within the command buffer."; the method's page, https://developer.apple.com/documentation/metal/mtlcommandqueue/makecommandbuffer(). ↩ [§6.4](#64-metal)

<a id="ref-metal-fst"></a>**[Metal feature set tables]** Apple, *Metal Feature Set Tables*, 2026-10-23, "GPU implementation limits by family", https://developer.apple.com/metal/Metal-Feature-Set-Tables.pdf. ↩ [§6.4](#64-metal)

<a id="ref-measurements"></a>**[Measurements]** Black-box tests of Metal on an Apple M5 Pro, macOS 27.3, Xcode SDK 27.3, run for this document, 2026-12-24:

- the typing of unsuffixed literals;
- `fma` against a correctly rounded fma on 1,048,576 triples;
- nil buffer binding, with and without Metal API validation;
- `isnan(0/0)` under the default, safe and fast math modes with MSL 3.0;
- the subnormal flushing of [Section 8.4](#84-division-subnormals-and-devices-that-flush);
- contraction of `a * b + c` across two statements, in safe and relaxed modes;
- on 2026-12-27, `dlclose` of a binary with Objective-C metadata, built as a dynamic library (`-shared`) and as a bundle (`-bundle`, as plug-ins are), with and without a class of its own, then `dlopen` with `RTLD_NOLOAD` and dyld's image list: the dynamic library stayed loaded, the bundles were unloaded; so was the test module of the former Objective-C++ backend (a bundle), there, and on the macOS 15 runners by `functional_gpu_unload`'s `RTLD_NOLOAD` check alone (https://github.com/NatronGitHub/openfx-supportext/actions/runs/52102954253, its macOS 15 job); macOS 14 was not measured;
- on 2026-12-27, the same machine, `OBJC_DEBUG_MISSING_POOLS=YES` on `functional_gpu_runtime`, which renders on its main thread with no autorelease pool: with the former Objective-C++ backend, the runtime reported 779 objects autoreleased with no pool on it (646 of them compute contexts, the others strings, arrays, data and errors), with the C++ backend none (`functional_gpu_runtime_pools`);
- on 2026-12-27, the same machine, `OBJC_DEBUG_MISSING_POOLS=YES` on `functional_gpu_runtime`, 20 runs: 41 or 42 objects autoreleased with no pool per run on threads other than the render thread, all of them objects of the device's class; 1 per run (20 runs) with a variant of the backend that keeps a render's buffers until a poll finds its command buffer done;
- on 2026-12-27, the same machine, a host program that loads `functional_gpu_unload`'s module and renders on a thread with no pool, reading `CFGetRetainCount` of the device, the device's `currentAllocatedSize` and the process's footprint at quiet points (the queue drained, then a pause): without `OBJC_DEBUG_MISSING_POOLS`, over 5000 renders that waited for the queue every 64 renders, the device's retain count stayed between 462 and 494 and the footprint at 89.2 MB, and over 20000 renders that never waited between readings, between 490 and 517 and at 91.2 to 91.3 MB, with no trend; with it, over 1000 renders of one upload and one scratch buffer each, the retain count climbed from 40 to 2422, about 2.4 per render, and the runtime reported 2367 objects autoreleased with no pool off the render thread: 1105 and 899 on two threads that neither the program nor the layer creates, about one per buffer, and 363 on the program's main thread, which only waited for the render thread; with the variant above, 1 on those other threads and 236 on the main thread. After one 3840x2160 float render (an upload and a scratch buffer of 132.7 MB each), the device held 0.5 MB once idle; with the variant above, 265.9 MB, and the footprint was 489 MB instead of 219 MB, until the next render.

↩ [§3.1](#31-the-language-subset), [§3.4](#34-math-functions), [§6.4](#64-metal), [§8.4](#84-division-subnormals-and-devices-that-flush)

<a id="ref-cycles"></a>**[Cycles, provenance]** Blender Foundation, Blender, `intern/cycles`, commit d812e0543394c5b4ad2141769d70d7bdfa3e1eb0 (2026-12-22), https://projects.blender.org/blender/blender/src/commit/d812e0543394c5b4ad2141769d70d7bdfa3e1eb0/intern/cycles, Apache-2.0. The general mechanisms of Sections 2 to 6 and 12 were learnt from the files that the maintainers' [provenance record](maintainers/gpu-layer-provenance.md) lists (implementers don't open that file): one kernel dialect over per-device compatibility headers, per-device parameter access, a thin device and queue layer, per-backend kernel builds, and a C++ build of the kernels. This document's requirements use no code, comment or identifier of them, and implementers do not read them. The choices of MSL 3.0 and of a binary-archive key were made independently, from the macOS 14 minimum and from what a cache must distinguish.

↩ [§2](#2-architecture), [§6](#6-the-device-layer), [§12](#12-what-the-layer-provides-for-later-steps-and-what-is-left-out)
