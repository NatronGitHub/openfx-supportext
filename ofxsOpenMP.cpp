/* -*- mode: c++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4; -*- */
/* ***** BEGIN LICENSE BLOCK *****
 * This file is part of openfx-supportext <https://github.com/NatronGitHub/openfx-supportext>,
 * (C) 2018-2021 The Natron Developers
 * (C) 2013-2018 INRIA
 *
 * openfx-supportext is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * openfx-supportext is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with openfx-supportext.  If not, see <http://www.gnu.org/licenses/gpl-2.0.html>
 * ***** END LICENSE BLOCK ***** */

/*
 * OFX::ofxsPinOpenMPRuntime(), see ofxsThreadSuite.h, over OFX::ofxsPinLibraryOf() (ofxsPinLibrary.h,
 * component PIN_LIBRARY). Compiled with the plug-in's OpenMP flags (cmake/SupportExt.cmake component
 * OPENMP).
 */

#include "ofxsThreadSuite.h"

#if defined(_OPENMP) && !defined(__APPLE__)
#include <omp.h>
#include <cstdio>
#include "ofxsPinLibrary.h"
#endif

namespace OFX {
bool
ofxsPinOpenMPRuntime()
{
#if defined(_OPENMP) && !defined(__APPLE__)
    // a function-local static: once per plug-in binary, thread-safe initialisation
    static const bool pinned = [] {
        // by address: the object that holds omp_get_max_threads, libgomp or libomp, or the plug-in
        // itself if the runtime is static. Windows: MSVC's omp_get_max_threads is dllimport, so this pins vcomp; MinGW
        // libgomp (no dllimport) or a static runtime: the address is in the plug-in, which is pinned
        // instead (also safe)
        const bool ok = ofxsPinLibraryOf(reinterpret_cast<const void*>(&omp_get_max_threads));
        if (!ok) {
            std::fprintf(stderr, "openfx-supportext: warning: could not keep the OpenMP runtime loaded: the host may crash when it unloads the plug-in\n");
        }

        return ok;
    }();

    return pinned;
#else

    return true;
#endif
}
} // namespace OFX
