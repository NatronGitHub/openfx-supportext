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
 * OFX Transform plugin.
 */

#ifndef MISC_TRANSFORMPROCESSOR_H
#define MISC_TRANSFORMPROCESSOR_H

#include <algorithm>
#include <atomic>
#include <climits>
#include <cmath>
#include <cstdint> // std::uint32_t
#include <limits>
#include <optional>
#include <type_traits>
#include <vector>

#include "ofxsProcessing.H"
#include "ofxsMatrix2D.h"
#include "ofxsFilter.h"
#include "ofxsMaskMix.h"
#include "ofxsRGBAProcessing.h"
#include "ofxsMacros.h"

// constants for the motion blur algorithm (may depend on _motionblur)
#define kTransform3x3ProcessorMotionBlurMaxError (_motionblur * maxValue / 1000.)
#define kTransform3x3ProcessorMotionBlurMinIterations ( (std::max)( 13, (int)(kTransform3x3ProcessorMotionBlurMaxIterations / 3) ) )
#define kTransform3x3ProcessorMotionBlurMaxIterations ( (int)(_motionblur * 40) )

namespace OFX {
class Transform3x3ProcessorBase
    : public OFX::ImageProcessor
{
protected:
    const OFX::Image *_srcImg;
    const OFX::Image *_maskImg;
    // NON-GENERIC PARAMETERS:
    const OFX::Matrix3x3* _invtransform; // the set of transforms to sample from (in PIXEL coords)
    const double* _invtransformalpha; // blending factor for each transform, or NULL for uniform blending
    size_t _invtransformsize;
    // GENERIC PARAMETERS:
    bool _blackOutside;
    double _motionblur; // quality of the motion blur. 0 means disabled
    bool _domask;
    double _mix;
    bool _maskInvert;
    bool _maskFringe; // apply the effect only at the edge of the mask (ofxsMaskFringe)
    MaskClampEnum _maskClamp; // clamp the weight of the mask (ofxsMaskClampedWeight)
    OfxsProcessChannels _process; // the channels to transform; the others are the source's (masked plug-ins)
    FilterDownscaleEnum _downscale; // Downscale Filtering
    bool _prefilter; // prefilter when scaling down, instead of supersampling (_downscale is not Off)
    const FilterEnum _filter; // the filter of the render
    const bool _clamp; // the plug-in's Clamp
    bool _extendEdges; // Extend Edges: each output row repeats the ends of its span of the source (setExtendEdges)
    OfxRectD _extendEdgesSource; // the source RoD, in source pixel coordinates
    double _extendEdgesPixelsX; // source pixels per full-resolution source pixel in x (render scale)
    double _extendEdgesPixelsY; // source pixels per full-resolution source pixel in y (render scale and field)

public:

    Transform3x3ProcessorBase(OFX::ImageEffect &instance,
                              FilterEnum filter,
                              bool clamp)
        : OFX::ImageProcessor(instance)
        , _srcImg(NULL)
        , _maskImg(NULL)
        , _invtransform()
        , _invtransformalpha(NULL)
        , _invtransformsize(0)
        , _blackOutside(false)
        , _motionblur(0.)
        , _domask(false)
        , _mix(1.0)
        , _maskInvert(false)
        , _maskFringe(false)
        , _maskClamp(MaskClampEnum::eMaskClampNone)
        , _process{true, true, true, true}
        , _downscale(eFilterDownscaleOff)
        , _prefilter(false)
        , _filter(filter)
        , _clamp(clamp)
        , _extendEdges(false)
        , _extendEdgesSource{0., 0., 0., 0.}
        , _extendEdgesPixelsX(1.)
        , _extendEdgesPixelsY(1.)
    {
    }

    // Extend Edges (Transform3x3Plugin), when the render has one transform (no motion blur, or a transform that doesn't
    // move over the shutter): on each output row, the span of the source is the output pixels whose square meets the
    // source (the source RoD, in the source pixel coordinates of the inverse transform) widened by the margin of
    // transform3x3ExtendMarginVector: transform3x3ExtendMargin, in full-resolution source pixels times pixelsX or
    // pixelsY, across the source edges that the output rows cross at a shallow angle (transform3x3ExtendAcrossX). The
    // pixels of the row beyond the span are rendered as one of its ends, then mixed and masked where they are: in front
    // of the camera the end on their side, behind it the end on the other side (the reference host's; w is affine along
    // a row, so the pixels behind the camera are all beyond one end, and their source points come from beyond the
    // other). The span, the rows without one, and the points at infinity are unchanged. An empty source, or an inverse
    // transform without an inverse (a degenerate CornerPin), changes nothing.
    void setExtendEdges(const OfxRectD& source,
                        double pixelsX,
                        double pixelsY)
    {
        _extendEdges = (source.x1 < source.x2) && (source.y1 < source.y2);
        _extendEdgesSource = source;
        _extendEdgesPixelsX = pixelsX;
        _extendEdgesPixelsY = pixelsY;
    }

    /** @brief set the src image */
    void setSrcImg(const OFX::Image *v)
    {
        _srcImg = v;
    }

    /** @brief set the optional mask image */
    void setMaskImg(const OFX::Image *v,
                    bool maskInvert,
                    bool maskFringe = false,
                    MaskClampEnum maskClamp = MaskClampEnum::eMaskClampNone)
    {
        _maskImg = v; _maskInvert = maskInvert; _maskFringe = maskFringe; _maskClamp = maskClamp;
    }

    // Are we masking. We can't derive this from the mask image being set as NULL is a valid value for an input image
    void doMasking(bool v)
    {
        _domask = v;
    }

    // the channels to transform (a masked plug-in's channel selector): the others are copied from the
    // source pixel under the output pixel
    void setProcessChannels(const OfxsProcessChannels& v)
    {
        _process = v;
    }

    // Downscale Filtering (default Off: supersampling): Exact prefilters every transform per pixel
    // (ofxsFilterInterpolate2DPrefilter), Feline with EWA by Feline (ofxsFilterInterpolate2DFeline); both in
    // two passes for the separable transforms (renderPrefiltered)
    void setDownscale(FilterDownscaleEnum v)
    {
        _downscale = v;
        _prefilter = (v != eFilterDownscaleOff) && (v != eFilterDownscaleRows);
    }

    void setValues(const OFX::Matrix3x3* invtransform, //!< non-generic - must be in PIXEL coords
                   double* invtransformalpha,
                   size_t invtransformsize,
                   // all generic parameters below
                   bool blackOutside, //!< generic
                   double motionblur,
                   double mix)          //!< generic
    {
        // NON-GENERIC
        assert(invtransform);
        _invtransform = invtransform;
        _invtransformalpha = invtransformalpha;
        _invtransformsize = invtransformsize;
        // GENERIC
        _blackOutside = blackOutside;
        _motionblur = motionblur;
        _mix = mix;
    }
};


// The seed-th element of the van der Corput sequence in base 2
// (http://en.wikipedia.org/wiki/Van_der_Corput_sequence): the bits of seed mirrored about the binary point,
// sum_k bit_k 2^-(k+1). Every term is a power of 2 and there are at most 32 of them, so the sum of the digits
// one by one was exact in double: the bits reversed, times 2^-32, is the same value, without a loop per bit.
inline double
ofxsTransform3x3VanDerCorput2(std::uint32_t seed)
{
    seed = ( (seed >> 1) & 0x55555555u ) | ( (seed & 0x55555555u) << 1 );
    seed = ( (seed >> 2) & 0x33333333u ) | ( (seed & 0x33333333u) << 2 );
    seed = ( (seed >> 4) & 0x0F0F0F0Fu ) | ( (seed & 0x0F0F0F0Fu) << 4 );
    seed = ( (seed >> 8) & 0x00FF00FFu ) | ( (seed & 0x00FF00FFu) << 8 );
    seed = (seed >> 16) | (seed << 16);

    return seed * (1. / 4294967296.);
}

// What the interpolation of a render reads, the same for all its rows (transform3x3InterpolateRow)
struct Transform3x3Sampling
{
    const OFX::Image* srcImg; // NULL: every output pixel is 0
    OfxRectI srcBounds;
    bool blackOutside;
    bool prefilter; // ofxsFilterInterpolate2DPrefilter, else ofxsFilterInterpolate2DSuper
    bool clamp; // the plug-in's Clamp, used if the filter's kernel has negative weights (ofxsFilterUsesClamp)
    bool feline = false; // with prefilter: Feline (ofxsFilterInterpolate2DFeline) instead
    OfxsFilterFelineGaussCache* felineCache = NULL; // Feline's Gaussian, kept by the caller (one per thread), or NULL
    bool rows = false; // along the rows of the output (ofxsFilterInterpolate2DRows) instead of all the above
};

// The interpolation of transform3x3InterpolateRow at the source position (fx, fy), with the derivatives J
template <class PIX, int nComponents, FilterEnum filter, bool clamp>
void
transform3x3Interpolate(const Transform3x3Sampling& s,
                        double fx,
                        double fy,
                        const double J[4],
                        float* pix)
{
    if (s.rows) {
        ofxsFilterInterpolate2DRows<PIX, nComponents, filter, clamp>(fx, fy, J[0], J[1], J[2], J[3], s.srcImg, s.blackOutside, pix);
    } else if constexpr (filter == eFilterImpulse) {
        ofxsFilterInterpolate2D<PIX, nComponents, filter, clamp>(fx, fy, s.srcImg, s.blackOutside, pix);
    } else if (s.prefilter && s.feline) {
        ofxsFilterInterpolate2DFeline<PIX, nComponents, filter, clamp>(fx, fy, J[0], J[1], J[2], J[3], s.srcImg, s.blackOutside, pix, s.felineCache);
    } else if (s.prefilter) {
        ofxsFilterInterpolate2DPrefilter<PIX, nComponents, filter, clamp>(fx, fy, J[0], J[1], J[2], J[3], s.srcImg, s.blackOutside, pix);
    } else {
        ofxsFilterInterpolate2DSuper<PIX, nComponents, filter, clamp>(fx, fy, J[0], J[1], J[2], J[3], s.srcImg, s.blackOutside, pix);
    }
}

// The kernel of Transform3x3Processor: the source pixels of the output pixels [x1, x2) of row y for the
// inverse transform H (in pixel coordinates), nComponents floats each in pixels. Templated on the filter, so
// that the compiler optimizes the interpolation of each filter; Clamp is chosen per pixel (it doesn't change
// the loops, only which interpolation is called), and the Clamp variant is only instantiated for the filters
// whose kernel has negative weights.
template <class PIX, int nComponents, FilterEnum filter>
void
transform3x3InterpolateRow(const Transform3x3Sampling& s,
                           const OFX::Matrix3x3& H,
                           int y,
                           int x1,
                           int x2,
                           float* pixels)
{
    // Rows keeps the derivatives outside the source too: its widened filters reach the image from there
    static constexpr OfxRectI anywhere = {INT_MIN, INT_MIN, INT_MAX, INT_MAX};
    const OfxRectI& jacobianBounds = s.rows ? anywhere : s.srcBounds;
    const bool jacobianBlackOutside = !s.rows && s.blackOutside;
    // Rows with Black Outside: black beyond the output pixels that overlap the image of the source grown by one
    // source pixel (ofxsFilterRowsOutputBox)
    OfxRectI box;
    const bool cut = s.rows && s.blackOutside && s.srcImg && ofxsFilterRowsOutputBox(H, s.srcImg->getRegionOfDefinition(), &box);
    const bool rowOutside = cut && ( (y < box.y1) || (y >= box.y2) );
    for (int x = x1; x < x2; ++x, pixels += nComponents) {
        double fx, fy, J[4];
        if ( !s.srcImg || rowOutside || ( cut && ( (x < box.x1) || (x >= box.x2) ) ) ||
             !ofxsFilterTransformPixel(H, x, y, jacobianBounds, jacobianBlackOutside, &fx, &fy, J) ) {
            // the back-transformed point is at infinity (==0) or behind the camera (<0), or Rows' black
            for (int c = 0; c < nComponents; ++c) {
                pixels[c] = 0;
            }
        } else if constexpr ( ofxsFilterUsesClamp(filter) ) {
            if (s.clamp) {
                transform3x3Interpolate<PIX, nComponents, filter, true>(s, fx, fy, J, pixels);
            } else {
                transform3x3Interpolate<PIX, nComponents, filter, false>(s, fx, fy, J, pixels);
            }
        } else {
            transform3x3Interpolate<PIX, nComponents, filter, false>(s, fx, fy, J, pixels);
        }
    }
}

// The filters whose interpolation at a source pixel centre (dx = dy = 0 in ofxsFilterInterpolate2D) gives
// that pixel, bit for bit, if the samples it reads are finite and none is -0: I = Ic + 0 * (...), the
// neighbours' weights are exactly 0 (#313; for the sinc-based filters since #317, see ofxsFilterSinc). Not the
// smoothing filters (Mitchell, Parzen, Notch average the centre with its neighbours), nor Box (an area).
constexpr bool
transform3x3FilterCopiesPixels(FilterEnum filter)
{
    return filter == eFilterImpulse || filter == eFilterBilinear || filter == eFilterCubic || filter == eFilterKeys ||
           filter == eFilterSimon || filter == eFilterRifman || filter == eFilterLanczos4 || filter == eFilterLanczos6 ||
           filter == eFilterSinc4;
}

// The taps of ofxsFilterInterpolate2D around the tap c of a source position, c - before ... c + after
// (Impulse: c only)
constexpr int
transform3x3TapsBefore(FilterEnum filter)
{
    return (filter == eFilterImpulse) ? 0 :
           ( (filter == eFilterLanczos4) || (filter == eFilterLanczos6) || (filter == eFilterSinc4) ) ? ofxsFilterSincRadius(filter) - 1 : 1;
}

constexpr int
transform3x3TapsAfter(FilterEnum filter)
{
    return (filter == eFilterImpulse) ? 0 :
           ( (filter == eFilterLanczos4) || (filter == eFilterLanczos6) || (filter == eFilterSinc4) ) ? ofxsFilterSincRadius(filter) : 2;
}

// An inverse transform that maps every output pixel centre to a source pixel centre: an integer translation,
// a quarter turn or a flip, or a combination, at scale 1. The source pixel of the output pixel (x, y) is
// (xx x + xy y + x0, yx x + yy y + y0).
struct Transform3x3PixelMap
{
    int xx, xy, yx, yy;
    long long x0, y0;
};

// The pixel map of the inverse transform H (in pixel coordinates), if it is one. Then the source position of
// ofxsFilterTransformPixel, fx = H(0,0) (x + 0.5) + H(0,1) (y + 0.5) + H(0,2) (and fy), is exact in double:
// every term is a multiple of 0.5, smaller than 2^52.
inline bool
transform3x3PixelMapOf(const OFX::Matrix3x3& H,
                       Transform3x3PixelMap* m)
{
    const bool aligned = ofxsFilterIsAxisAligned(H) && (std::abs( H(0,0) ) == 1.) && (std::abs( H(1,1) ) == 1.);
    const bool swapped = ofxsFilterIsAxisSwapped(H) && (std::abs( H(0,1) ) == 1.) && (std::abs( H(1,0) ) == 1.);
    if ( (!aligned && !swapped) || (H(2,2) != 1.) ) {
        return false;
    }
    // fx - 0.5 = H(0,0) x + H(0,1) y + x0, an integer, and fy likewise
    const double x0 = ( H(0,0) + H(0,1) ) * 0.5 + H(0,2) - 0.5;
    const double y0 = ( H(1,0) + H(1,1) ) * 0.5 + H(1,2) - 0.5;
    if ( !(std::abs(x0) < 1e9) || !(std::abs(y0) < 1e9) || (x0 != std::floor(x0)) || (y0 != std::floor(y0)) ) {
        return false;
    }
    *m = Transform3x3PixelMap{ (int)H(0,0), (int)H(0,1), (int)H(1,0), (int)H(1,1), (long long)x0, (long long)y0 };

    return true;
}

// True if a sample of img in rect, clamped to its bounds, is -0, NaN or +-inf, where the interpolation of
// transform3x3FilterCopiesPixels differs from the source pixel (-0 + 0 is +0, 0 * inf is NaN). Only floats
// have them.
template <class PIX, int nComponents>
bool
transform3x3HasSpecialSamples(const OFX::Image* img,
                              const OfxRectI& rect)
{
    if constexpr (!std::is_floating_point<PIX>::value) {
        unused(img);
        unused(rect);

        return false;
    } else {
        const OfxRectI& b = img->getBounds();
        if ( (b.x1 >= b.x2) || (b.y1 >= b.y2) ) {
            return false;
        }
        const int x1 = (std::max)( b.x1, (std::min)(rect.x1, b.x2 - 1) );
        const int x2 = (std::max)( b.x1, (std::min)(rect.x2 - 1, b.x2 - 1) ) + 1;
        const int y1 = (std::max)( b.y1, (std::min)(rect.y1, b.y2 - 1) );
        const int y2 = (std::max)( b.y1, (std::min)(rect.y2 - 1, b.y2 - 1) ) + 1;
        for (int y = y1; y < y2; ++y) {
            const PIX* p = (const PIX*)img->getPixelAddress(x1, y);
            for (int i = 0; i < (x2 - x1) * nComponents; ++i) {
                if ( !std::isfinite(p[i]) || ( (p[i] == 0) && std::signbit(p[i]) ) ) {
                    return true;
                }
            }
        }

        return false;
    }
}

// One axis of ofxsFilterInterpolate2D (keep in step with it, see its comment; the sinc-based filters share
// ofxsFilterSincAxis with it) at a source position (fx or fy):
// its taps (clamped to the bounds without Black Outside), the position d between them, and the weights of the
// sinc-based filters. At most 6 taps (Lanczos6).
struct Transform3x3Axis
{
    int tap[6];
    double d;
    double w[6];
};

// The axis computations of a filter, Bilinear to Sinc4 (not Impulse and Box), as ofxsFilterInterpolate2D does
// them: n taps
template <FilterEnum filter>
struct Transform3x3AxisOf
{
    static constexpr bool sinc = (filter == eFilterLanczos4) || (filter == eFilterLanczos6) || (filter == eFilterSinc4);
    static constexpr int n = sinc ? 2 * ofxsFilterSincRadius(filter) : ( (filter == eFilterBilinear) || (filter == eFilterCubic) ) ? 2 : 4;

