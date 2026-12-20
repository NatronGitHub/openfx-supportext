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

`supportext_add_sources(<target> [ALL] [OPENGL] [OSMESA] [EGL] [COMPONENTS <name>...])`
adds the selected sources, their dependencies and SupportExt's include
directories to `<target>`, and links the libraries they need. The header of
[cmake/SupportExt.cmake](cmake/SupportExt.cmake) documents every component and
option, what is linked, and the rules for calls from another directory than
the target's.

The SupportExt sources are compiled with `<target>`'s compile options. With
openfx's `OFX_X86_64_V2` option on (off by default), an x86-64 plug-in of
`add_ofx_plugin()` is built for x86-64-v2 (`-march=x86-64-v2`, or
`/arch:SSE4.2` with MSVC), its SupportExt sources included; another target,
such as a static library linked into plug-ins, gets the flag with openfx's
`ofx_target_optflag(<target>)`. SupportExt has no option of its own. The
option needs openfx 5a88d911 or later: an older openfx (the plug-in
repositories pin it as a submodule) ignores it, and CMake only warns that the
variable is unused.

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

Filtering and transforms
------------------------

[doc/filtering.md](doc/filtering.md) describes the filters, the render paths of
Transform3x3, the six Downscale Filtering options (Exact, Rows, Rows (compat), Feline,
Supersampling and None: their definitions, how to choose one in "Choosing an option",
the measurements of Feline and Rows, and the reference-host behaviour that Rows (compat)
reproduces), and the RoI rules.

Noise
-----

[ofxsNoise.h](ofxsNoise.h) (header only, namespace `OFX::Noise`) has Perlin's gradient noise, on a
lattice hashed with lowbias32. It repeats only every 2^32 cells along each axis, so an animated z
does not loop. A `NoisePeriod` (the last argument, aperiodic by default) gives a period in lattice
cells along x, y, z and w (0: aperiodic): each lattice coordinate is taken modulo its period before
the hash, so the noise repeats after a period along that axis, and only along it (bit for bit where
the shifted coordinate is exact in double, else within the rounding of that coordinate). fbm and
turbulence loop with it only if the lacunarity is an integer, and a lattice that the plug-in rotates
hides the period. A period along z that is a multiple of 16 (32 in 4D) also adds z to the hash
instead of hashing it, so that z neighbours take consecutive gradients (anticorrelated in 3D), and the
noise also repeats every 16 (32) cells. In 3D, that is the lattice of the reference host's Noise,
which repeats every 16 cells along z when unrotated, with its statistics (3D std 0.229, z
correlation -0.28, against 0.258 and -0.025 for the hashed lattice; measured): a converted graph
uses the periods (0, 0, 16). Every other period keeps the hashed lattice and its statistics.

The functions:

- `hash32(v, seed)`: the lowbias32 hash of `v ^ seed`;
- `noise<dIn, dOut>(in, out, seed, period)`: the gradient noise at a point of 1 to 4
  dimensions, 0 at the lattice points, within [-1, 1] in 1D and 2D (with gradients distributed as
  the reference's 1D and 2D noises, measured); in 3D within about [-1, 1] (its bound is about
  1.045), and in 4D within about [-1.5, 1.5] (beyond [-1, 1] at about 1 point in 10^5); each of
  the 1 to 3 output components is an independent noise;
- `fbm<dIn, dOut>(in, out, octaves, lacunarity, gain, seed, period)`: the sum over the
  octaves i of gain^i times the noise at in × lacunarity^i;
- `turbulence<dIn, dOut>(...)`: the same sum, of the absolute values of the noises;
- `nyquistOctaves(octaves, lacunarity, cellsPerPixel)`: how many octaves to compute: octave i > 0 is
  computed while octave i - 1 has fewer than 0.5 lattice cells per pixel (along the pixel axis where
  it has the fewest), so the sum stops after the first octave at or past the Nyquist limit.

The values are frozen to about 1e-15, not bit for bit across platforms: a fused multiply-add,
which some compilers and processors use, changes their last bits.

`noisePlane(m, z, xRotate, yRotate)` builds the plane of the 3D noise that an image samples. It
takes the 2D affine matrix `m` from the pixel (x, y) to the noise plane (the plug-in's transform and
size; its last row is ignored), puts the plane at depth `z`, and turns it about the lattice origin by
-yRotate degrees about the lattice's y axis, then by -xRotate degrees about its x axis (right-handed
rotations), so that the image shows the noise turned by X Rotate and Y Rotate. It returns a
`NoisePlane`, whose `dx`, `dy` and `origin` give the lattice point origin + x dx + y dy of the
pixel (x, y), which its `point(x, y, p)` computes; its `matrix()` is the same plane as a `Matrix3x3`
of columns dx, dy and origin; its `cellsPerPixel()` is the smaller of |dx| and |dy|, the argument of
`nyquistOctaves`. NoiseOFX's X Rotate and Y Rotate and SeGrain's version 2 use
this rotation.

