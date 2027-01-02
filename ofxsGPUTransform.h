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
 * The host side of the GPU resampling kernels (gpu/ofxsGPUTransformNone.h and the other per-pixel kernel headers,
 * over gpu/ofxsGPUResample.h; doc/gpu-filters.md): the parameter block of
 * ofxsGPUTransformNone from the inverse transform H in double, the filter and its options. Header-only; needs
 * ofxsFilter.h, not the GPU backends.
 */

#ifndef openfx_supportext_ofxsGPUTransform_h
#define openfx_supportext_ofxsGPUTransform_h

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef> // offsetof
#include <cstring>
#include <vector>

#include "ofxCore.h"
#include "ofxsFilter.h"
#include "ofxsMatrix2D.h"
#include "gpu/ofxsGPUParams.h"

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
static_assert(sizeof(OfxsGPUTransformMatrix) == 184 && offsetof(OfxsGPUTransformMatrix, hx) == 24 &&
              offsetof(OfxsGPUTransformMatrix, hy) == 48 && offsetof(OfxsGPUTransformMatrix, h2) == 72 &&
              offsetof(OfxsGPUTransformMatrix, J) == 96 && offsetof(OfxsGPUTransformMatrix, levels) == 128 &&
              offsetof(OfxsGPUTransformMatrix, affine) == 160 && offsetof(OfxsGPUTransformMatrix, edgeCut) == 164 &&
              offsetof(OfxsGPUTransformMatrix, edgeBox) == 168,
              "OfxsGPUTransformMatrix layout (a new member is also copied in its copy assignment, gpu/ofxsGPUParams.h)");
static_assert(sizeof(OfxsGPUTransformParams) == 480 && offsetof(OfxsGPUTransformParams, srcDesc) == 16 &&
              offsetof(OfxsGPUTransformParams, dstDesc) == 48 && offsetof(OfxsGPUTransformParams, bounds) == 80 &&
              offsetof(OfxsGPUTransformParams, bc) == 96 && offsetof(OfxsGPUTransformParams, filter) == 224 &&
              offsetof(OfxsGPUTransformParams, blackOutside) == 228 && offsetof(OfxsGPUTransformParams, deringing) == 232 &&
              offsetof(OfxsGPUTransformParams, clipNegative) == 236 && offsetof(OfxsGPUTransformParams, margin) == 240 &&
              offsetof(OfxsGPUTransformParams, scalesDown2) == 248 && offsetof(OfxsGPUTransformParams, rod) == 256 &&
              offsetof(OfxsGPUTransformParams, edgeGrows) == 272 && offsetof(OfxsGPUTransformParams, reach) == 276 &&
              offsetof(OfxsGPUTransformParams, downscale) == 280 && offsetof(OfxsGPUTransformParams, clampRange) == 284 &&
              offsetof(OfxsGPUTransformParams, origin) == 288 && offsetof(OfxsGPUTransformParams, m) == 296,
              "OfxsGPUTransformParams layout");
static_assert(sizeof(OfxsGPUMotionBlurParams) == 556 && offsetof(OfxsGPUMotionBlurParams, win) == 0 &&
              offsetof(OfxsGPUMotionBlurParams, t) == 16 && offsetof(OfxsGPUMotionBlurParams, matrices) == 496 &&
              offsetof(OfxsGPUMotionBlurParams, maxErr2) == 512 && offsetof(OfxsGPUMotionBlurParams, path) == 520 &&
              offsetof(OfxsGPUMotionBlurParams, batch) == 528 && offsetof(OfxsGPUMotionBlurParams, stateX) == 540 &&
              offsetof(OfxsGPUMotionBlurParams, statePlane) == 552,
              "OfxsGPUMotionBlurParams layout");
static_assert(sizeof(OfxsGPUPixelMapParams) == 112 && offsetof(OfxsGPUPixelMapParams, win) == 0 &&
              offsetof(OfxsGPUPixelMapParams, srcDesc) == 16 && offsetof(OfxsGPUPixelMapParams, dstDesc) == 48 &&
              offsetof(OfxsGPUPixelMapParams, xx) == 80 && offsetof(OfxsGPUPixelMapParams, x0) == 96 &&
              offsetof(OfxsGPUPixelMapParams, blackOutside) == 104 && offsetof(OfxsGPUPixelMapParams, clipNegative) == 108,
              "OfxsGPUPixelMapParams layout");

/// v as the float pair hi + lo: hi = v rounded to float, lo = the remainder rounded to float (Section 3.1)
inline void
ofxsGPUSplitDouble(double v,
                   float* pair)
{
    pair[0] = (float)v;
    pair[1] = (float)(v - (double)pair[0]);
}