    // the axis at the source position f, on an axis of the bounds [lo, hi)
    static void make(double f,
                     int lo,
                     int hi,
                     bool blackOutside,
                     Transform3x3Axis* a)
    {
        if constexpr (sinc) {
            a->d = ofxsFilterSincAxis<filter>(f, lo, hi, blackOutside, a->tap, a->w);
        } else {
            const int c = ofxsFloorToPixel(f - 0.5);
            // the taps c (-1) ... c + 1 (+2), each clamped, and d from the clamped c
            for (int k = 0; k < n; ++k) {
                a->tap[k] = c + k - (n == 4 ? 1 : 0);
                if (!blackOutside) {
                    a->tap[k] = (std::max)( lo, (std::min)(a->tap[k], hi - 1) );
                }
            }
            a->d = (std::max)( 0., (std::min)(f - 0.5 - a->tap[n == 4 ? 1 : 0], 1.) );
        }
    }

    // the interpolation of the samples v at the taps of a (clamp: the plug-in's Clamp, for the filters that use
    // it)
    static double interpolate(const Transform3x3Axis& a,
                              const double* v,
                              bool clamp)
    {
        const double d = a.d;
        if constexpr (filter == eFilterBilinear) {
            return ofxsFilterLinear(v[0], v[1], d);
        } else if constexpr (filter == eFilterCubic) {
            return ofxsFilterCubic(v[0], v[1], d, clamp);
        } else if constexpr (filter == eFilterKeys) {
            return ofxsFilterKeys(v[0], v[1], v[2], v[3], d, clamp);
        } else if constexpr (filter == eFilterSimon) {
            return ofxsFilterSimon(v[0], v[1], v[2], v[3], d, clamp);
        } else if constexpr (filter == eFilterRifman) {
            return ofxsFilterRifman(v[0], v[1], v[2], v[3], d, clamp);
        } else if constexpr (filter == eFilterMitchell) {
            return ofxsFilterMitchell(v[0], v[1], v[2], v[3], d, clamp);
        } else if constexpr (filter == eFilterParzen) {
            return ofxsFilterParzen(v[0], v[1], v[2], v[3], d, false);
        } else if constexpr (filter == eFilterNotch) {
            return ofxsFilterNotch(v[0], v[1], v[2], v[3], d, false);
        } else {
            constexpr int R = ofxsFilterSincRadius(filter);
            double I = 0.;
            for (int k = 0; k < n; ++k) {
                I += a.w[k] * v[k];
            }
            if (clamp) {
                I = ofxsFilterClampVal(I, v[R - 1], v[R]);
            }

            return I;
        }
    }
};

// The per-filter steps of transform3x3RenderTwoPass, which the render calls through pointers, once per line
// (transform3x3TwoPassRowsOf): one render per depth and component count, the filter chosen at run time. The
// interpolations are indexed by Clamp ([1]: clamped), a template argument of the steps, so that the
// per-value interpolation has no Clamp test (#328).
template <class PIX, int nComponents>
struct Transform3x3TwoPassRows
{
    int taps; // the taps of an axis (0: no two-pass render, Impulse and Box)
    bool clamps; // the filter uses Clamp (ofxsFilterUsesClamp)
    // the axes of the n source positions f, on an axis of the bounds [lo, hi)
    void (*axes)(const double* f, int n, int lo, int hi, bool blackOutside, Transform3x3Axis* a);
    // out[k * nComponents + c], k < n: the interpolation along x at a[k] of the source row (its pixels from x1, or
    // NULL outside the bounds; 0 outside [x1, x2))
    void (*across[2])(const PIX* row, int x1, int x2, const Transform3x3Axis* a, int n, double* out);
    // out[r * nComponents + c], r < rows: across at a of the source rows row, row + rowBytes, ... (inside the
    // bounds): one call per output row in the swapped path, instead of one per source row (#323)
    void (*acrossRows[2])(const PIX* row, std::ptrdiff_t rowBytes, int rows, int x1, int x2, const Transform3x3Axis& a, double* out);
    // pixels[x * nComponents + c], x < n: the interpolation along y at a of the rows h[0] ... h[taps - 1]
    void (*down[2])(const double* const* h, const Transform3x3Axis& a, int n, float* pixels);
    // pixels[x * nComponents + c], x < n: the interpolation along y at a[x] of the rows v of the source rows
    // [jlo, jhi], and outside them of outside
    void (*gather[2])(const double* v, int jlo, int jhi, double outside, const Transform3x3Axis* a, int n, float* pixels);
};

template <class PIX, int nComponents, FilterEnum filter, bool clamp>
struct Transform3x3TwoPassSteps
{
    typedef Transform3x3AxisOf<filter> Of;

