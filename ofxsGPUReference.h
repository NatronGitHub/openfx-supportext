/* -*- mode: c++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4; -*- */
/* ***** BEGIN LICENSE BLOCK *****
 * This file is part of openfx-supportext <https://github.com/NatronGitHub/openfx-supportext>,
 * (C) 2018-2026 The Natron Developers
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
 * The C++ reference build of the GPU kernels (doc/gpu-layer.md, Section 10), for tests in SupportExt and in its
 * consumers (cmake/SupportExt.cmake's component GPU_REFERENCE, which defines OFXS_GPU_BACKEND_CPP and adds the gpu/
 * include directory): the same kernel sources as the GPUs, compiled as C++17 to C++23 in namespace
 * OFX::GPUReference, where each kernel is an ordinary function of its arguments and of its two work-item indices.
 *
 *   #include "ofxsGPUReference.h"      // the C++ compatibility header and gpu/ofxsGPUParams.h, at global scope
 *   OFXS_GPU_REFERENCE_BEGIN
 *   #include "ofxsGPUBasics.h"         // the kernel sources, inside namespace OFX::GPUReference
 *   OFXS_GPU_REFERENCE_END
 *
 *   OfxsGPUCopyParams p = ...;         // the parameter block, its window win included, and plain host buffers
 *   OFX::GPUReference::forEachPixel(window, [&](int ix, int iy) {
 *       OFX::GPUReference::ofxsGPUCopyMaskMix(&p, src, orig, mask, dst, ix, iy);
 *   });
 *
 * With GCC and clang, the kernel sources are compiled with -Wdouble-promotion as an error, so that an unsuffixed
 * floating literal, which would compute in double here but in float on the GPUs (Section 3.1), fails the build.
 * The kernels are compiled with the compiler's default contraction, as the plug-ins are: GPU_REFERENCE adds no
 * -ffp-contract option, since a flag that only makes compilers contract alike is the parity code that the
 * Maintainer Guide's "Reference host: its features, not its bugs" forbids. The float-float arithmetic needs none
 * either: GCC 13 at -O2 with FMA instructions and its default -ffp-contract=fast keeps the sums within the bound
 * of Section 8.2, which a compiler that fused across its statements would make them fail. The tests allow for
 * contraction where a result cancels (Sections 8.2 and 10).
 */

#ifndef openfx_supportext_ofxsGPUReference_h
#define openfx_supportext_ofxsGPUReference_h

#ifndef OFXS_GPU_BACKEND_CPP
#define OFXS_GPU_BACKEND_CPP 1
#endif

#include "ofxCore.h" // OfxRectI

#include "gpu/ofxsGPUCompatCPP.h"
#include "gpu/ofxsGPUParams.h"

#if defined(__GNUC__)
#define OFXS_GPU_REFERENCE_BEGIN \
    _Pragma("GCC diagnostic push") _Pragma("GCC diagnostic error \"-Wdouble-promotion\"") \
    namespace OFX { namespace GPUReference {
#define OFXS_GPU_REFERENCE_END } } _Pragma("GCC diagnostic pop")
#else
#define OFXS_GPU_REFERENCE_BEGIN namespace OFX { namespace GPUReference {
#define OFXS_GPU_REFERENCE_END } }
#endif

namespace OFX {
namespace GPUReference {
/// Calls f(ix, iy) for each pixel of window, row by row from the bottom, in one thread, with the indices from 0 (the
/// work-item indices of a launch over window, whose parameter block's win is window)
template <class F>
void
forEachPixel(const OfxRectI& window,
             F&& f)
{
    for (int iy = 0; iy < window.y2 - window.y1; ++iy) {
        for (int ix = 0; ix < window.x2 - window.x1; ++ix) {
            f(ix, iy);
        }
    }
}
} // namespace GPUReference
} // namespace OFX

#endif // openfx_supportext_ofxsGPUReference_h