/// The transform m of H (output to source, pixel coordinates) for kernels whose offsets are from the output pixel
/// (originX, originY): the homogeneous image of that pixel's centre, H's columns, and for an affine transform its
/// derivatives, the same at every pixel (t.z is H(2, 2)), and the supersampling levels for the derivatives that
/// ofxsFilterTransformPixel keeps. No antialiased edge: ofxsGPUTransformMatrixEdgeSet sets it.
inline void
ofxsGPUTransformMatrixSet(OfxsGPUTransformMatrix& m,
                          const Matrix3x3& H,
                          int originX,
                          int originY)
{
    const double x0 = (double)originX + 0.5;
    const double y0 = (double)originY + 0.5;

    for (int k = 0; k < 3; ++k) {
        const double* r = H.m + 3 * k;
        ofxsGPUSplitDouble(r[0] * x0 + r[1] * y0 + r[2], m.p0 + 2 * k);
        ofxsGPUSplitDouble(r[0], m.hx + 2 * k);
        ofxsGPUSplitDouble(r[1], m.hy + 2 * k);
        ofxsGPUSplitDouble(r[2], m.h2 + 2 * k);
    }
    m.affine = ( (H(2,0) == 0.) && (H(2,1) == 0.) ) ? 1 : 0;
    double J[4] = { 0., 0., 0., 0. };
    if (m.affine) {
        ofxsFilterHomographyJacobian( H, H * Point3D(x0, y0, 1.), J );
    }
    for (int k = 0; k < 4; ++k) {
        ofxsGPUSplitDouble(J[k], m.J + 2 * k);
    }
    for (int c = 0; c < 4; ++c) {
        const double Jx[2] = { (c & 1) ? J[0] : 0., (c & 1) ? J[1] : 0. }; // fx's derivatives, kept if x is inside
        const double Jy[2] = { (c & 2) ? J[2] : 0., (c & 2) ? J[3] : 0. };
        m.levels[2 * c] = ofxsFilterSuperLevel(Jx[0] * Jx[0] + Jy[0] * Jy[0]);
        m.levels[2 * c + 1] = ofxsFilterSuperLevel(Jx[1] * Jx[1] + Jy[1] * Jy[1]);
    }
    m.edgeCut = 0;
    m.edgeBox.x1 = m.edgeBox.y1 = m.edgeBox.x2 = m.edgeBox.y2 = 0;
}

/// Black Outside's antialiased edge of m for H, as transform3x3EdgeCutOf computes it: none without blackOutside, for
/// Impulse, or where ofxsFilterEdgeBox finds no box (a corner of the source behind the camera), for the source's
/// region of definition rod, the downscale path and grows (OfxsFilterEdge::grows)
inline void
ofxsGPUTransformMatrixEdgeSet(OfxsGPUTransformMatrix& m,
                              const Matrix3x3& H,
                              const OfxRectI& rod,
                              FilterEnum filter,
                              FilterDownscaleEnum downscale,
                              bool grows,
                              bool blackOutside)
{
    OfxsFilterEdge edge;

    m.edgeCut = ( blackOutside && (filter != eFilterImpulse) &&
                  ofxsFilterEdgeBox(H, rod, filter, downscale, grows, &edge) ) ? 1 : 0;
    m.edgeBox.x1 = edge.box.x1;
    m.edgeBox.y1 = edge.box.y1;
    m.edgeBox.x2 = edge.box.x2;
    m.edgeBox.y2 = edge.box.y2;
}

