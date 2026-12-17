Contributing to openfx-supportext
=================================

The project rules (pull requests, reviews, issues, tests, CI) are in the
[Natron Maintainer Guide](https://natron.readthedocs.io/en/rb-2.6/maintainers/guidelines.html);
this file holds what is specific to SupportExt. The exceptions for this
repository are in the guide's
[Differences between the repositories](https://natron.readthedocs.io/en/rb-2.6/maintainers/guidelines.html#differences-between-the-repositories).

What this repository is
-----------------------

Header-mostly helpers on the OpenFX C++ Support library, mostly in
`namespace OFX`. openfx-misc, openfx-io, openfx-arena and openfx-gmic use it
as their `SupportExt` submodule and compile the sources they need into each
plug-in, through `cmake/SupportExt.cmake` (see [README.md](README.md)). Several
plug-ins depend on the exact rendered output, so a change here can alter
existing projects in all four repositories.

- **Transform3x3** (`ofxsTransform3x3*`): the base class of the 2D-matrix
  plug-ins (Transform, CornerPin, Reformat, Card3D, DirBlur…). Subclasses
  implement `getInverseTransformCanonical()`; the base handles the RoD and RoI,
  isIdentity, motion blur (`ofxsTime.h`, `ofxsShutter.cpp`), directional blur and masking.
  Filters are in `ofxsFilter.h`, matrices in `ofxsMatrix2D.h`.
- **Overlays**: `ofxsOverlayDraw.h` (one drawing routine for OpenGL V1 and
  DrawSuite V2 overlays, read its header comment; also the interact cursors
  and the HiDPI param), `ofxsTransformInteract`,
  `ofxsRectangleInteract`, `ofxsPositionInteract.h`, `ofxsTracking`,
  `ofxsRamp`. Pen and overlay coordinates are canonical.
- **Pixel processing**: `ofxsPixelProcessor.h`, `ofxsMaskMix.h`,
  `ofxsMerging.h`, `ofxsCopier.h`, `ofxsImageBlenderMasked.h`,
  `ofxsLut.{h,cpp}` (colour LUTs, luminance), `ofxsNonFinite.h`,
  `ofxsRGBAProcessing.h`, `ofxsCurves.h`, `ofxsNoise.h` (gradient noise, fBm,
  turbulence, and the rotated plane that an image samples the noise on),
  `ofxsGrainFit` (grain parameter fitting, no OFX dependency; its numpy twin
  `parity/grainfit.py` changes with it).
- **Plug-in scaffolding**: `ofxsGenerator`, `ofxsMultiPlane`,
  `ofxsMaskFromInput` and `ofxsInjectProcessor.h` (the Mask From Input menu
  and Inject), `ofxsMultiView.h`, `ofxsCoords.h`, `ofxsFormatResolution.h`,
  `ofxsAnalysisScope.h`, `ofxsFileOpen`, `ofxsMacros.h`, `ofxsParamHelpers.h`
  (a Choice value as an enum, range-checked, and the render that fails on a
  value that is not an option; normalised defaults on hosts that ignore them),
  `ofxsTime.h` (the shutter of motion blur, and the time domain of an effect
  whose image inputs are all optional).
- **OpenGL**: `glad/` is generated; `ofxsOGLFunctions*` (see
  [ofxsOGLFunctions-README.md](ofxsOGLFunctions-README.md)),
  `ofxsOGLTextRenderer`, `ofxsOGLUtilities`.
- **Threads**: `ofxsThreadSuite` (a fallback multithread suite with C++11
  threads, and the OpenMP runtime pin of `ofxsOpenMP.cpp`).

Requirements
------------

- C++17 minimum; the consumers build SupportExt as C++17 to C++23 (the
  "C++ standard" row of the guide's
  [Differences between the repositories](https://natron.readthedocs.io/en/rb-2.6/maintainers/guidelines.html#differences-between-the-repositories)).
- The [NatronGitHub fork of openfx](https://github.com/NatronGitHub/openfx)
  (the Natron extensions), at its `master` as CI uses (a5d55f0a or later, whose
  Support library has `OFX::MultiThread::ThreadScope`, which ofxsOverlayDraw.h
  needs, sets the spec param defaults, which ofxsGenerator, ofxsRamp,
  ofxsTransform3x3 and ofxsTransformInteract need, has the view chooser and
  view pair params, which ofxsMultiView.h needs, and has
  `ParamSetDescriptor::defineChoiceParamByID()`, which the shared choice params
  need (Filter, Downscale Filtering, Shutter Offset, By, Ramp Type, Skew Order,
  Extent, Output Components and Output Bit Depth; checked in
  ofxsParamHelpers.h); each is a compile error with a message naming the
  commit, without its feature).
- OFX 1.4 hosts must keep working (the guide's
  [OpenFX specification and ABI](https://natron.readthedocs.io/en/rb-2.6/maintainers/guidelines.html#openfx-specification-and-abi)):
  here, the overlays keep an OpenGL V1 path.
- [pocketfft](https://github.com/mreineck/pocketfft)'s header-only C++ FFT,
  `pocketfft_hdronly.h` (BSD-3-Clause: binaries that include it ship its
  notice), is the one copy that `GRAINFIT` and the other openfx* repositories
  use, through `cmake/SupportExt.cmake`'s function
  `supportext_pocketfft(<target> [MULTITHREADING | NO_MULTITHREADING])`. It
  is not vendored. The function:
  - downloads the header at configure time, at the commit and SHA-256 of the
    `SUPPORTEXT_POCKETFFT_COMMIT` and `SUPPORTEXT_POCKETFFT_SHA256` lines of
    `cmake/pocketfft.cmake` (network needed;
    `-DSUPPORTEXT_POCKETFFT=<path>` takes a copy of that header instead, for
    offline builds), checks its SHA-256, applies the patches of
    `cmake/pocketfft-patches/` and writes it to
    `<build>/pocketfft/include/pocketfft_hdronly.h`;
  - gives `<target>` that directory as a SYSTEM include directory (also in
    the global property `SUPPORTEXT_POCKETFFT_INCLUDE_DIR`), so that
    `#include "pocketfft_hdronly.h"` finds it;
  - by default, or with `NO_MULTITHREADING`, defines
    `POCKETFFT_NO_MULTITHREADING` on `<target>`: no thread pool, so that a
    plug-in unloads cleanly (on Windows, `FreeLibrary` would join the pool's
    threads under the loader lock and hang the unload). `GRAINFIT` uses it.
    With `MULTITHREADING`, it links `Threads::Threads` instead, for the pool
    that pocketfft's `nthreads` arguments use: openfx-gmic's G'MIC uses it.
    A target gets one of the two: asking for the other one is an error;
  - writes the licence notice to `<build>/pocketfft/LICENSE_pocketfft.txt`
    (also in the global property `SUPPORTEXT_POCKETFFT_LICENCE`), for the
    consumers' bundles, and keeps the checked, unpatched header as
    `<build>/pocketfft/original/pocketfft_hdronly.h`, so that a patch change
    needs no new download (tests/cmake's `functional_pocketfft_modes` uses
    it as its `SUPPORTEXT_POCKETFFT`).

  To upgrade pocketfft or add a patch, see
  [cmake/pocketfft-patches/README.md](cmake/pocketfft-patches/README.md).
  Nothing is downloaded unless a target calls the function or uses
  `GRAINFIT`; `cmake -DPOCKETFFT_DIR=<dir> -P cmake/pocketfft.cmake` fetches
  it for builds without CMake.

Checking a change
-----------------

The top-level `CMakeLists.txt`, configured on its own, compile-checks every
source, and every public header on its own, with every OFX extension enabled
(with OpenGL and the OSMesa function table, without linking OSMesa), in
C++17 with `-Wall -Wextra` as errors (GCC and clang) by default; CI runs it
in C++17 on each pull request, and in C++20 and C++23 too in the weekly
`extended.yml` run. `tests/cmake` is a consumer project of the CMake helper
(see its `CMakeLists.txt`): the `functional_*` tests build modules that check
the helper's contracts (calls from another directory, sibling includes, a
STATIC library linked into a module, modules linked without undefined
symbols), and test programs that run SupportExt code on a fake host (the
filters, Transform3x3's render paths and RoI, the overlays, MultiPlane,
MultiView, the generators); the `regression_*` tests configure separate
projects for layouts that broke a past version of the helper. With an openfx
checkout `$O` of the NatronGitHub fork, CMake 3.20 or later (for the ctest
commands) and Ninja:

```sh
git clone https://github.com/NatronGitHub/openfx.git /tmp/openfx && O=/tmp/openfx
cmake -S . -B /tmp/sx-check -G Ninja -DOPENFX_DIR=$O && cmake --build /tmp/sx-check -j4
cmake -S tests/cmake -B /tmp/sx-tests -G Ninja -DOPENFX_DIR=$O
CMAKE_BUILD_PARALLEL_LEVEL=4 ctest --test-dir /tmp/sx-tests -R functional_ --output-on-failure
ctest --test-dir /tmp/sx-tests -R regression_ --output-on-failure  # oldpolicy: with CMake 4, only with -DSX_CMAKE3=<a CMake 3.x>
```

`tests/cmake` compiles its functional test targets with openfx's
`ofx_target_optflag()`, as the plug-ins are: `-DOFX_X86_64_V2=ON` builds them
for x86-64-v2, as the Windows CI jobs do (it does nothing on other
architectures). The option needs openfx 5a88d911 or later; an older openfx
ignores it, and CMake only warns that the variable is unused.

- A changed header must compile on its own, with every extension enabled.
  The compile check does this for every header; a quicker check of one
  header:

  ```sh
  c++ -std=c++17 -fsyntax-only -x c++ -DOFX_EXTENSIONS_VEGAS -DOFX_EXTENSIONS_NUKE \
    -DOFX_EXTENSIONS_NATRON -DOFX_EXTENSIONS_TUTTLE -DOFX_SUPPORTS_OPENGLRENDER \
    -I. -I$O/include -I$O/Support/include -I$O/Support/Plugins/include ofxsFoo.h
  ```
- Search the consumers (openfx-misc, openfx-io, openfx-arena and openfx-gmic,
  at a fresh `origin/master`) for every symbol you change.
- CI (`ci.yml`) runs Linux, MSVC, an arm64 Linux job (GCC 14, the CMake
  helper tests only, informative) and the unit tests of `parity/` and `tools/`
  on ready pull requests, then macOS once Linux and MSVC pass; drafts run
  none, and neither do pull requests that change only `doc/`, Markdown files,
  `LICENSE`, the `.gitignore` files, the license header template or
  `tests/cmake/tools/` (tests-only ones do run it). A pull request labelled
  `ci:skip` runs only MSVC. Maintainers can also start it on demand
  (`gh workflow run ci.yml --ref <branch>`), which runs every job but macOS.
  MSVC compile-checks and runs the functional and regression tests; Linux and
  macOS also build openfx-misc with the branch and render its plug-ins.
  `extended.yml` runs weekly: the Linux and macOS builds, Windows with MSYS2
  UCRT64, and compile checks in C++20 and C++23. To check rendered output and
  OFX 1.4 hosts locally, from an openfx-misc clone with its submodules:

  ```sh
  .github/tools/smoketest.sh --supportext <this checkout> --build <build dir> <install dir>
  .github/tools/smoketest.sh --ofx14 <install dir>
  ```

  CI also renders a few of them with their choice params as StrChoice params,
  with the hostDemo that the smoke test installed (its `--strchoice` option),
  from this checkout:

  ```sh
  HOSTDEMO=<install dir>/bin/hostDemo .github/tools/strchoice-renders.sh <install dir>
  ```
- `tools/` has the maintainer tools that the plug-in repositories run from
  their SupportExt submodule (such as `tools/released_versions.py`, which
  lists the plug-in majors of a release); `.github/tools/` has the scripts of
  SupportExt's own CI. The tools use the Python standard library only, take
  everything repository-specific from the caller's configuration, and have
  their unit tests next to them (`python3 -I tools/test_<tool>.py`), which
  `ci.yml` runs.
- `parity/` has the Natron-independent tools of the parity tests against a
  reference host ([parity/README.md](parity/README.md)). Their unit tests run
  without the reference host, and `ci.yml` runs them:
  `python3 -I parity/test_nk.py` and `python3 -I parity/test_refhost_diff.py`
  (the latter needs numpy for one of its tests). `parity/test_grainfit.py`
  also checks that `grainfit.py` gives the C++ results when `GRAINFIT_CPP`
  names the `functional_grain_fit` test program, as ctest's
  `functional_grain_fit_twin` does.
- Check the OpenFX specification before writing or reviewing code that uses
  the OFX API: the `include/` headers and `Documentation/sources/Reference/`
  of [AcademySoftwareFoundation/openfx](https://github.com/AcademySoftwareFoundation/openfx),
  published at https://openfx.readthedocs.io (see the guide's
  [OpenFX specification and ABI](https://natron.readthedocs.io/en/rb-2.6/maintainers/guidelines.html#openfx-specification-and-abi)).

Changing rendered output
------------------------

The rule is the guide's "Saved projects" row of
[Differences between the repositories](https://natron.readthedocs.io/en/rb-2.6/maintainers/guidelines.html#differences-between-the-repositories);
the maintainer decides borderline cases. Before "fixing" output that looks
odd, ask whether it is intended: for example, DirBlur's reversed fading with
a negative Amount is intended.

The changelog lines are in each pull request's description (the guide's
"CHANGELOG" row of
[Differences between the repositories](https://natron.readthedocs.io/en/rb-2.6/maintainers/guidelines.html#differences-between-the-repositories)).