    static void axes(const double* f,
                     int n,
                     int lo,
                     int hi,
                     bool blackOutside,
                     Transform3x3Axis* a)
    {
        for (int k = 0; k < n; ++k) {
            Of::make(f[k], lo, hi, blackOutside, &a[k]);
        }
    }

    static void across(const PIX* row,
                       int x1,
                       int x2,
                       const Transform3x3Axis* a,
                       int n,
                       double* out)
    {
        double v[Of::n];
        for (int k = 0; k < n; ++k) {
            for (int c = 0; c < nComponents; ++c) {
                for (int i = 0; i < Of::n; ++i) {
                    const int t = a[k].tap[i];
                    v[i] = ( row && (x1 <= t) && (t < x2) ) ? (double)row[(size_t)(t - x1) * nComponents + c] : 0.;
                }
                out[(size_t)k * nComponents + c] = Of::interpolate(a[k], v, clamp);
            }
        }
    }

    static void acrossRows(const PIX* row,
                           std::ptrdiff_t rowBytes,
                           int rows,
                           int x1,
                           int x2,
                           const Transform3x3Axis& a,
                           double* out)
    {
        for (int r = 0; r < rows; ++r) {
            across( (const PIX*)( (const char*)row + r * rowBytes ), x1, x2, &a, 1, &out[(size_t)r * nComponents] );
        }
    }

    static void down(const double* const* h,
                     const Transform3x3Axis& a,
                     int n,
                     float* pixels)
    {
        double v[Of::n];
        for (int x = 0; x < n; ++x) {
            for (int c = 0; c < nComponents; ++c) {
                for (int k = 0; k < Of::n; ++k) {
                    v[k] = h[k][(size_t)x * nComponents + c];
                }
                pixels[(size_t)x * nComponents + c] = (float)Of::interpolate(a, v, clamp);
            }
        }
    }

