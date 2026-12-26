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
 * The host side of the GPU resampling kernels (gpu/ofxsGPUResample.h, doc/gpu-filters.md): the parameter block of
 * ofxsGPUTransformNone from the inverse transform H in double, the filter and its options. Header-only; needs
 * ofxsFilter.h, not the GPU backends.
 *
 * OFXS_GPU_FILTER_ARITH, the build-time choice of the kernels' arithmetic (Section 7.2), is OFXS_GPU_ARITH_MIXED
 * unless the build defines it to OFXS_GPU_ARITH_FF (float-float weights and sums), until the maintainer picks one.
 */

#ifndef openfx_supportext_ofxsGPUTransform_h
#define openfx_supportext_ofxsGPUTransform_h

#include <cstddef> // offsetof
#include <cstring>

#include "ofxCore.h"
#include "ofxsFilter.h"
#include "ofxsMatrix2D.h"
#include "gpu/ofxsGPUParams.h"

#ifndef OFXS_GPU_FILTER_ARITH
#define OFXS_GPU_FILTER_ARITH OFXS_GPU_ARITH_MIXED
#endif

namespace OFX {
static_assert(eFilterImpulse == OFXS_GPU_FILTER_IMPULSE && eFilterBox == OFXS_GPU_FILTER_BOX &&
              eFilterBilinear == OFXS_GPU_FILTER_BILINEAR && eFilterCubic == OFXS_GPU_FILTER_CUBIC &&
              eFilterKeys == OFXS_GPU_FILTER_KEYS && eFilterSimon == OFXS_GPU_FILTER_SIMON &&
              eFilterRifman == OFXS_GPU_FILTER_RIFMAN && eFilterMitchell == OFXS_GPU_FILTER_MITCHELL &&
              eFilterParzen == OFXS_GPU_FILTER_PARZEN && eFilterNotch == OFXS_GPU_FILTER_NOTCH &&
              eFilterLanczos4 == OFXS_GPU_FILTER_LANCZOS4 && eFilterLanczos6 == OFXS_GPU_FILTER_LANCZOS6 &&
              eFilterSinc4 == OFXS_GPU_FILTER_SINC4, "the kernels' filter codes are FilterEnum's");
static_assert(sizeof(OfxsGPUTransformParams) == 316 && offsetof(OfxsGPUTransformParams, srcDesc) == 16 &&
              offsetof(OfxsGPUTransformParams, dstDesc) == 48 && offsetof(OfxsGPUTransformParams, bounds) == 80 &&
              offsetof(OfxsGPUTransformParams, p0) == 96 && offsetof(OfxsGPUTransformParams, hx) == 120 &&
              offsetof(OfxsGPUTransformParams, hy) == 144 && offsetof(OfxsGPUTransformParams, bc) == 168 &&
              offsetof(OfxsGPUTransformParams, filter) == 296 && offsetof(OfxsGPUTransformParams, blackOutside) == 300 &&
              offsetof(OfxsGPUTransformParams, deringing) == 304 && offsetof(OfxsGPUTransformParams, clipNegative) == 308 &&
              offsetof(OfxsGPUTransformParams, arith) == 312, "OfxsGPUTransformParams layout");

/// v as the float pair hi + lo: hi = v rounded to float, lo = the remainder rounded to float (Section 3.1)
inline void
ofxsGPUSplitDouble(double v,
                   float* pair)
{
    pair[0] = (float)v;
    pair[1] = (float)(v - (double)pair[0]);
}

/// The transform and filter fields of p (not its window, images and bounds): the homogeneous image of the centre of
/// window's first pixel by H (output to source, pixel coordinates), H's first two columns, the filter, its (B, C)
/// polynomials, and the options
inline void
ofxsGPUTransformParamsSet(OfxsGPUTransformParams& p,
                          const Matrix3x3& H,
                          const OfxRectI& window,
                          FilterEnum filter,
                          bool blackOutside,
                          bool deringing,
                          bool clipNegative,
                          int arith = OFXS_GPU_FILTER_ARITH)
{
    const double x0 = (double)window.x1 + 0.5;
    const double y0 = (double)window.y1 + 0.5;

    for (int k = 0; k < 3; ++k) {
        const double* r = H.m + 3 * k;
        ofxsGPUSplitDouble(r[0] * x0 + r[1] * y0 + r[2], p.p0 + 2 * k);
        ofxsGPUSplitDouble(r[0], p.hx + 2 * k);
        ofxsGPUSplitDouble(r[1], p.hy + 2 * k);
    }
    std::memset( p.bc, 0, sizeof(p.bc) );
    if ( ofxsFilterIsBC(filter) ) {
        const OfxsFilterBCPolynomials b =
            ofxsFilterBCPolynomialsOf( ofxsFilterBCParamB(filter), ofxsFilterBCParamC(filter) );
        for (int t = 0; t < 4; ++t) {
            for (int k = 0; k < 4; ++k) {
                ofxsGPUSplitDouble(b.c[t][k], p.bc + 8 * t + 2 * k);
            }
        }
    }
    p.filter = (int)filter;
    p.blackOutside = blackOutside ? 1 : 0;
    p.deringing = deringing ? 1 : 0;
    p.clipNegative = clipNegative ? 1 : 0;
    p.arith = arith;
}
} // namespace OFX

#endif // openfx_supportext_ofxsGPUTransform_h
