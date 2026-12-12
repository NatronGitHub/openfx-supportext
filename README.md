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

Parity tools
------------

[parity/](parity/README.md) has small, Natron-independent tools for parity
tests against a reference host: cutting large images into tiles, an OCIO
copy the reference host accepts, and SeNoise's histogram. The plug-in
repositories and Natron-Tests call them through their SupportExt checkout
(`SupportExt/parity/`). They are not part of any CMake component.

Filtering and transforms
------------------------

[doc/filtering.md](doc/filtering.md) describes the filters, the render paths of
Transform3x3, Downscale Filtering (Exact, Feline and Rows: their definitions, and the
measurements of Feline and Rows), and the RoI rules.

Noise
-----

[ofxsNoise.h](ofxsNoise.h) (header only, namespace `OFX::Noise`) has Perlin's gradient noise, on a
lattice hashed with lowbias32. It repeats only every 2^32 cells along each axis, so an animated z
does not loop. The 3D and 4D functions take a `NoiseZ` argument (`NoiseZ::hashed` by default):
with `NoiseZ::periodic`, z is added to the hash of the other coordinates, and the lattice repeats
every 16 cells along z (32 in 4D), as the reference host's unrotated noise does along z (measured).
That lattice's 3D std is 0.229, against 0.258 for the hashed one:

- `hash32(v, seed)`: the lowbias32 hash of `v ^ seed`;
- `noise<dIn, dOut>(in, out, seed, zLattice)`: the gradient noise at a point of 1 to 4
  dimensions, 0 at the lattice points, within [-1, 1] in 1D and 2D (with gradients distributed as
  the reference's 1D and 2D noises, measured); in 3D within about [-1, 1] (its bound is about
  1.045), and in 4D within about [-1.5, 1.5] (beyond [-1, 1] at about 1 point in 10^5, or 1 in
  17000 with `NoiseZ::periodic`); each of the 1 to 3 output components is an independent noise;
- `fbm<dIn, dOut>(in, out, octaves, lacunarity, gain, seed, zLattice)`: the sum over the
  octaves i of gain^i times the noise at in × lacunarity^i;
- `turbulence<dIn, dOut>(...)`: the same sum, of the absolute values of the noises;
- `nyquistOctaves(octaves, lacunarity, cellsPerPixel)`: how many octaves to compute: octave i > 0 is
  computed while octave i - 1 has fewer than 0.5 lattice cells per pixel (along the pixel axis where
  it has the fewest), so the sum stops after the first octave at or past the Nyquist limit.

The values are frozen to about 1e-15, not bit for bit across platforms: a fused multiply-add,
which some compilers and processors use, changes their last bits.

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