    static void gather(const double* rows,
                       int jlo,
                       int jhi,
                       double outside,
                       const Transform3x3Axis* a,
                       int n,
                       float* pixels)
    {
        double v[Of::n];
        for (int x = 0; x < n; ++x) {
            for (int c = 0; c < nComponents; ++c) {
                for (int k = 0; k < Of::n; ++k) {
                    const int j = a[x].tap[k];
                    v[k] = ( (jlo <= j) && (j <= jhi) ) ? rows[(size_t)(j - jlo) * nComponents + c] : outside;
                }
                pixels[(size_t)x * nComponents + c] = (float)Of::interpolate(a[x], v, clamp);
            }
        }
    }
};

// The steps of a filter (taps 0 for Impulse and Box, which are not interpolations)
template <class PIX, int nComponents, FilterEnum filter>
Transform3x3TwoPassRows<PIX, nComponents>
transform3x3TwoPassRowsOf()
{
    if constexpr ( (filter == eFilterImpulse) || (filter == eFilterBox) ) {
        return Transform3x3TwoPassRows<PIX, nComponents>{ 0, false, NULL, { NULL, NULL }, { NULL, NULL }, { NULL, NULL }, { NULL, NULL } };
    } else {
        typedef Transform3x3TwoPassSteps<PIX, nComponents, filter, false> S;
        // [1], clamped: the clamped steps for the filters that use Clamp; for the others, the same steps as [0],
        // never used (transform3x3RenderTwoPass tests k.clamps)
        typedef Transform3x3TwoPassSteps<PIX, nComponents, filter, ofxsFilterUsesClamp(filter)> Sc;

        return Transform3x3TwoPassRows<PIX, nComponents>{ Transform3x3AxisOf<filter>::n, ofxsFilterUsesClamp(filter), &S::axes,
                                                          { &S::across, &Sc::across }, { &S::acrossRows, &Sc::acrossRows },
                                                          { &S::down, &Sc::down }, { &S::gather, &Sc::gather } };
    }
}

// The render of window for an inverse transform H that is axis-aligned or swaps the axes
// (ofxsFilterPrefilterIsSeparable) and that scales no pixel down, in two passes (#314): each output pixel is
// ofxsFilterInterpolate2D at its source position, which interpolates the source rows along x, then the
// results along y. Here fx depends on one output coordinate and fy on the other, so the interpolations along x
// are shared: per source row, by the output rows that read it (axis-aligned), or per output row, by its
// pixels (axes swapped). The same operations on the same values, so the same result bit for bit. One render
// per depth and component count: the filter's steps (k) are called once per line.
template <class PIX, int nComponents>
void
transform3x3RenderTwoPass(const Transform3x3Sampling& s,
                          const OFX::Matrix3x3& H,
                          const OfxRectI& window,
                          const Transform3x3TwoPassRows<PIX, nComponents>& k,
                          OfxsFilterPrefilterOutput& out)
{
    const int T = k.taps;
    const OfxRectI& b = s.srcImg->getBounds();
    const bool clamp = s.clamp && k.clamps;
    const bool swapped = !ofxsFilterIsAxisAligned(H);
    const OfxRectI anywhere = { INT_MIN, INT_MIN, INT_MAX, INT_MAX }; // fx and fy do not depend on the bounds
    const int W = window.x2 - window.x1;
    double fx, fy, J[4];
    // the source axis of the output columns: x (axis-aligned) or y (swapped)
    std::vector<double> f(W);
    for (int x = window.x1; x < window.x2; ++x) {
        ofxsFilterTransformPixel(H, x, window.y1, anywhere, false, &fx, &fy, J);
        f[x - window.x1] = swapped ? fy : fx;
    }
    std::vector<Transform3x3Axis> cols(W);
    k.axes(f.data(), W, swapped ? b.y1 : b.x1, swapped ? b.y2 : b.x2, s.blackOutside, cols.data());
    // a source row from its first pixel, NULL outside the bounds
    auto srcRow = [&](int j) {
        return ( (b.y1 <= j) && (j < b.y2) ) ? (const PIX*)s.srcImg->getPixelAddress(b.x1, j) : (const PIX*)NULL;
    };
    std::vector<float> pixels( (size_t)W * nComponents );

    if (!swapped) {
        // the interpolations along x of the last source rows, T slots indexed by the row modulo T: the taps of
        // an output row are within T consecutive source rows
        std::vector<double> rows( (size_t)T * W * nComponents );
        long long cached[6];
        for (int i = 0; i < T; ++i) {
            cached[i] = LLONG_MIN;
        }
        for (int y = window.y1; y < window.y2; ++y) {
            if ( out.abort() ) {
                break;
            }
            ofxsFilterTransformPixel(H, window.x1, y, anywhere, false, &fx, &fy, J);
            Transform3x3Axis ay;
            k.axes(&fy, 1, b.y1, b.y2, s.blackOutside, &ay);
            const double* h[6];
            for (int i = 0; i < T; ++i) {
                const int j = ay.tap[i];
                const int slot = (int)( ( (long long)j % T + T ) % T );
                double* hs = &rows[(size_t)slot * W * nComponents];
                if (cached[slot] != j) {
                    k.across[clamp](srcRow(j), b.x1, b.x2, cols.data(), W, hs);
                    cached[slot] = j;
                }
                h[i] = hs;
            }
            k.down[clamp](h, ay, W, pixels.data());
            out.row(y, window.x1, window.x2, pixels.data());
        }
    } else {
        // the source rows that the output columns read, within the bounds (the others are black)
        int jlo = INT_MAX, jhi = INT_MIN;
        for (int x = 0; x < W; ++x) {
            for (int i = 0; i < T; ++i) {
                jlo = (std::min)(jlo, cols[x].tap[i]);
                jhi = (std::max)(jhi, cols[x].tap[i]);
            }
        }
        jlo = (std::max)(jlo, b.y1);
        jhi = (std::min)(jhi, b.y2 - 1);
        std::vector<double> rows( (jhi >= jlo) ? (size_t)(jhi - jlo + 1) * nComponents : 0 );
        for (int y = window.y1; y < window.y2; ++y) {
            if ( out.abort() ) {
                break;
            }
            ofxsFilterTransformPixel(H, window.x1, y, anywhere, false, &fx, &fy, J);
            Transform3x3Axis ax;
            k.axes(&fx, 1, b.x1, b.x2, s.blackOutside, &ax);
            // the interpolation along x of every source row at fx, and of a row outside the bounds (zeros)
            double outside[nComponents];
            k.across[clamp](NULL, b.x1, b.x2, &ax, 1, outside);
            if (jhi >= jlo) {
                k.acrossRows[clamp](srcRow(jlo), s.srcImg->getRowBytes(), jhi - jlo + 1, b.x1, b.x2, ax, rows.data());
            }
            k.gather[clamp](rows.data(), jlo, jhi, outside[0], cols.data(), W, pixels.data());
            out.row(y, window.x1, window.x2, pixels.data());
        }
    }
} // transform3x3RenderTwoPass

// Extend Edges: the margin by which a row's span reaches beyond the source, in full-resolution source pixels (a choice:
// a render at a lower render scale then approximates the full-resolution one), across the source edges that the output
// rows cross at a shallow angle (transform3x3ExtendAcrossX): 0 for the nearest-pixel filters (Impulse, Box), else
// max(R, a + b s), where s is the source pixels per output pixel (transform3x3ExtendScaleDown): R = 2.9, a = 0.8, b = 2
// for Lanczos6, and R = 2.3, a = 1.25, b = 1 for the others.
// Fitted to the reference host's Transform rotated by 30 degrees at the scales 0.4, 0.8 and 2 (s = 2.5, 1.25 and 0.5),
// where its Impulse needs no margin, its Bilinear, Cubic, Keys and Sinc4 the same one, and its Lanczos6 a wider one: the
// margins that fit its samples within an output pixel are 3.5 to 4.75, 2.25 to 2.85 and 2.2 to 2.45 source pixels for
// Cubic, 5.65 to 6, 3.15 to 3.5 and 2.8 to 3 for Lanczos6. These values are fitted; at 10, 30 and 75 degrees the
// reference host's Bilinear and Cubic widen the source by them across the edges that the rows cross at a shallow angle
// (at 75 degrees, its left and right edges: the source's x).
// Not measured: the margin and its axis under a strong perspective, where s and the axis are the ones at the source's
// centre, chosen once for the whole render.
inline double
transform3x3ExtendMargin(FilterEnum filter,
                         double scaleDown)
{
    if ( (filter == eFilterImpulse) || (filter == eFilterBox) ) {
        return 0.;
    }
    const bool wide = (filter == eFilterLanczos6);
    const double R = wide ? 2.9 : 2.3;
    const double a = wide ? 0.8 : 1.25;
    const double b = wide ? 2. : 1.;

    return (std::max)(R, a + b * scaleDown);
}

// Extend Edges: the Jacobian of the inverse transform (output to source pixels) at an output point
struct Transform3x3ExtendJacobian
{
    double dsxdx; // the source x step of an output pixel along the row
    double dsxdy; // the source x step of an output pixel across the rows
    double dsydx; // the source y step of an output pixel along the row
    double dsydy; // the source y step of an output pixel across the rows
};

// Extend Edges: the Jacobian of the inverse transform H at the output point that its inverse F maps the centre of
// source to; none if that point is at infinity or behind the camera
inline std::optional<Transform3x3ExtendJacobian>
transform3x3ExtendJacobian(const OFX::Matrix3x3& H,
                           const OFX::Matrix3x3& F,
                           const OfxRectD& source)
{
    const OFX::Point3D c = F * OFX::Point3D( (source.x1 + source.x2) * 0.5, (source.y1 + source.y2) * 0.5, 1. );
    if ( !(c.z > 0.) ) {
        return std::nullopt;
    }
    // the Jacobian of p -> (H0 . p / H2 . p, H1 . p / H2 . p) at p = (c.x / c.z, c.y / c.z, 1)
    const OFX::Point3D t = H * OFX::Point3D(c.x / c.z, c.y / c.z, 1.);
    if ( !(t.z > 0.) ) {
        return std::nullopt;
    }
    const double u = t.x / t.z, v = t.y / t.z;

    return Transform3x3ExtendJacobian{ ( H(0,0) - H(2,0) * u ) / t.z, ( H(0,1) - H(2,1) * u ) / t.z,
                                       ( H(1,0) - H(2,0) * v ) / t.z, ( H(1,1) - H(2,1) * v ) / t.z };
}

// Extend Edges: the source pixels per output pixel of the Jacobian J, the square root of its determinant; 1 if
// undefined
inline double
transform3x3ExtendScaleDown(const Transform3x3ExtendJacobian& J)
{
    const double s = std::sqrt( std::abs(J.dsxdx * J.dsydy - J.dsxdy * J.dsydx) );

    return std::isfinite(s) ? s : 1.;
}

// Extend Edges: the relative difference below which the two steps of transform3x3ExtendAcrossX are a tie
constexpr double kTransform3x3ExtendAxisTie = 1e-9;

// Extend Edges: whether the margin widens the source's x: whether the output rows run more along the source's y than
// along its x (they cross its left and right edges at a shallow angle), the step in source y of an output pixel along
// the row being longer than its step in source x, in full-resolution source pixels (the source pixels of J divided by
// pixelsY and pixelsX, as in setExtendEdges). The reference host widens the source across the edges that its rows cross
// at a shallow angle. Measured with its Transform rotated by 35 to 55 degrees: the switch is at 45 degrees for square
// pixels, and the pixel aspect ratio (0.5, 2) or an anisotropic scale (2, 1) moves it as this comparison of the row's
// source steps in pixels does (and not as one of the steps across the rows, dsx/dy against dsy/dy, would). At exactly
// 45 degrees its choice depends on the source (x on 100 x 100, y on 64 x 64 and 128 x 48), and here on the rounding of
// the transform, so a near tie (within kTransform3x3ExtendAxisTie) widens y, the same at 45, -45 and 135 degrees.
inline bool
transform3x3ExtendAcrossX(const Transform3x3ExtendJacobian& J,
                          double pixelsX,
                          double pixelsY)
{
    return std::abs(J.dsydx) / pixelsY > std::abs(J.dsxdx) / pixelsX * (1. + kTransform3x3ExtendAxisTie);
}

// Extend Edges: the margin of the render's spans (in x and in y, in the source pixels of the inverse transform H, whose
// inverse is F): transform3x3ExtendMargin, at the Jacobian at the source's centre, times pixelsX across the source's
// left and right edges or times pixelsY across its top and bottom ones (transform3x3ExtendAcrossX); across its top and
// bottom edges, with s = 1, where the centre is at infinity or behind the camera
inline OfxPointD
transform3x3ExtendMarginVector(FilterEnum filter,
                               const OFX::Matrix3x3& H,
                               const OFX::Matrix3x3& F,
                               const OfxRectD& source,
                               double pixelsX,
                               double pixelsY)
{
    const std::optional<Transform3x3ExtendJacobian> J = transform3x3ExtendJacobian(H, F, source);
    const double m = transform3x3ExtendMargin( filter, J ? transform3x3ExtendScaleDown(*J) : 1. );

    if ( J && transform3x3ExtendAcrossX(*J, pixelsX, pixelsY) ) {
        return OfxPointD{ m * pixelsX, 0. };
    }

    return OfxPointD{ 0., m * pixelsY };
}

// Extend Edges: the polygon of the source points (source pixel coordinates) in source widened by margin (in x and in
// y) that the forward transform F (source to output) maps in front of the camera (w > 0) into the output rows [y1, y2]:
// its vertices in poly (at most 7: a quadrilateral clipped 3 times), and their number (0: none)
inline int
transform3x3ExtendClipRows(const OFX::Matrix3x3& F,
                           const OfxRectD& source,
                           const OfxPointD& margin,
                           double y1,
                           double y2,
                           OFX::Point3D poly[7])
{
    const OfxRectD w = { source.x1 - margin.x, source.y1 - margin.y, source.x2 + margin.x, source.y2 + margin.y };
    OFX::Point3D a[7] = {
        OFX::Point3D(w.x1, w.y1, 1.), OFX::Point3D(w.x2, w.y1, 1.),
        OFX::Point3D(w.x2, w.y2, 1.), OFX::Point3D(w.x1, w.y2, 1.)
    };
    int n = 4;
    // keep the points p with c . p >= 0 (Sutherland-Hodgman): w > 0, the output y >= y1, the output y <= y2. (The rows'
    // conditions alone already exclude the points behind the camera: with w < 0 they mean Y / w <= y1 and Y / w >= y2,
    // which can't both hold for y1 < y2; the first clip keeps the polygon's meaning explicit.)
    const double conditions[3][3] = {
        { F(2,0), F(2,1), F(2,2) },
        { F(1,0) - y1 * F(2,0), F(1,1) - y1 * F(2,1), F(1,2) - y1 * F(2,2) },
        { y2 * F(2,0) - F(1,0), y2 * F(2,1) - F(1,1), y2 * F(2,2) - F(1,2) },
    };
    for (const auto& c : conditions) {
        OFX::Point3D b[7];
        int m = 0;
        for (int i = 0; i < n; ++i) {
            const OFX::Point3D& p = a[i];
            const OFX::Point3D& q = a[(i + 1) % n];
            const double dp = c[0] * p.x + c[1] * p.y + c[2];
            const double dq = c[0] * q.x + c[1] * q.y + c[2];
            if ( (dp >= 0.) && (m < 7) ) {
                b[m++] = p;
            }
            if ( ( (dp >= 0.) != (dq >= 0.) ) && (m < 7) ) {
                const double t = dp / (dp - dq);
                b[m++] = OFX::Point3D(p.x + t * (q.x - p.x), p.y + t * (q.y - p.y), 1.);
            }
        }
        n = m;
        std::copy(b, b + n, a);
        if (n == 0) {
            return 0;
        }
    }
    std::copy(a, a + n, poly);

    return n;
}

// Extend Edges: the span [*x1, *x2] of output row y, the output pixels whose square [x, x + 1] x [y, y + 1] meets source
// widened by margin, in front of the camera, for the forward transform F (source to output pixels): those that
// meet the x range of the output of transform3x3ExtendClipRows over the row. False if none. This is the rule measured on
// the reference host (Transform and CornerPin2D with Black Outside off): beyond the span, each output row repeats an end
// of its span.
inline bool
transform3x3ExtendSpan(const OFX::Matrix3x3& F,
                       int y,
                       const OfxRectD& source,
                       const OfxPointD& margin,
                       int* x1,
                       int* x2)
{
    OFX::Point3D poly[7];
    const int n = transform3x3ExtendClipRows(F, source, margin, y, y + 1., poly);
    // the x and y ranges of the polygon in the output, clamped well inside the int range
    const double kMax = 1e9;
    double lo = kMax, hi = -kMax, ylo = kMax, yhi = -kMax;
    for (int i = 0; i < n; ++i) {
        const OFX::Point3D t = F * poly[i];
        // w <= 0 (0 within the rounding of the clip, e.g. -1e-17): a point at infinity, whose x has the sign of t.x
        const bool finite = (t.z > 0.);
        const double x = finite ? t.x / t.z : (t.x >= 0.) ? kMax : -kMax;
        lo = (std::min)(lo, x);
        hi = (std::max)(hi, x);
        ylo = (std::min)(ylo, finite ? t.y / t.z : -kMax);
        yhi = (std::max)(yhi, finite ? t.y / t.z : kMax);
    }
    if (yhi - ylo <= 1e-9) {
        return false; // the polygon only touches the row (e.g. a source corner on a row's line): no pixel meets it
    }
    // a pixel whose square only touches the range, within the rounding of the transform (1e-9 pixel: e.g. a CornerPin
    // whose pins are on pixel corners), is not in it
    lo = (std::max)( std::floor(lo + 1e-9), -kMax );
    hi = (std::min)( std::ceil(hi - 1e-9) - 1., kMax );
    if ( (n == 0) || !(lo <= hi) ) {
        return false;
    }
    *x1 = (int)lo;
    *x2 = (int)hi;

    return true;
}

// The render of Transform3x3Plugin, one class per depth and component count. It renders row by row: the
// kernel (transform3x3InterpolateRow, chosen per filter by Transform3x3Plugin's render) fills a row of float
// pixels, and row() mixes it with the source and masks it into the destination image (ofxsMaskMix), masked
// if the plug-in is. The two-pass prefilter (OfxsFilterPrefilterSeparable) writes its rows through the same
// row().
template <class PIX, int nComponents, int maxValue>
class Transform3x3Processor
    : public Transform3x3ProcessorBase
    , private OfxsFilterPrefilterOutput
{
public:
    typedef void (*InterpolateRow)(const Transform3x3Sampling& s, const OFX::Matrix3x3& H, int y, int x1, int x2, float* pixels);
    typedef Transform3x3TwoPassRows<PIX, nComponents> TwoPassRows;

    // interpolateRow is transform3x3InterpolateRow<PIX, nComponents, filter>, twoPassRows
    // transform3x3TwoPassRowsOf<PIX, nComponents, filter>()
    Transform3x3Processor(OFX::ImageEffect &instance,
                          FilterEnum filter,
                          InterpolateRow interpolateRow,
                          const TwoPassRows& twoPassRows,
                          bool masked,
                          bool clamp)
        : Transform3x3ProcessorBase(instance, filter, clamp)
        , _interpolateRow(interpolateRow)
        , _twoPassRows(twoPassRows)
        , _masked(masked)
    {
        assert(interpolateRow);
    }

private:
    const InterpolateRow _interpolateRow;
    const TwoPassRows _twoPassRows;
    const bool _masked;
    // the first row not yet given to a thread (multiThreadFunction)
    std::atomic<int> _nextRow{0};

    void preProcess() OVERRIDE
    {
        _nextRow = _renderWindow.y1;
    }

    // The render window is shared by the threads in blocks of rows, each taken by the next thread that is
    // free, instead of one band of rows per thread: the regions where a pixel is cheap (outside the source,
    // the far side of a perspective) no longer leave threads idle. About 4 blocks per thread, of at least 16
    // rows. One thread, and the renders that rendersInBands() names, keep one band per thread.
    void multiThreadFunction(unsigned int threadId,
                             unsigned int nThreads) OVERRIDE
    {
        if ( (nThreads <= 1) || rendersInBands() ) {
            OFX::ImageProcessor::multiThreadFunction(threadId, nThreads);

            return;
        }
        const int y2 = _renderWindow.y2;
        const int block = (int)(std::max)( 16LL, ( (long long)y2 - _renderWindow.y1 ) / (4LL * nThreads) );
        for (;;) {
            // take the rows [y1, y1 + n), without moving _nextRow beyond y2 (no int overflow near INT_MAX)
            int y1 = _nextRow.load();
            int n = 0;
            do {
                if (y1 >= y2) {
                    return;
                }
                n = (int)(std::min)( (long long)block, (long long)y2 - y1 );
            } while ( !_nextRow.compare_exchange_weak(y1, y1 + n) );
            if ( _effect.abort() ) {
                return;
            }
            OfxRectI win = _renderWindow;
            win.y1 = y1;
            win.y2 = y1 + n;
            multiThreadProcessImages(win, _renderScale);
        }
    }

    // The renders that keep one band of rows per thread (multiThreadFunction). Each output pixel of renderRows
    // and renderRowsMotionBlur depends only on its own position, so these take blocks. Of the renders that
    // multiThreadProcessImages tries first:
    // - the transforms that only scale, translate or swap the axes (renderPixelCopy, renderTwoPass, and in
    //   renderPrefiltered OfxsFilterPrefilterSeparable) cost the same on every row, and set up a window's columns
    //   (and, in two passes, its first source rows) once per window, which blocks would repeat;
    // - Feline's cached render (renderPrefiltered, OfxsFilterFelineLazy): its output doesn't depend on the window
    //   (functional_prefilter_feline, "lazy split"), but its rows cost about the same, and blocks would cut its
    //   16-row tiles and repeat their set-up.
    // Keep this in step with multiThreadProcessImages and renderPrefiltered.
    bool rendersInBands() const
    {
        const OFX::Matrix3x3& H = _invtransform[0];

        // Rows renders per pixel (or copies), whatever H: blocks
        return (_motionblur == 0.) && (_downscale != eFilterDownscaleRows) &&
               ( ofxsFilterPrefilterIsSeparable(H) || ( _prefilter && (_downscale == eFilterDownscaleFeline) && ofxsFilterIsAffine(H) ) );
    }

    void multiThreadProcessImages(const OfxRectI& procWindow, const OfxPointD& rs) OVERRIDE
    {
        unused(rs);
        assert(_invtransform);
        render(procWindow, *this);
        if ( !_extendEdges || (_motionblur != 0.) ) {
            // with motion blur, the pixels outside the source stay clamped in source space (as the reference host's)
            return;
        }
        // Extend Edges: overwrite the pixels of each row beyond its span with the render of one of its ends
        const OFX::Matrix3x3& H = _invtransform[0];
        OFX::Matrix3x3 F;
        if ( !H.inverse(&F) ) {
            return; // a degenerate transform (e.g. a null one): as without Extend Edges
        }
        const OfxPointD margin = transform3x3ExtendMarginVector(_filter, H, F, _extendEdgesSource, _extendEdgesPixelsX,
                                                                _extendEdgesPixelsY);
        std::vector<float> pixels = rowBuffer(procWindow);
        for (int y = procWindow.y1; y < procWindow.y2; ++y) {
            if ( _effect.abort() ) {
                break;
            }
            int a, b;
            if ( !transform3x3ExtendSpan(F, y, _extendEdgesSource, margin, &a, &b) ||
                 ( (procWindow.x1 >= a) && (procWindow.x2 <= b + 1) ) ) {
                continue; // the row misses the source (clamped in source space), or the window is within the span
            }
            // the ends' renders, each captured once, if needed
            Capture captureA(OfxRectI{a, y, a + 1, y + 1}, *this), captureB(OfxRectI{b, y, b + 1, y + 1}, *this);
            bool renderedA = false, renderedB = false;
            for (const auto& run : { std::make_pair( procWindow.x1, (std::min)(procWindow.x2, a) ),
                                     std::make_pair( (std::max)(procWindow.x1, b + 1), procWindow.x2 ) }) {
                // the pixels of the run, written in segments that skip the points at infinity
                int first = run.first;
                for (int x = run.first; x <= run.second; ++x) {
                    bool skip = (x == run.second);
                    if (!skip) {
                        // in front of the camera, the end on the pixel's side; behind it, the end on the other side (the
                        // reference host's); at infinity (w = 0), as rendered
                        const OFX::Point3D t = H * OFX::Point3D(x + 0.5, y + 0.5, 1.);
                        const bool atA = ( (x < a) != (t.z < 0.) );
                        skip = (t.z == 0.);
                        if (!skip) {
                            if (atA && !renderedA) {
                                render(OfxRectI{a, y, a + 1, y + 1}, captureA);
                                renderedA = true;
                            } else if (!atA && !renderedB) {
                                render(OfxRectI{b, y, b + 1, y + 1}, captureB);
                                renderedB = true;
                            }
                            const float* p = atA ? captureA.at(a, y) : captureB.at(b, y);
                            std::copy( p, p + nComponents, pixels.begin() + (size_t)(x - procWindow.x1) * nComponents );
                        }
                    }
                    if (skip) {
                        if (first < x) {
                            row(y, first, x, pixels.data() + (size_t)(first - procWindow.x1) * nComponents);
                        }
                        first = x + 1;
                    }
                }
            }
        }
    } // multiThreadProcessImages

    // the rows of a window, before ofxsMaskMix (Extend Edges)
    class Capture
        : public OfxsFilterPrefilterOutput
    {
public:
        Capture(const OfxRectI& window,
                OfxsFilterPrefilterOutput& parent)
            : _window(window)
            , _pixels( (size_t)(window.x2 - window.x1) * (window.y2 - window.y1) * nComponents )
            , _parent(parent)
        {
        }

        const float* at(int x,
                        int y) const
        {
            return &_pixels[( (size_t)(y - _window.y1) * (_window.x2 - _window.x1) + (x - _window.x1) ) * nComponents];
        }

        void row(int y,
                 int x1,
                 int x2,
                 const float* pixels) OVERRIDE
        {
            std::copy( pixels, pixels + (size_t)(x2 - x1) * nComponents, _pixels.begin() + ( at(x1, y) - _pixels.data() ) );
        }

        bool abort() OVERRIDE { return _parent.abort(); }

private:
        const OfxRectI _window;
        std::vector<float> _pixels;
        OfxsFilterPrefilterOutput& _parent;
    };

    // the render of procWindow into out (this processor, or a Capture)
    void render(const OfxRectI& procWindow,
                OfxsFilterPrefilterOutput& out)
    {
        // keep rendersInBands() in step with this dispatch
        if (_motionblur == 0.) { // no motion blur
            if (_downscale == eFilterDownscaleRows) {
                // every pixel is ofxsFilterInterpolate2DRows(), which copies the pixels of a pixel map too
                if ( !renderPixelCopy(procWindow, out) ) {
                    renderRows(procWindow, out);
                }
            } else if ( !renderPixelCopy(procWindow, out) && !renderTwoPass(procWindow, out) && !renderPrefiltered(procWindow, out) ) {
                renderRows(procWindow, out);
            }
        } else { // motion blur
            renderRowsMotionBlur(procWindow, out);
        }
    }

    // the output rows: ofxsMaskMix() of the pixels [x1, x2) of row y into the destination image, masked if
    // the plug-in is (OfxsFilterPrefilterOutput)
    void row(int y,
             int x1,
             int x2,
             const float* pixels) OVERRIDE
    {
        PIX* dstPix = (PIX*)_dstImg->getPixelAddress(x1, y);
        if (_masked) {
            maskMixRow<true>(y, x1, x2, pixels, dstPix);
        } else {
            maskMixRow<false>(y, x1, x2, pixels, dstPix);
        }
    }

    template <bool masked>
    void maskMixRow(int y,
                    int x1,
                    int x2,
                    const float* pixels,
                    PIX* dstPix) const
    {
        if ( !masked && ( (float)_mix == 1.f ) ) {
            // ofxsMaskMix unmasked with Mix 1 is ofxsPix: one loop over the row
            for (int i = 0; i < (x2 - x1) * nComponents; ++i) {
                dstPix[i] = ofxsClampIfInt<PIX, maxValue>(pixels[i], 0, maxValue);
            }

            return;
        }
        const bool all = !masked || ofxsProcessChannelsAll(_process, nComponents);
        for (int x = x1; x < x2; ++x, dstPix += nComponents, pixels += nComponents) {
            ofxsMaskMix<PIX, nComponents, maxValue, masked>(pixels, x, y, _srcImg, _domask, _maskImg, (float)_mix, _maskInvert, dstPix, _maskFringe, _maskClamp);
            if (!all) {
                const PIX* srcPix = _srcImg ? (const PIX*)_srcImg->getPixelAddress(x, y) : NULL;
                ofxsCopyBackUnprocessedChannels<PIX, nComponents>(srcPix, dstPix, _process);
            }
        }
    }

    bool abort() OVERRIDE
    {
        return _effect.abort();
    }

    Transform3x3Sampling sampling() const
    {
        Transform3x3Sampling s{ _srcImg, _srcImg ? _srcImg->getBounds() : OfxRectI{0, 0, 0, 0}, _blackOutside, _prefilter, _clamp,
                                _downscale == eFilterDownscaleFeline };
        s.rows = (_downscale == eFilterDownscaleRows);

        return s;
    }

    // a row of float pixels as wide as procWindow
    static std::vector<float> rowBuffer(const OfxRectI& procWindow)
    {
        return std::vector<float>( (size_t)(std::max)(0, procWindow.x2 - procWindow.x1) * nComponents );
    }

    // An axis-aligned or axis-swapping transform (ofxsFilterPrefilterIsSeparable) that scales no pixel down,
    // with or without Prefilter Downscaling: every pixel is then ofxsFilterInterpolate2D, rendered in two
    // passes (transform3x3RenderTwoPass, #314). The transforms that scale down are rendered by
    // renderPrefiltered() (Prefilter Downscaling) or per pixel (supersampling). False if not rendered.
    bool renderTwoPass(const OfxRectI& procWindow,
                       OfxsFilterPrefilterOutput& out)
    {
        if ( (_twoPassRows.taps == 0) || !_srcImg || !_srcImg->getPixelData() ||
             (procWindow.x1 >= procWindow.x2) || (procWindow.y1 >= procWindow.y2) ) {
            return false;
        }
        const OFX::Matrix3x3& H = _invtransform[0];
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) {
                if ( !std::isfinite( H(i, j) ) ) {
                    return false;
                }
            }
        }
        if ( !ofxsFilterPrefilterIsSeparable(H) || !(H(2,2) > 0.) ) {
            return false;
        }
        // the derivatives of every pixel inside the source (0 outside), and the tests of
        // ofxsFilterInterpolate2DPrefilter() and ofxsFilterInterpolate2DSuper() for scaling down (keep in step)
        double fx, fy, J[4];
        ofxsFilterTransformPixel(H, procWindow.x1, procWindow.y1, OfxRectI{INT_MIN, INT_MIN, INT_MAX, INT_MAX}, false, &fx, &fy, J);
        const bool down = _prefilter ?
                          ( (ofxsFilterPrefilterWidth(J[0], J[1]) > 1.) || (ofxsFilterPrefilterWidth(J[2], J[3]) > 1.) ) :
                          ( (J[0] * J[0] + J[2] * J[2] > 1.) || (J[1] * J[1] + J[3] * J[3] > 1.) );
        if (down) {
            return false;
        }
        transform3x3RenderTwoPass<PIX, nComponents>(sampling(), H, procWindow, _twoPassRows, out);

