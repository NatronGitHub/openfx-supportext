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

#include <cassert>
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
static_assert(eFilterDownscaleExact == OFXS_GPU_DOWNSCALE_EXACT && eFilterDownscaleRows == OFXS_GPU_DOWNSCALE_ROWS &&
              eFilterDownscaleRowsCompat == OFXS_GPU_DOWNSCALE_ROWS_COMPAT && eFilterDownscaleFeline == OFXS_GPU_DOWNSCALE_FELINE &&
              eFilterDownscaleSupersampling == OFXS_GPU_DOWNSCALE_SUPERSAMPLING && eFilterDownscaleNone == OFXS_GPU_DOWNSCALE_NONE,
              "OFXS_GPU_DOWNSCALE_* are FilterDownscaleEnum");
static_assert(eFilterImpulse == OFXS_GPU_FILTER_IMPULSE && eFilterBox == OFXS_GPU_FILTER_BOX &&
              eFilterBilinear == OFXS_GPU_FILTER_BILINEAR && eFilterCubic == OFXS_GPU_FILTER_CUBIC &&
              eFilterKeys == OFXS_GPU_FILTER_KEYS && eFilterSimon == OFXS_GPU_FILTER_SIMON &&
              eFilterRifman == OFXS_GPU_FILTER_RIFMAN && eFilterMitchell == OFXS_GPU_FILTER_MITCHELL &&
              eFilterParzen == OFXS_GPU_FILTER_PARZEN && eFilterNotch == OFXS_GPU_FILTER_NOTCH &&
              eFilterLanczos4 == OFXS_GPU_FILTER_LANCZOS4 && eFilterLanczos6 == OFXS_GPU_FILTER_LANCZOS6 &&
              eFilterSinc4 == OFXS_GPU_FILTER_SINC4, "the kernels' filter codes are FilterEnum's");
static_assert(sizeof(OfxsGPUTransformParams) == 476 && offsetof(OfxsGPUTransformParams, h2) == 444 &&
              offsetof(OfxsGPUTransformParams, downscale) == 468 && offsetof(OfxsGPUTransformParams, clampRange) == 472 && offsetof(OfxsGPUTransformParams, J) == 316 &&
              offsetof(OfxsGPUTransformParams, edgeBox) == 364 && offsetof(OfxsGPUTransformParams, levels) == 396 &&
              offsetof(OfxsGPUTransformParams, reach) == 440 && offsetof(OfxsGPUTransformParams, srcDesc) == 16 &&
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
        ofxsGPUSplitDouble(r[2], p.h2 + 2 * k);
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
    // the derivatives of an affine transform, the same at every pixel (t.z is H(2, 2)), and the supersampling levels
    // for the derivatives that ofxsFilterTransformPixel keeps
    p.affine = ( (H(2,0) == 0.) && (H(2,1) == 0.) ) ? 1 : 0;
    double J[4] = { 0., 0., 0., 0. };
    if (p.affine) {
        ofxsFilterHomographyJacobian( H, H * Point3D(x0, y0, 1.), J );
    }
    for (int k = 0; k < 4; ++k) {
        ofxsGPUSplitDouble(J[k], p.J + 2 * k);
    }
    for (int c = 0; c < 4; ++c) {
        const double Jx[2] = { (c & 1) ? J[0] : 0., (c & 1) ? J[1] : 0. }; // fx's derivatives, kept if x is inside
        const double Jy[2] = { (c & 2) ? J[2] : 0., (c & 2) ? J[3] : 0. };
        p.levels[2 * c] = ofxsFilterSuperLevel(Jx[0] * Jx[0] + Jy[0] * Jy[0]);
        p.levels[2 * c + 1] = ofxsFilterSuperLevel(Jx[1] * Jx[1] + Jy[1] * Jy[1]);
    }
    ofxsGPUSplitDouble(kOfxsFilterEdgeMargin, p.margin);
    ofxsGPUSplitDouble( (1. + kOfxsFilterScalesDownTolerance) * (1. + kOfxsFilterScalesDownTolerance), p.scalesDown2 );
    p.edgeCut = 0;
    p.edgeGrows = 1;
    // ofxsFilterEdgeReach: 0 for Impulse and Box (no kernel), else the larger of a bilinear sample's and the support
    p.reach = (ofxsFilterRadius(filter) == 0) ? 0.f : (float)(std::max)( 0.5, ofxsFilterSupport(filter) );
    p.downscale = OFXS_GPU_DOWNSCALE_SUPERSAMPLING;
    p.clampRange = 1;
    p.rod = p.bounds; // the bounds, which the caller sets first; ofxsGPUTransformDownscaleSet sets the RoD
    p.filter = (int)filter;
    p.blackOutside = blackOutside ? 1 : 0;
    p.deringing = deringing ? 1 : 0;
    p.clipNegative = clipNegative ? 1 : 0;
    p.arith = arith;
}