/// The transform and filter fields of p (not its window, images and bounds): the homogeneous image of the centre of
/// window's first pixel by H (output to source, pixel coordinates), that pixel as the origin of the kernels' offsets,
/// H's first two columns, the filter, its (B, C) polynomials, and the options
inline void
ofxsGPUTransformParamsSet(OfxsGPUTransformParams& p,
                          const Matrix3x3& H,
                          const OfxRectI& window,
                          FilterEnum filter,
                          bool blackOutside,
                          bool deringing,
                          bool clipNegative)
{
    p.origin[0] = window.x1;
    p.origin[1] = window.y1;
    ofxsGPUTransformMatrixSet(p.m, H, window.x1, window.y1);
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
    ofxsGPUSplitDouble(kOfxsFilterEdgeMargin, p.margin);
    ofxsGPUSplitDouble( (1. + kOfxsFilterScalesDownTolerance) * (1. + kOfxsFilterScalesDownTolerance), p.scalesDown2 );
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
    p.downscale = (int)downscale;
    p.clampRange = (clampMode == FilterClampEnum::eFilterClampSourceRange) ? 1 : 0;
    ofxsGPUTransformMatrixEdgeSet(p.m, H, rod, (FilterEnum)p.filter, downscale, grows, p.blackOutside != 0);
    p.edgeGrows = grows ? 1 : 0;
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

/// The transform's fields of a launch of the per-pixel kernels: the images' descriptions, src's bounds, the inverse
/// transform H, the filter and its options (ofxsGPUTransformParamsSet), and with a path other than None, its fields on
/// src's region of definition (ofxsGPUTransformDownscaleSet; path None without a source)
inline OfxsGPUTransformParams
ofxsGPUTransformParamsOf(const Image* src,
                         const OfxsGPUImageDesc& srcDesc,
                         const OfxsGPUImageDesc& dstDesc,
                         const Matrix3x3& H,
                         const OfxRectI& window,
                         FilterEnum filter,
                         bool blackOutside,
                         bool clamp,
                         bool clipNegative,
                         FilterDownscaleEnum path,
                         FilterClampEnum clampMode,
                         bool grows)
{
    assert( src || (path == eFilterDownscaleNone) );
    OfxsGPUTransformParams p;
    std::memset( &p, 0, sizeof(p) );
    p.srcDesc = srcDesc;
    p.dstDesc = dstDesc;
    if (src) {
        const OfxRectI& b = src->getBounds();
        p.bounds.x1 = b.x1;
        p.bounds.y1 = b.y1;
        p.bounds.x2 = b.x2;
        p.bounds.y2 = b.y2;
    }
    ofxsGPUTransformParamsSet(p, H, window, filter, blackOutside, clamp, clipNegative);
    if (path != eFilterDownscaleNone) {
        ofxsGPUTransformDownscaleSet(p, H, src->getRegionOfDefinition(), path, clampMode, grows);
    }

    return p;
}

/// The taps (source pixels read, all channels at once) that one launch, or one Metal command buffer, may read, as
/// ofxsGPUTransformPixelTaps counts them (doc/gpu-filters.md, Section 7.3)
constexpr double kOfxsGPULaunchTapBudget = 67108864.; // 2^26
/// The most serial taps of one pixel in one launch (ofxsGPUTransformPixelTaps). A pixel is one work item, which reads its
/// taps one after another: however small its band, the launch lasts as long as that takes, about 0.6 us per tap with
/// Exact or Box (0.9 us with Exact and Clamp, up to 1.1 us over the samples of a motion blur) on an Apple M5 Pro, some
/// ten thousand times a tap's share of a full launch. The limit keeps a pixel near 100 ms there, and holds every filter
/// of radius 2 at Exact's largest width, 64, on both axes (1.33e5)
constexpr double kOfxsGPULaunchSerialTaps = 140000.;

/// Bounds of the derivatives of the source position (fx, fy) by the output's (x, y) over some output pixels: |J|'s
/// entries at most J (fx by x, fx by y, fy by x, fy by y; +inf where unbounded, near the horizon of a perspective), and
/// |det J| in [det[0], det[1]]
struct OfxsGPUJacobianBound
{
    double J[4];
    double det[2];
};

/// An upper bound of the taps that one output pixel of a kernel reads, the second pass of a NaN's limits included,
/// where its derivatives are within b. path is the kernel: eFilterDownscaleNone for ofxsGPUTransformNone, else
/// p.downscale's. Each axis of a filter of radius r (at least 1) widened by w reads at most 2 r w + 2 taps, with
/// Exact's and Rows' widths clamped as on the CPU; Supersampling adds 3^(kx + ky) bilinear samples, and with Box
/// integrates the footprint's box, at most the source's bounds. Feline reads its probes (ofxsFilterFelineLine), whose
/// count, at most 16 plus the two fractional ends, grows with 2 T1 / T2 - 1, from bounds of the singular values s1 and
/// s2 of J (from its norm and det J); each reads its Gaussian, of N <= 4 sqrt(v) taps on each side for its variance v
/// <= c^2 (s2^2 or the cap's widening; s2^2 <= |det J|), merged with the filter's, or with Clamp, per channel, filters
/// its 2r x 2r neighbourhood by it in two passes; its aligned footprints read Exact's taps at most.
///
/// *serialTaps, where asked for, bounds the time that the pixel takes alone, in taps of Exact's duration
/// (kOfxsGPULaunchSerialTaps): it is the count of taps, but for Feline, whose count is far above what a pixel does. Its
/// aligned footprints read at most 96 taps per axis (OFXS_GPU_FELINE_AXIS_TAPS), not Exact's, and a tap of a probe's
/// passes with Clamp, counted per channel, takes about 1/32 of one of Exact's at the largest counts (90 ms for 3.7e6 on
/// an Apple M5 Pro).
inline double
ofxsGPUTransformPixelTaps(const OfxsGPUTransformParams& p,
                          FilterDownscaleEnum path,
                          const OfxsGPUJacobianBound& b,
                          double* serialTaps = nullptr)
{
    const double* Jb = b.J;
    const FilterEnum filter = (FilterEnum)p.filter;
    const bool kernel = (ofxsFilterRadius(filter) > 0);
    const double r = (std::max)(ofxsFilterRadius(filter), 1);
    const auto axis = [r](double w) { return 2. * r * w + 2.; };
    const auto big = [](double v) { return (v < HUGE_VAL) ? v : HUGE_VAL; }; // NaN as +inf
    // a width, clamped to [1, cap] (cap where NaN)
    const auto width = [](double w, double cap) { return (w < cap) ? (std::max)(w, 1.) : cap; };
    const double plain = axis(1.) * axis(1.); // the plain filter, or Supersampling's centre sample
    double super;
    if (filter == eFilterBox) {
        // the footprint's bounding box, clipped to the source's bounds, and its partial pixels
        const double sw = (double)p.bounds.x2 - p.bounds.x1, sh = (double)p.bounds.y2 - p.bounds.y1;
        super = ( width(Jb[0] + Jb[1], sw) + 2. ) * ( width(Jb[2] + Jb[3], sh) + 2. );
    } else {
        const int kx = ofxsFilterSuperLevel( big(Jb[0] * Jb[0] + Jb[2] * Jb[2]) );
        const int ky = ofxsFilterSuperLevel( big(Jb[1] * Jb[1] + Jb[3] * Jb[3]) );
        super = 4. * std::pow(3., kx + ky) + plain;
    }
    const double wx = std::sqrt(Jb[0] * Jb[0] + Jb[1] * Jb[1]), wy = std::sqrt(Jb[2] * Jb[2] + Jb[3] * Jb[3]);
    const double exactX = axis( width(wx, kOfxsFilterPrefilterMaxWidth) ), exactY = axis( width(wy, kOfxsFilterPrefilterMaxWidth) );
    const double exact = (std::max)(plain, exactX * exactY);
    double taps = plain;
    double feline = 0.; // the serial taps, where they are not the taps
    switch (path) {
    case eFilterDownscaleNone:
        break;
    case eFilterDownscaleExact:
        taps = kernel ? exact : super;
        break;
    case eFilterDownscaleRows: {
        // the row's taps along both axes, at the larger width
        const double w = axis( width(std::sqrt(wx * wx + wy * wy), kOfxsFilterPrefilterMaxWidth) ) + 1.;
        taps = kernel ? (std::max)(plain, w * w) : super;
        break;
    }
    case eFilterDownscaleFeline: {
        if (!kernel) {
            taps = super;
            break;
        }
        // the singular values: s1^2 = (F^2 + sqrt(F^4 - 4 det^2)) / 2 for the squared norm F^2, at most at the largest
        // F and the smallest det; s2 = det / s1
        const double rho = ofxsFilterFelineRecon(filter);
        const double F2 = big(wx * wx + wy * wy);
        const double s1 = big( std::sqrt( 0.5 * ( F2 + std::sqrt( (std::max)(F2 * F2 - 4. * b.det[0] * b.det[0], 0.) ) ) ) );
        const double s2min = (b.det[0] / s1 > 0.) ? b.det[0] / s1 : 0.;
        const double s2max = (std::min)( s1, big( std::sqrt(b.det[1]) ) );
        const double R1 = ofxsFilterFelineRadius(s1), R2min = ofxsFilterFelineRadius(s2min), R2max = ofxsFilterFelineRadius(s2max);
        const double T1 = std::sqrt(R1 * R1 + rho * rho), T2 = std::sqrt(R2min * R2min + rho * rho);
        // ofxsFilterFelineLine's count, which grows with 2 T1 / T2 - 1, and its probes: the 2 m + 1 whole ones, and the
        // two fractional ends. The count is an integer in the reals for some footprints (1 where s1 = s2), where the
        // CPU's rounding and this bound's may fall on either side of it, and floor() and the fractional ends then give
        // the CPU 2 more probes: the bound takes the count 1e-9 larger, far above both roundings.
        const double count = (std::min)( (std::max)(2. * T1 / T2 - 1., 1.) * (1. + 1e-9), (double)kOfxsFilterFelineMaxProbes );
        const double m = std::floor( (count - 1.) / 2. );
        const double probes = 2. * m + 1. + ( (count > 2. * m + 1.) ? 2. : 0. );
        const double Dc = 2. * T1 / (kOfxsFilterFelineMaxProbes + 1);
        const double v = kOfxsFilterFelineGaussianSigma * kOfxsFilterFelineGaussianSigma *
                         (std::max)(R2max * R2max, Dc * Dc - rho * rho);
        const double N = (std::min)( std::ceil( 4. * std::sqrt(v) ), (double)OfxsFilterFelineGauss::kMaxN );
        const double n = 2. * r + 2. * N + 2.; // a probe's taps along an axis
        // with Clamp, each channel of a probe filters the 2r x 2r neighbourhood: its rows, then the column
        const double clamped = p.deringing ? 4. * (2. * N + 1.) * (2. * r + 2.) * (n + 2. * r + 2.) : 0.;
        taps = (std::max)( exact, probes * (std::max)(n * n, clamped) );
        feline = (std::max)( (std::min)(exactX, 96.) * (std::min)(exactY, 96.), probes * (std::max)(n * n, clamped / 32.) );
        break;
    }
    default:
        taps = super;
        break;
    }
    if (serialTaps) {
        *serialTaps = 2. * ( (feline > 0.) ? feline : taps );
    }

    return 2. * taps;
}

/// The bounds b (as ofxsGPUTransformPixelTaps takes them) over the pixels [xa, xb) of the output rows [ya, yb), for H
/// from output to source pixel coordinates. Each derivative is the numerator e over the square of the third homogeneous
/// component w, and both are linear functions of the pixel's centre (x, y): for the first row of H, e = H00 w - H20 u
/// = (H00 H21 - H20 H01) y + (H00 H22 - H20 H02) and e = H01 w - H21 u, linear in x alone, and the same for the second
/// row. So over the block, each |e| is at most its largest value at the block's corner pixels, over the smallest of
/// their w^2; det J is det H / w^3. Unbounded where w is not positive at some corner (the block crosses the horizon).
/// False where w is not positive at any corner: the block is behind the camera, black. With inset 0, over the pixels'
/// whole squares instead of their centres.
///
/// Under a perspective, e may cancel almost entirely, and its rounding is then large relative to it: a pixel's J,
/// rounded otherwise (with or without fused multiply-adds, or in the kernels' float-float), may exceed the one computed
/// here. So each of e, w and det H takes a margin of 2^-40 of its value computed with absolute values, which is largest
/// at a corner too. It is far above their roundings, a few 2^-53 in double and a few 2^-44 in float-float. An affine J
/// has no such difference, and is the same at every pixel: no margin.
inline bool
ofxsGPUTransformBlockJacobianBound(const Matrix3x3& H,
                                   int ya,
                                   int yb,
                                   int xa,
                                   int xb,
                                   OfxsGPUJacobianBound* b,
                                   double inset = 0.5)
{
    const double eps = ofxsFilterIsAffine(H) ? 0. : std::ldexp(1., -40);
    const auto A = [&H](int i, int j) { return std::fabs( H(i, j) ); };
    double n[4] = { 0., 0., 0., 0. };
    double wMin = HUGE_VAL, wMax = 0.;
    int front = 0, corners = 0;
    for (double yc : { (double)ya + inset, (double)yb - inset }) {
        for (double x : { (double)xa + inset, (double)xb - inset }) {
            const double u = H(0,0) * x + H(0,1) * yc + H(0,2);
            const double v = H(1,0) * x + H(1,1) * yc + H(1,2);
            const double w = H(2,0) * x + H(2,1) * yc + H(2,2);
            const double ax = std::fabs(x), ay = std::fabs(yc);
            const double au = A(0,0) * ax + A(0,1) * ay + A(0,2);
            const double av = A(1,0) * ax + A(1,1) * ay + A(1,2);
            const double aw = A(2,0) * ax + A(2,1) * ay + A(2,2);
            ++corners;
            front += (w + eps * aw > 0.) ? 1 : 0;
            const double e[4] = { H(0,0) * w - H(2,0) * u, H(0,1) * w - H(2,1) * u, H(1,0) * w - H(2,0) * v, H(1,1) * w - H(2,1) * v };
            const double ae[4] = { A(0,0) * aw + A(2,0) * au, A(0,1) * aw + A(2,1) * au, A(1,0) * aw + A(2,0) * av, A(1,1) * aw + A(2,1) * av };
            for (int k = 0; k < 4; ++k) {
                n[k] = (std::max)( n[k], std::fabs(e[k]) + eps * ae[k] );
            }
            wMin = (std::min)(wMin, w - eps * aw);
            wMax = (std::max)(wMax, w + eps * aw);
        }
    }
    const double det = std::fabs( H.determinant() );
    const double detMargin = eps * ( A(0,0) * (A(1,1) * A(2,2) + A(1,2) * A(2,1)) + A(0,1) * (A(1,0) * A(2,2) + A(1,2) * A(2,0)) +
                                     A(0,2) * (A(1,0) * A(2,1) + A(1,1) * A(2,0)) );
    const bool bounded = (front == corners) && (wMin > 0.);
    for (int k = 0; k < 4; ++k) {
        b->J[k] = bounded ? n[k] / (wMin * wMin) : HUGE_VAL;
    }
    b->det[0] = bounded ? (std::max)(det - detMargin, 0.) / (wMax * wMax * wMax) : 0.;
    b->det[1] = bounded ? (det + detMargin) / (wMin * wMin * wMin) : HUGE_VAL;

    return front > 0;
}

/// The bounds b over the pixels [xa, xb) of the output row y (ofxsGPUTransformBlockJacobianBound of that row)
inline bool
ofxsGPUTransformRowJacobianBound(const Matrix3x3& H,
                                 int y,
                                 int xa,
                                 int xb,
                                 OfxsGPUJacobianBound* b)
{
    return ofxsGPUTransformBlockJacobianBound(H, y, y + 1, xa, xb, b);
}

/// The taps of one pixel of the rows [ya, yb) over [xa, xb), at most, and its serial taps: ofxsGPUTransformPixelTaps at
/// the block's bounds, 1 behind the camera. Under a perspective, Box integrates the box of the pixel's projected corners
/// (ofxsGPUCornersBox), half a pixel nearer to the horizon than its centre, where w may be thousands of times smaller:
/// its serial taps are those of the bounds over the pixels' whole squares.
inline double
ofxsGPUTransformBlockPixelTaps(const OfxsGPUTransformParams& p,
                               FilterDownscaleEnum path,
                               const Matrix3x3& H,
                               int ya,
                               int yb,
                               int xa,
                               int xb,
                               double* serialTaps = nullptr)
{
    OfxsGPUJacobianBound b;
    if (serialTaps) {
        *serialTaps = 1.;
    }

    if ( !ofxsGPUTransformBlockJacobianBound(H, ya, yb, xa, xb, &b) ) {
        return 1.;
    }
    const double taps = ofxsGPUTransformPixelTaps(p, path, b, serialTaps);
    if ( serialTaps && (p.filter == eFilterBox) && !ofxsFilterIsAffine(H) ) {
        ofxsGPUTransformBlockJacobianBound(H, ya, yb, xa, xb, &b, 0.);
        ofxsGPUTransformPixelTaps(p, path, b, serialTaps);
    }

    return taps;
}

/// The taps of one pixel of the row y over [xa, xb), at most (ofxsGPUTransformBlockPixelTaps of that row)
inline double
ofxsGPUTransformRowPixelTaps(const OfxsGPUTransformParams& p,
                             FilterDownscaleEnum path,
                             const Matrix3x3& H,
                             int y,
                             int xa,
                             int xb,
                             double* serialTaps = nullptr)
{
    return ofxsGPUTransformBlockPixelTaps(p, path, H, y, y + 1, xa, xb, serialTaps);
}

/// The bands of window for the taps of one of its pixels on row y, rowTaps(y): runs of whole rows, from the bottom,
/// each reading at most budget taps and holding at most maxPixels pixels, and a row that alone exceeds either in
/// pieces from the left (ofxsGPUTransformBands). False, the cost cap, where one pixel alone exceeds budget.
template <class RowTaps>
inline bool
ofxsGPUTransformBandsOf(const OfxRectI& window,
                        double budget,
                        double maxPixels,
                        RowTaps rowTaps,
                        std::vector<OfxRectI>* bands)
{
    bands->clear();
    if ( (window.x2 <= window.x1) || (window.y2 <= window.y1) ) {
        return true;
    }
    const double width = (double)window.x2 - window.x1;
    OfxRectI band = { window.x1, window.y1, window.x2, window.y1 }; // the rows not launched yet
    double bandTaps = 0.;
    for (int y = window.y1; y < window.y2; ++y) {
        const double pixel = rowTaps(y);
        if ( !(pixel <= budget) ) {
            bands->clear();

            return false;
        }
        const double row = pixel * width;
        const double bandPixels = ( (double)band.y2 - band.y1 + 1. ) * width;
        if ( (row <= budget) && (bandTaps + row <= budget) && (bandPixels <= maxPixels) ) {
            band.y2 = y + 1;
            bandTaps += row;
            continue;
        }
        if (band.y2 > band.y1) {
            bands->push_back(band);
        }
        if ( (row <= budget) && (width <= maxPixels) ) {
            band = { window.x1, y, window.x2, y + 1 };
            bandTaps = row;
            continue;
        }
        // as many pixels per piece as fit at the row's bound, at least one
        const int n = (int)(std::max)( 1., std::floor( (std::min)(budget / pixel, maxPixels) ) );
        for (int x = window.x1; x < window.x2; x += n) {
            bands->push_back( { x, y, (int)(std::min)( (long long)x + n, (long long)window.x2 ), y + 1 } );
        }
        band = { window.x1, y + 1, window.x2, y + 1 };
        bandTaps = 0.;
    }
    if (band.y2 > band.y1) {
        bands->push_back(band);
    }

    return true;
}

/// Splits window into the bands that the kernel path (as ofxsGPUTransformPixelTaps takes it) is launched over, one by
/// one, each followed by GPURender::endGroup() (doc/gpu-filters.md, Section 7.3), so that each reads at most budget
/// taps at the rows' bounds of ofxsGPUTransformRowPixelTaps: runs of whole rows, from the bottom, and a row that alone
/// exceeds budget in pieces from the left. The bands cover window once, in that order, each launched with p as it is:
/// its origin keeps the positions of the whole window's launch, so that the output doesn't depend on the split. False,
/// the cost cap, where one pixel alone exceeds budget, or its serial taps maxSerialTaps, which no split shortens: the
/// render then returns kOfxStatGPURenderFailed before any GPU work, for the CPU to render it.
inline bool
ofxsGPUTransformBands(const OfxsGPUTransformParams& p,
                      FilterDownscaleEnum path,
                      const Matrix3x3& H,
                      const OfxRectI& window,
                      double budget,
                      std::vector<OfxRectI>* bands,
                      double maxSerialTaps = kOfxsGPULaunchSerialTaps)
{
    assert( (path == eFilterDownscaleNone) || ( (int)path == p.downscale ) );
    bool serialFits = true;
    const bool fits = ofxsGPUTransformBandsOf(window, budget, HUGE_VAL, [&](int y) {
        double serialTaps = 0.;
        const double taps = ofxsGPUTransformRowPixelTaps(p, path, H, y, window.x1, window.x2, &serialTaps);
        serialFits = serialFits && (serialTaps <= maxSerialTaps);

        return taps;
    }, bands);
    if (!serialFits) {
        bands->clear();
    }

    return fits && serialFits;
}

/// The most pixels of a band of the motion blur launched in several batches: its state takes 96 bytes per pixel
/// (OFXS_GPU_MB_PLANES planes of 4 floats), 96 MB at most
constexpr double kOfxsGPUMotionBlurBandPixels = 1048576.; // 2^20
/// The fewest pixels of a band of the motion blur that the batch leaves, where the budget allows it: enough work items
/// to fill a GPU (an NVIDIA A10G runs 80 x 1536 = 122,880 threads at once; a band runs in its own group of launches)
constexpr double kOfxsGPUMotionBlurMinBandPixels = 65536.; // 2^16
/// The rows of a block over which ofxsGPUTransformMotionBlurBands bounds the taps of a sample under a perspective
constexpr int kOfxsGPUMotionBlurRowBlock = 32;

/// The launches of the motion blur (ofxsGPUTransformMotionBlurNone and the other paths', doc/gpu-filters.md, Section
/// 7.3) over window, for the n inverse transforms H of its samples, at most samples per pixel, with the path (as
/// ofxsGPUTransformPixelTaps takes it). Each row's count of one sample's taps is the largest over the transforms of
/// ofxsGPUTransformBlockPixelTaps, over blocks of kOfxsGPUMotionBlurRowBlock rows (one bound per transform for an
/// affine one): *batch, the samples per pixel of each launch, is the most that leaves bands of at least
/// kOfxsGPUMotionBlurMinBandPixels pixels (or the window) within budget, and the serial taps of a pixel's batch within
/// maxSerialTaps (which only windows of fewer than 480 pixels reach, kOfxsGPULaunchTapBudget /
/// kOfxsGPULaunchSerialTaps), at least 1, at most samples; the bands are each launched batch after batch, and hold at most
/// kOfxsGPUMotionBlurBandPixels pixels where a pixel takes more than one batch. False, the cost cap, where one sample of
/// one pixel exceeds budget, or its serial taps maxSerialTaps.
inline bool
ofxsGPUTransformMotionBlurBands(const OfxsGPUTransformParams& p,
                                FilterDownscaleEnum path,
                                const Matrix3x3* H,
                                std::size_t n,
                                const OfxRectI& window,
                                int samples,
                                double budget,
                                int* batch,
                                std::vector<OfxRectI>* bands,
                                double maxSerialTaps = kOfxsGPULaunchSerialTaps)
{
    bands->clear();
    *batch = 0;
    if ( (window.x2 <= window.x1) || (window.y2 <= window.y1) || (n == 0) || (samples <= 0) ) {
        return true;
    }
    // each row's largest count of one sample's taps, over its block of rows; an affine transform's is the same on
    // every row
    const int height = window.y2 - window.y1;
    std::vector<double> rows( (std::size_t)height, 0. );
    double serialTaps = 0.; // of one sample, the most of all
    for (std::size_t t = 0; t < n; ++t) {
        const bool affine = (H[t](2,0) == 0.) && (H[t](2,1) == 0.);
        const int block = affine ? height : kOfxsGPUMotionBlurRowBlock;
        for (int ya = window.y1; ya < window.y2; ya += block) {
            const int yb = (int)(std::min)( (long long)ya + block, (long long)window.y2 );
            double blockSerial = 0.;
            const double taps = ofxsGPUTransformBlockPixelTaps(p, path, H[t], ya, affine ? ya + 1 : yb, window.x1, window.x2,
                                                               &blockSerial);
            serialTaps = (blockSerial <= serialTaps) ? serialTaps : blockSerial;
            for (int y = ya; y < yb; ++y) {
                double& r = rows[(std::size_t)(y - window.y1)];
                r = (taps <= r) ? r : taps; // NaN as +inf
            }
        }
    }
    double pixel = 0.;
    for (double r : rows) {
        pixel = (r <= pixel) ? pixel : r;
    }
    if ( !(pixel <= budget) || !(serialTaps <= maxSerialTaps) ) {
        return false;
    }
    const double minBand = (std::min)( kOfxsGPUMotionBlurMinBandPixels, (double)(window.x2 - window.x1) * height );
    const double most = (std::min)(budget / (pixel * minBand), maxSerialTaps / serialTaps);
    *batch = (int)(std::min)( (double)samples, (std::max)( 1., std::floor(most) ) );
    const double k = (double)*batch;

    return ofxsGPUTransformBandsOf(window, budget, (*batch < samples) ? kOfxsGPUMotionBlurBandPixels : HUGE_VAL, [&](int y) {
        return rows[(std::size_t)(y - window.y1)] * k;
    }, bands);
}

/// The transforms of the motion blur's table (buffer 3 of the motion blur's kernels): each of the n inverse transforms
/// H for the kernels whose offsets are from the output pixel (originX, originY), and with a path other than None, its
/// antialiased edge (ofxsGPUTransformMatrixEdgeSet) on the source's rod, as renderRowsMotionBlur takes it per sample
inline std::vector<OfxsGPUTransformMatrix>
ofxsGPUTransformMotionBlurTable(const Matrix3x3* H,
                                std::size_t n,
                                int originX,
                                int originY,
                                const OfxRectI& rod,
                                FilterEnum filter,
                                FilterDownscaleEnum path,
                                bool grows,
                                bool blackOutside)
{
    std::vector<OfxsGPUTransformMatrix> table(n);
    for (std::size_t i = 0; i < n; ++i) {
        ofxsGPUTransformMatrixSet(table[i], H[i], originX, originY);
        if (path != eFilterDownscaleNone) {
            ofxsGPUTransformMatrixEdgeSet(table[i], H[i], rod, filter, path, grows, blackOutside);
        }
    }

    return table;
}

/// The motion blur's fields of mb (ofxsGPUMotionBlurPixel) but its window, launch and state: the samples' fields t
/// (ofxsGPUTransformParamsSet, and with a path other than None ofxsGPUTransformDownscaleSet), the n transforms, the
/// counts and the seed of Motion Blur motionblur (renderRowsMotionBlur's N_max, N_min and target error), the path,
/// and Bilinear and Cubic's samples without their limit on the paths where the CPU takes them so (its _sampleRow); the
/// caller sets the batch (ofxsGPUTransformMotionBlurBands). Returns the samples per pixel at most, max(N_max, N_min).
inline int
ofxsGPUTransformMotionBlurSet(OfxsGPUMotionBlurParams& mb,
                              const OfxsGPUTransformParams& t,
                              std::size_t n,
                              double motionblur,
                              FilterDownscaleEnum path)
{
    std::memset( &mb, 0, sizeof(mb) );
    mb.t = t;
    mb.matrices = (int)n;
    mb.maxIt = (int)(motionblur * 40);
    mb.minIt = (std::max)(13, mb.maxIt / 3);
    mb.seed = (int)(unsigned int)(0x10000 * motionblur);
    // the CPU's maxErr2 for normalized samples, (Motion Blur / 1000)^2, times 2^-12 (the scale of the kernel's sums)
    const double maxErr = motionblur / 1000.;
    ofxsGPUSplitDouble( maxErr * maxErr * (1. / 4096.), mb.maxErr2 );
    mb.path = (path == eFilterDownscaleNone) ? OFXS_GPU_DOWNSCALE_NONE : (int)path;
    mb.plain = ( ( (t.filter == (int)eFilterBilinear) || (t.filter == (int)eFilterCubic) ) &&
                 ( (path == eFilterDownscaleNone) || (path == eFilterDownscaleSupersampling) ) ) ? 1 : 0;

    return (std::max)(mb.maxIt, mb.minIt);
}
} // namespace OFX

#endif // openfx_supportext_ofxsGPUTransform_h