        return true;
    }

    // A pixel map (Transform3x3PixelMap) with a filter that interpolates the pixels
    // (transform3x3FilterCopiesPixels): the render copies the source pixels, the same output as
    // renderPrefiltered() and renderRows() bit for bit, at scale 1 (#313). Not where a float sample that the
    // interpolation reads is -0, NaN or +-inf (transform3x3HasSpecialSamples). False if not rendered.
    bool renderPixelCopy(const OfxRectI& procWindow,
                         OfxsFilterPrefilterOutput& out)
    {
        Transform3x3PixelMap m;
        if ( !transform3x3FilterCopiesPixels(_filter) || !_srcImg || !_srcImg->getPixelData() ||
             (procWindow.x1 >= procWindow.x2) || (procWindow.y1 >= procWindow.y2) ||
             !transform3x3PixelMapOf(_invtransform[0], &m) ) {
            return false;
        }
        if (_filter != eFilterImpulse) {
            // the source pixels of the corners of procWindow, and the taps of the interpolation around them
            long long sx1 = LLONG_MAX, sx2 = LLONG_MIN, sy1 = LLONG_MAX, sy2 = LLONG_MIN;
            for (int y : { procWindow.y1, procWindow.y2 - 1 }) {
                for (int x : { procWindow.x1, procWindow.x2 - 1 }) {
                    const long long sx = m.xx * (long long)x + m.xy * (long long)y + m.x0;
                    const long long sy = m.yx * (long long)x + m.yy * (long long)y + m.y0;
                    sx1 = (std::min)(sx1, sx); sx2 = (std::max)(sx2, sx);
                    sy1 = (std::min)(sy1, sy); sy2 = (std::max)(sy2, sy);
                }
            }
            const long long before = transform3x3TapsBefore(_filter);
            const long long after = transform3x3TapsAfter(_filter) + 1;
            const OfxRectI taps = {
                (int)(std::max)(sx1 - before, (long long)INT_MIN), (int)(std::max)(sy1 - before, (long long)INT_MIN),
                (int)(std::min)(sx2 + after, (long long)INT_MAX), (int)(std::min)(sy2 + after, (long long)INT_MAX)
            };
            if ( transform3x3HasSpecialSamples<PIX, nComponents>(_srcImg, taps) ) {
                return false;
            }
        }
        const OfxRectI& b = _srcImg->getBounds();
        std::vector<float> pixels = rowBuffer(procWindow);

        for (int y = procWindow.y1; y < procWindow.y2; ++y) {
            if ( _effect.abort() ) {
                break;
            }
            float* pix = pixels.data();
            for (int x = procWindow.x1; x < procWindow.x2; ++x, pix += nComponents) {
                long long sx = m.xx * (long long)x + m.xy * (long long)y + m.x0;
                long long sy = m.yx * (long long)x + m.yy * (long long)y + m.y0;
                if (!_blackOutside) {
                    // the edge pixels, as the interpolation's taps
                    sx = (std::max)( (long long)b.x1, (std::min)(sx, (long long)b.x2 - 1) );
                    sy = (std::max)( (long long)b.y1, (std::min)(sy, (long long)b.y2 - 1) );
                }
                const PIX* p = ( (b.x1 <= sx) && (sx < b.x2) && (b.y1 <= sy) && (sy < b.y2) ) ?
                               (const PIX*)_srcImg->getPixelAddress( (int)sx, (int)sy ) : NULL;
                for (int c = 0; c < nComponents; ++c) {
                    pix[c] = p ? (float)p[c] : 0.f;
                }
            }
            out.row(y, procWindow.x1, procWindow.x2, pixels.data());
        }

        return true;
    } // renderPixelCopy

    // Downscale Filtering of procWindow, for the transforms that the prefilter renders by itself: in two
    // passes per output row or column for a scale-only or axis-swapping transform (OfxsFilterPrefilterSeparable,
    // Exact's or Feline's taps, the same result as per pixel), and with Feline, for another affine transform,
    // from the filtered source computed where the probes read it (OfxsFilterFelineLazy) where that is cheaper
    // than per pixel. False if procWindow is to be rendered per pixel (renderRows). Impulse and Box are not
    // kernel filters, and are always rendered per pixel. Motion blur renders per pixel (renderRowsMotionBlur):
    // its pixels average several transforms.
    // rendersInBands() mirrors which of these renders keep one band per thread.
    bool renderPrefiltered(const OfxRectI& procWindow,
                           OfxsFilterPrefilterOutput& out)
    {
        if ( !_prefilter || (_filter == eFilterImpulse) || (_filter == eFilterBox) || !_srcImg || !_srcImg->getPixelData() ) {
            return false;
        }
        const OFX::Matrix3x3& H = _invtransform[0];
        if ( ofxsFilterPrefilterIsSeparable(H) ) {
            OfxsFilterPrefilterSeparable<PIX, nComponents> s(H, _srcImg, _blackOutside, _filter, _clamp, procWindow,
                                                             _downscale == eFilterDownscaleFeline);
            s.render(out);

            return true;
        }
        if ( (_downscale == eFilterDownscaleFeline) && ofxsFilterIsAffine(H) ) {
            OfxsFilterFelineLazy<PIX, nComponents> a(H, _srcImg, _blackOutside, _filter, _clamp, procWindow);
            if ( a.lazy() ) {
                a.render(out);

                return true;
            }
        }

        return false;
    }

    // the render without motion blur, row by row
    void renderRows(const OfxRectI &procWindow,
                    OfxsFilterPrefilterOutput& out)
    {
        const OFX::Matrix3x3 & H = _invtransform[0];
        OfxsFilterFelineGaussCache felineCache; // this thread's
        Transform3x3Sampling s = sampling();
        s.felineCache = &felineCache;
        std::vector<float> pixels = rowBuffer(procWindow);

        for (int y = procWindow.y1; y < procWindow.y2; ++y) {
            if ( _effect.abort() ) {
                break;
            }
            _interpolateRow(s, H, y, procWindow.x1, procWindow.x2, pixels.data());
            out.row(y, procWindow.x1, procWindow.x2, pixels.data());
        }
    } // renderRows
    // the render with motion blur, row by row: the kernel is called per sample, for one pixel
    void renderRowsMotionBlur(const OfxRectI &procWindow,
                              OfxsFilterPrefilterOutput& out)
    {
        float tmpPix[nComponents];
        const double maxErr2 = kTransform3x3ProcessorMotionBlurMaxError * kTransform3x3ProcessorMotionBlurMaxError; // maximum expected squared error
        const int maxIt = kTransform3x3ProcessorMotionBlurMaxIterations; // maximum number of iterations
        OfxsFilterFelineGaussCache felineCache; // this thread's
        Transform3x3Sampling s = sampling();
        s.felineCache = &felineCache;
        std::vector<float> pixels = rowBuffer(procWindow);

        // Monte Carlo integration, starting with at least 13 regularly spaced samples, and then low discrepancy
        // samples from the van der Corput sequence.
        for (int y = procWindow.y1; y < procWindow.y2; ++y) {
            if ( _effect.abort() ) {
                break;
            }

            float* pix = pixels.data();

            for (int x = procWindow.x1; x < procWindow.x2; ++x, pix += nComponents) {
                double acc = 0.;
                double accPix[nComponents];
                double accPix2[nComponents];
                double mean[nComponents];
                double var[nComponents];
                for (int c = 0; c < nComponents; ++c) {
                    accPix[c] = 0;
                    accPix2[c] = 0;
                    mean[c] = 0.;
                    var[c] = (double)maxValue * maxValue;
                }
                unsigned int seed = (unsigned int)( hash(hash( x + (unsigned int)(0x10000 * _motionblur) ) + y) );
                int sample = 0;
                const int minsamples = kTransform3x3ProcessorMotionBlurMinIterations; // minimum number of samples (at most maxIt/3
                int maxsamples = minsamples;
                while (sample < maxsamples) {
                    for (; sample < maxsamples; ++sample, ++seed) {
                        int t;
                        if (sample < minsamples) {
                            // distribute the first samples evenly over the interval
                            t = (int)( ( sample  + ofxsTransform3x3VanDerCorput2(seed) ) * _invtransformsize / (double)minsamples );
                        } else {
                            t = (int)(ofxsTransform3x3VanDerCorput2(seed) * _invtransformsize);
                        }
                        // NON-GENERIC TRANSFORM
                        _interpolateRow(s, _invtransform[t], y, x, x + 1, tmpPix);
                        if (!_invtransformalpha) {
                            for (int c = 0; c < nComponents; ++c) {
                                accPix[c] += tmpPix[c];
                                accPix2[c] += tmpPix[c] * tmpPix[c];
                            }
                        } else {
                            acc += _invtransformalpha[t];
                            for (int c = 0; c < nComponents; ++c) {
                                accPix[c] += tmpPix[c] * _invtransformalpha[t];
                                accPix2[c] += tmpPix[c] * tmpPix[c] * _invtransformalpha[t];
                            }
                        }
                    }
                    if (!_invtransformalpha) {
                        // compute mean and variance (unbiased)
                        for (int c = 0; c < nComponents; ++c) {
                            mean[c] = accPix[c] / sample;
                            if (sample <= 1) {
                                var[c] = (double)maxValue * maxValue;
                            } else {
                                var[c] = (accPix2[c] - mean[c] * mean[c] * sample) / (sample - 1);
                                // the variance of the mean is var[c]/n, so compute n so that it falls below some threashold (maxErr2).
                                // Note that this could be improved/optimized further by variance reduction and importance sampling
                                // http://www.scratchapixel.com/lessons/3d-basic-lessons/lesson-17-monte-carlo-methods-in-practice/variance-reduction-methods-a-quick-introduction-to-importance-sampling/
                                // http://www.scratchapixel.com/lessons/3d-basic-lessons/lesson-xx-introduction-to-importance-sampling/
                                // The threshold is computed by a simple rule of thumb:
                                // - the error should be less than motionblur*maxValue/100
                                // - the total number of iterations should be less than motionblur*100
                                if (maxsamples < maxIt) {
                                    // compare in double before converting to int: var / maxErr2 can exceed
                                    // the int range for HDR images (UB: INT_MIN on x86, which kept the
                                    // minimum number of samples, saturation on arm64)
                                    const double n = var[c] / maxErr2;
                                    if ( n >= (double)maxIt ) {
                                        maxsamples = maxIt;
                                    } else if ( n > (double)maxsamples ) {
                                        maxsamples = (int)n;
                                    }
                                }
                            }
                        }
                    } else if (acc > 0.) {
                        // compute mean and variance (biased)
                        for (int c = 0; c < nComponents; ++c) {
                            mean[c] = accPix[c] / acc;
                            if (sample <= 1) {
                                var[c] = (double)maxValue * maxValue;
                            } else {
                                var[c] = accPix2[c] / acc - mean[c] * mean[c];
                                // the variance of the mean is var[c]/n, so compute n so that it falls below some threashold (maxErr2).
                                // Note that this could be improved/optimized further by variance reduction and importance sampling
                                // http://www.scratchapixel.com/lessons/3d-basic-lessons/lesson-17-monte-carlo-methods-in-practice/variance-reduction-methods-a-quick-introduction-to-importance-sampling/
                                // http://www.scratchapixel.com/lessons/3d-basic-lessons/lesson-xx-introduction-to-importance-sampling/
                                // The threshold is computed by a simple rule of thumb:
                                // - the error should be less than motionblur*maxValue/100
                                // - the total number of iterations should be less than motionblur*100
                                if (maxsamples < maxIt) {
                                    // compare in double before converting to int: var / maxErr2 can exceed
                                    // the int range for HDR images (UB: INT_MIN on x86, which kept the
                                    // minimum number of samples, saturation on arm64)
                                    const double n = var[c] / maxErr2;
                                    if ( n >= (double)maxIt ) {
                                        maxsamples = maxIt;
                                    } else if ( n > (double)maxsamples ) {
                                        maxsamples = (int)n;
                                    }
                                }
                            }
                        }
                    }
                }
                for (int c = 0; c < nComponents; ++c) {
                    pix[c] = (float)mean[c];
                }
            }
            out.row(y, procWindow.x1, procWindow.x2, pixels.data());
        }
    } // renderRowsMotionBlur


    unsigned int hash(unsigned int a)
    {
        a = (a ^ 61) ^ (a >> 16);
        a = a + (a << 3);
        a = a ^ (a >> 4);
        a = a * 0x27d4eb2d;
        a = a ^ (a >> 15);

        return a;
    }
};
} // namespace OFX

#endif // MISC_TRANSFORM_H
