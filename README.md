openfx-supportext
=================

[![CI](https://github.com/NatronGitHub/openfx-supportext/actions/workflows/ci.yml/badge.svg?branch=master)](https://github.com/NatronGitHub/openfx-supportext/actions/workflows/ci.yml?query=branch%3Amaster)

Extensions for the OpenFX Support library

Building with CMake
-------------------

SupportExt is compiled into each plug-in target, with the plug-in's own
compile definitions: `OFX_EXTENSIONS_*`, `OFX_SUPPORTS_OPENGLRENDER` and the
DrawSuite support change class layouts, so SupportExt must not be built
separately with other values. Linking `openfx::Support` (openfx's CMake) sets
them, as well as the openfx include directories:

```cmake
add_subdirectory(openfx)                     # or find_package(openfx), before the call
include(SupportExt/cmake/SupportExt.cmake)   # or add_subdirectory(SupportExt)
add_library(MyPlugin MODULE ${MY_SOURCES})
supportext_add_sources(MyPlugin COMPONENTS THREADS TRANSFORM3X3 TRANSFORM_INTERACT)
```

`supportext_add_sources(<target> [ALL] [OPENGL] [OSMESA] [EGL] [OBJECTS <object library>]... [COMPONENTS <name>...])`
adds the selected sources, their dependencies and SupportExt's include
directories to `<target>`, and links the libraries they need. A project with
several plug-in targets can compile a slow component such as TRANSFORM3X3 once
for all of them, with `supportext_object_library(<name> LIKE <plug-in target>
COMPONENTS <name>...)`, and give `OBJECTS <name>` to each target, also to the
targets that add TRANSFORM3X3_GPU, Transform3x3's GPU render, of their own. The header of
[cmake/SupportExt.cmake](cmake/SupportExt.cmake) documents every component and
option, what is linked, and the rules for calls from another directory than
the target's. [cmake/SupportExtDownload.cmake](cmake/SupportExtDownload.cmake)'s
`supportext_download()` fetches a file of known SHA-256 from several URLs,
with retries, for a consumer's configure-time downloads.

The SupportExt sources are compiled with `<target>`'s compile options. With
openfx's `OFX_X86_64_V2` option on (off by default), an x86-64 plug-in of
`add_ofx_plugin()` is built for x86-64-v2 (`-march=x86-64-v2`, or
`/arch:SSE4.2` with MSVC), its SupportExt sources included; another target,
such as a static library linked into plug-ins, gets the flag with openfx's
`ofx_target_optflag(<target>)`. SupportExt has no option of its own.

Parity tools
------------

[parity/](parity/README.md) has small, Natron-independent tools for parity
tests against a reference host: the writer of reference-host scripts from OFX
nodes (`nk.py`), the reference side of a node-by-node comparison
(`refhost_diff.py`), cutting large images into tiles, an OCIO copy the
reference host accepts, SeNoise's histogram, grain statistics
(`grainstats.py`), and the numpy twin of the grain fit (`grainfit.py`). The plug-in
repositories call them through their SupportExt submodule
(`SupportExt/parity/`). They are not part of any CMake component.

Components
----------

Each header documents its own API at its top. The CMake component that
compiles a header's sources is in parentheses; a header without one is header
only. [cmake/SupportExt.cmake](cmake/SupportExt.cmake) lists the components,
their sources and what they link.

- Images and processing: [ofxsPixelProcessor.h](ofxsPixelProcessor.h),
  [ofxsCopier.h](ofxsCopier.h), [ofxsCoords.h](ofxsCoords.h) (pixel and
  canonical coordinates), [ofxsMatrix2D.h](ofxsMatrix2D.h),
  [ofxsMacros.h](ofxsMacros.h), [ofxsNonFinite.h](ofxsNonFinite.h)
  (comparison-only clamps of non-finite values), the plug-in side thread
  suite [ofxsThreadSuite.h](ofxsThreadSuite.h) (`THREADS`, and `OPENMP`,
  which keeps the OpenMP runtime loaded after the plug-in is unloaded),
  [ofxsPinLibrary.h](ofxsPinLibrary.h) (`PIN_LIBRARY`, which keeps any shared
  library loaded after the plug-in is unloaded), and
  [ofxsForRows.h](ofxsForRows.h) (a loop over rows on the host's threads).
- Masking, mixing and merging: [ofxsMaskMix.h](ofxsMaskMix.h),
  [ofxsMerging.h](ofxsMerging.h) (the Merge operators),
  [ofxsImageBlenderMasked.h](ofxsImageBlenderMasked.h) and
  [ofxsRGBAProcessing.h](ofxsRGBAProcessing.h) (the R, G, B and A selection of
  the colour plug-ins).
- Planes, views and inputs: [ofxsMultiPlane.h](ofxsMultiPlane.h) and
  [ofxsMaskFromInput.h](ofxsMaskFromInput.h) with
  [ofxsInjectProcessor.h](ofxsInjectProcessor.h) (`MULTIPLANE`),
  [ofxsMultiView.h](ofxsMultiView.h).
- Filtering and transforms: [ofxsFilter.h](ofxsFilter.h) (header only), and
  [ofxsTransform3x3.h](ofxsTransform3x3.h) with
  [ofxsTransform3x3Processor.h](ofxsTransform3x3Processor.h)
  (`TRANSFORM3X3`). [doc/filtering.md](doc/filtering.md) describes the
  filters, the render paths of Transform3x3, the six Downscale Filtering
  options (Exact, Rows, Rows (compat), Feline, Supersampling and None: their
  definitions, and how to choose one), the measurements of Feline and Rows,
  the reference-host behaviour that Rows (compat) reproduces, and the RoI
  rules.
- Generators: [ofxsGenerator.h](ofxsGenerator.h) (`GENERATOR`),
  [ofxsRamp.h](ofxsRamp.h) (`RAMP`), [ofxsCurves.h](ofxsCurves.h) (the ramp
  and soft-edge curves), [ofxsNoise.h](ofxsNoise.h) (lattice gradient noise,
  its fractal sums and the rotated noise plane), and
  [ofxsSectorStar.h](ofxsSectorStar.h) (the exactly box-filtered sector star,
  no OFX dependency; its Python twin is `tools/sectorstar.py`, and
  [doc/sector-star.md](doc/sector-star.md) explains the method).
- Grain fitting: [ofxsGrainFit.h](ofxsGrainFit.h) (`GRAINFIT`, no OFX
  dependency) measures a grain sample and fits a lattice-noise grain
  generator to it; its numpy twin is `parity/grainfit.py`, and
  [doc/film-grain.md](doc/film-grain.md) explains the method. Its OFX side,
  [ofxsGrainAnalyze.h](ofxsGrainAnalyze.h) (header only, in the same
  component), is what a grain generator's "Analyze Sample" button calls:
  `analyzeSample()` fetches a rectangle of a clip over a frame range, at any
  render scale and pixel aspect ratio, in 8-bit, 16-bit or float, with its
  clean source if there is one, one frame at a time (in one read, so that a
  long sample needs the memory of a few frames), and returns the fit, the
  statistics and the pixel counts; `checkSampleRequest()` makes its checks
  that fetch no image, for a plug-in to fail early, before building its
  model. The plug-in side,
  shared so that every grain generator's button behaves the same:
  `describeFit()` and `describeCoarseFit()` give the messages for the user
  after a fit, `setAnalyzedValue()` writes a fitted value (a key where the
  param is animated), and `setSampleDefaults()` sets the rectangle and the
  frame range of a Sample input that the user connects. The fit uses the
  header-only FFT [pocketfft](https://github.com/mreineck/pocketfft)
  (BSD-3-Clause), which `supportext_pocketfft()` downloads at configure time:
  a binary that includes it ships its licence notice, which CMake writes to
  `<build>/pocketfft/LICENSE_pocketfft.txt`.
- Time: [ofxsTime.h](ofxsTime.h), the Shutter params of motion blur
  (`SHUTTER`) and the time domain of an effect from its connected inputs.
- Params and files: [ofxsParamHelpers.h](ofxsParamHelpers.h),
  [ofxsFormatResolution.h](ofxsFormatResolution.h),
  [ofxsFileOpen.h](ofxsFileOpen.h) (`FILEOPEN`), [ofxsLut.h](ofxsLut.h)
  (colour-space and bit-depth conversions, `LUT`),
  [ofxsAnalysisScope.h](ofxsAnalysisScope.h) (the scope of an analysis), and
  [ofxsClipPreferences.h](ofxsClipPreferences.h) (an Output that follows one
  input while analysis inputs keep their own depth).
- Overlays and interacts: [ofxsOverlayDraw.h](ofxsOverlayDraw.h) (OpenGL or
  the OFX 1.5 DrawSuite, `OVERLAY`), [ofxsOGLTextRenderer.h](ofxsOGLTextRenderer.h)
  (`TEXT`), [ofxsPositionInteract.h](ofxsPositionInteract.h)
  (`POSITION_INTERACT`), [ofxsTransformInteract.h](ofxsTransformInteract.h)
  (`TRANSFORM_INTERACT`), [ofxsRectangleInteract.h](ofxsRectangleInteract.h)
  (`RECTANGLE_INTERACT`) and [ofxsTracking.h](ofxsTracking.h) (`TRACKING`).
- OpenGL: the loader [ofxsOGLUtilities.h](ofxsOGLUtilities.h) with glad
  (the `OPENGL` and `EGL` options), [ofxsOGLDebug.h](ofxsOGLDebug.h), and the
  function tables of [ofxsOGLFunctions.h](ofxsOGLFunctions.h)
  (`OGL_FUNCTIONS`, and the `OSMESA` option; see
  [ofxsOGLFunctions-README.md](ofxsOGLFunctions-README.md)).
  [ofxsOGLRender.h](ofxsOGLRender.h) (`OGL_RENDER`, not in `ALL`) renders in an
  OpenGL 2.1 or a core-profile context, whichever the plug-in asks for: the
  host's, or on macOS, where the host's has OpenGL 2.1, a core-profile one that
  shares images with it in GPU memory. On Linux, the loader needs `EGL/egl.h`
  at build time: `libegl-dev` on Ubuntu, `libglvnd-devel` on Rocky Linux 9,
  which `mesa-libGL-devel` brings in.
- GPU: [ofxsGPU.h](ofxsGPU.h) (`GPU`), OpenCL and Metal renders on the
  host's queue, with OpenCL loaded at run time and no GPU SDK at build time;
  `supportext_gpu_kernels()` embeds the kernel sources of
  [gpu/](gpu/) into the plug-in, compressed (CMake 3.19 or later), and
  `GPU_REFERENCE` builds the same kernels as C++ for tests. The Metal backend is C++ too: no `OBJCXX` is needed. The
  optional CUDA backend (`GPU_CUDA`) compiles its kernels with clang into
  PTX, with no file of NVIDIA's, and takes their float math from LLVM libc,
  of which [third_party/llvm-libc](third_party/llvm-libc) holds a subset
  (Apache License v2.0 with LLVM Exceptions, its `LICENSE.TXT`). The
  embedded kernels are decompressed by puff, from zlib, in
  [third_party/puff](third_party/puff) (zlib licence, in its `puff.h`). See
  [doc/gpu-layer.md](doc/gpu-layer.md).

Contributing
------------

See [CONTRIBUTING.md](CONTRIBUTING.md).

License
-------

<!-- BEGIN LICENSE BLOCK -->
Copyright (C) 2013-2018 INRIA

openfx-supportext is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

openfx-supportext is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with openfx-supportext.  If not, see <http://www.gnu.org/licenses/gpl-2.0.html>
<!-- END LICENSE BLOCK -->
