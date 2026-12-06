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

Filtering and transforms
------------------------

[doc/filtering.md](doc/filtering.md) describes the filters, the render paths of
Transform3x3, Downscale Filtering (Exact, Feline and Rows, with Feline's definition and
measurements and Rows' definition), and the RoI rules.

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