/// The downscale path of ofxsGPUTransformSuper (Supersampling), ofxsGPUTransformExact (Exact), ofxsGPUTransformFeline
/// (Feline) or ofxsGPUTransformRows (Rows, with its table: ofxsGPUTransformRowsTable), downscale, and what it needs of
/// the source: its region of definition rod (Exact's and Feline's taps are black beyond it with Black Outside), the
/// clamp mode of Exact and Feline (the plug-in's FilterClampEnum, Transform3x3Processor::setFilterClamp), and Black
/// Outside's antialiased edge for H as transform3x3EdgeCutOf computes it: none without Black Outside, for Impulse, or
/// where ofxsFilterEdgeBox finds no box (a corner of the source behind the camera). grows: OfxsFilterEdge::grows. Call
/// after ofxsGPUTransformParamsSet.
inline void
ofxsGPUTransformDownscaleSet(OfxsGPUTransformParams& p,
                             const Matrix3x3& H,
                             const OfxRectI& rod,
                             FilterDownscaleEnum downscale = eFilterDownscaleSupersampling,
                             FilterClampEnum clampMode = FilterClampEnum::eFilterClampSourceRange,
                             bool grows = true)
{
    assert( (downscale == eFilterDownscaleSupersampling) || (downscale == eFilterDownscaleExact) ||
            (downscale == eFilterDownscaleRows) || (downscale == eFilterDownscaleFeline) );
    OfxsFilterEdge edge;
    const FilterEnum filter = (FilterEnum)p.filter;
    p.downscale = (int)downscale;
    p.clampRange = (clampMode == FilterClampEnum::eFilterClampSourceRange) ? 1 : 0;
    p.edgeCut = ( p.blackOutside && (filter != eFilterImpulse) &&
                  ofxsFilterEdgeBox(H, rod, filter, downscale, grows, &edge) ) ? 1 : 0;
    p.edgeGrows = grows ? 1 : 0;
    p.edgeBox.x1 = edge.box.x1;
    p.edgeBox.y1 = edge.box.y1;
    p.edgeBox.x2 = edge.box.x2;
    p.edgeBox.y2 = edge.box.y2;
    p.rod.x1 = rod.x1;
    p.rod.y1 = rod.y1;
    p.rod.x2 = rod.x2;
    p.rod.y2 = rod.y2;
}

/// The size of Rows' table buffer, in floats (ofxsGPUTransformRowsTable)
constexpr int kOfxsGPURowsTableFloats = 2 * (2 * kOfxsFilterRowsTableRadius * kOfxsFilterRowsTable + 1);

/// Rows' table of the filter (ofxsFilterRowsTable) as ofxsGPUTransformRows reads it, its buffer 3: the
/// kOfxsGPURowsTableFloats / 2 entries from -3 * 64 to 3 * 64, each a float-float pair (hi, lo). False for a filter
/// outside FilterEnum. Impulse and Box read no table (any content).
inline bool
ofxsGPUTransformRowsTable(FilterEnum filter,
                          float* table)
{
    constexpr int RN = kOfxsFilterRowsTableRadius * kOfxsFilterRowsTable;

    return ofxsFilterDispatch<eFilterSetSinc>(filter, false, [&](auto f, auto) {
        const double* k = ofxsFilterRowsTable<decltype(f)::value>();
        for (int e = -RN; e <= RN; ++e) {
            ofxsGPUSplitDouble(k[e], table + 2 * (e + RN));
        }
    });
}
} // namespace OFX

#endif // openfx_supportext_ofxsGPUTransform_h