Sector star
-----------

[ofxsSectorStar.h](ofxsSectorStar.h) (header only, namespace `OFX::SectorStar`, no OFX
dependency) gives the exact mean of a sector star over a pixel's footprint, in double precision: the
sinusoidal star of ISO 12233:2014 ($m + a\cos(N\theta + \varphi)$ between an inner and an outer
radius, phase 0 a maximum at θ = 0) or its binary variant, with its own levels inside and outside.
It is the ground truth for filter comparisons (resampling, Downscale Filtering, blurs) and the
pixels of a test pattern: `meanOverParallelogram` and `meanOverRow` give an affine view's pixels,
with an optional aperture, `meanOverPolygon` the mean over any simple polygon, and
`meanOverBoxHomography` a perspective view's output pixel (the image-space box, not the uniform mean
over its preimage); `value` and `localFrequency` give the chart and its frequency at a point. The
means are within 4.3e-12 of a brute-force quadrature (measured; 1.5e-10 within 1.5 pixels of a
perspective view's vanishing line), and its Python twin is
`tools/sectorstar.py`; [doc/sector-star.md](doc/sector-star.md) explains the method.

Time domain
-----------

[ofxsTime.h](ofxsTime.h) holds the time helpers: the Shutter params of motion blur (compiled from
`ofxsShutter.cpp`, the `SHUTTER` component) and, header only,
`OFX::ofxsTimeDomainUnionOfConnectedClips()`: the time domain of an effect whose image inputs are
all optional. The spec's default time domain is the union of the frame ranges of the non-optional
inputs, infinite without one, so a host that follows it gives such an effect an infinite range even
when a finite input is connected. The effect traps `kOfxImageEffectActionGetTimeDomain` in the
general context and returns this function's result: the union of the frame ranges of its connected
image inputs (unconnected ones never count: Natron reports the project's range for them; mask inputs
are optional too, may cover only part of the frames, and are not passed). As in the spec's default,
an input that is infinite on a side (a generator) makes the union infinite on that side. When no
input counts (none connected, or only NaN or empty ranges), the function returns false and the
effect should return false too, which leaves the time domain to the host. `ofxsFrameIsInfiniteMin()`
and `ofxsFrameIsInfiniteMax()` tell the infinite ends (`kOfxFlagInfiniteMin` and
`kOfxFlagInfiniteMax`, or beyond), which an effect that offsets a range keeps as they are.

Grain fitting
-------------

[ofxsGrainFit.h](ofxsGrainFit.h) (the `GRAINFIT` component, namespace `OFX::GrainFit`, no OFX
dependency) fits a lattice-noise grain generator, such as SeGrain or GrainOFX, to a grain sample in
closed form: `measure()` gives the statistics of a sample per source level, `planeStats()` those of
the generator's noise on each channel's plane, and `fit()` the sizes along x and y, the colour mix,
the intensities, the blacks and a Gaussian blur of the grain, with flags for what the sample can't
identify (a size finer than the noise's limit, a blur too narrow or too weak to tell from none; the
black of a single level). `compare()` compares the statistics of two samples within standard errors. Its
numpy twin is `parity/grainfit.py`, and [doc/film-grain.md](doc/film-grain.md) explains the
statistics of film grain, the method and its accuracy. Its OFX side,
[ofxsGrainAnalyze.h](ofxsGrainAnalyze.h) (header-only, in the same component), is what a grain
generator's "Analyze Sample" button calls: `analyzeSample()` fetches a rectangle of a clip over a
frame range, at any render scale and pixel aspect ratio, in 8-bit, 16-bit or float, with its clean
source if there is one, and returns the fit, the statistics and the pixel counts; the plug-in sets
its own params from them. It uses the header-only FFT
[pocketfft](https://github.com/mreineck/pocketfft) (BSD-3-Clause), which `cmake/SupportExt.cmake`'s
`supportext_pocketfft()` downloads at configure time at the commit pinned in `cmake/pocketfft.cmake`
(or takes from `-DSUPPORTEXT_POCKETFFT=<path>`), checks and patches; any consumer can call it for
its own targets. A binary that includes pocketfft ships its licence notice, which CMake writes to
`<build>/pocketfft/LICENSE_pocketfft.txt`, also named by the global property
`SUPPORTEXT_POCKETFFT_LICENCE`.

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
