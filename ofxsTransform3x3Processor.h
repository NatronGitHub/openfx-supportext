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
#include <cstring> // std::memcpy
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
    MaskClampEnum _maskClamp; // the mask clamp (MaskClampEnum)
    MixClampEnum _mixClamp; // what a Mix outside [0, 1] does (ofxsMixClamped)
    OfxsProcessChannels _process; // the channels to transform; the others are the source's (masked plug-ins)
    FilterDownscaleEnum _downscale; // Downscale Filtering
    bool _prefilter; // prefilter when scaling down, instead of supersampling (_downscale is not Supersampling)
    bool _edgeGrows; // with Black Outside, the edge grows where scaled down (setEdgeGrows)
    const FilterEnum _filter; // the filter of the render
    const bool _clamp; // the range clamp: Clamp, or Deringing with eFilterClampNegative (ofxsFilterClampsRange)
    FilterClampEnum _clampMode; // the range clamp's neighbourhood (setFilterClamp)
    bool _clipNegative; // eFilterClampNegative's Clamp: the output is set to 0 where negative (setFilterClamp)
    bool _passThrough; // eFilterClampNegative at the identity: the source passes through (setPassThrough)
    bool _rowsFormat; // setRowsFormat was called
    OfxRectI _rowsFormatBox; // the output format in pixels (Rows (compat) in perspective)

    // Whether the render of the inverse transform H gives None's output at every pixel (within a few units in the last
    // place where None renders in two passes), so that the CPU takes None's paths, which don't compute the derivatives,
    // and the GPU None's kernel (renderedPath):
    // - None, and Impulse with every path but Rows: it reads one pixel at every scale;
    // - Exact, where no pixel is scaled down (ofxsFilterScalesDown): it is then the filter's interpolation at the pixel's
    //   centre, at the edge with Black Outside too (ofxsFilterEdgeCovers). An affine H has the same derivatives
    //   everywhere; under a perspective, their bound over the render window decides (ofxsFilterPrefilterWidthsBound);
    // - Feline, for an affine H, where its own test finds no scaling down (ofxsFilterFelineScalesDown);
    // - Supersampling, for an affine H, where its grid is its centre sample alone (#459): it scales no output axis below
    //   1/sqrt(3) (ofxsFilterSuperLevel 0 on both).
    // Box integrates an area at every scale, except with None.
    // (functional_transform3x3_paths, testNone; functional_gpu_transform3x3, checkRenderedPath)
    bool rendersAsNone(const OFX::Matrix3x3& H) const
    {
        if (_downscale == eFilterDownscaleNone) {
            return true;
        }
        if ( ofxsFilterDownscaleIsRows(_downscale) || (_filter == eFilterBox) ) {
            return false;
        }
        if (_filter == eFilterImpulse) {
            return true;
        }
        if ( !ofxsFilterIsAffine(H) ) {
            if (_downscale != eFilterDownscaleExact) {
                return false;
            }
            const OfxRectD window = { (double)_renderWindow.x1, (double)_renderWindow.y1,
                                      (double)_renderWindow.x2, (double)_renderWindow.y2 };
            const OfxPointD w = ofxsFilterPrefilterWidthsBound(H, window);

            return !ofxsFilterWidthScalesDown(w.x) && !ofxsFilterWidthScalesDown(w.y);
        }
        double fx, fy, J[4];
        if ( !ofxsFilterTransformPixel(H, 0, 0, kOfxsFilterAnywhere, false, &fx, &fy, J) ) {
            return false;
        }
        switch (_downscale) {
        case eFilterDownscaleExact:
            return !ofxsFilterScalesDown(J);
        case eFilterDownscaleFeline:
            return !ofxsFilterFelineScalesDown( ofxsFilterFelineNorm(J[0], J[1], J[2], J[3]) );
        default: // Supersampling
            return (ofxsFilterSuperLevel(J[0] * J[0] + J[2] * J[2]) == 0) && (ofxsFilterSuperLevel(J[1] * J[1] + J[3] * J[3]) == 0);
        }
    }

    // the GPU render of the processor's settings (ofxsTransform3x3GPU.h, which gives budget its default)
    friend void transform3x3ProcessGPU(const Transform3x3ProcessorBase& processor, const OFX::RenderArguments& args,
                                       double budget);

public:

    // The path whose output the whole render gives, for the GPU: None where every inverse transform that it reads (with
    // motion blur, every sample's) renders as None, else the Downscale Filtering as it is
    FilterDownscaleEnum renderedPath() const
    {
        const std::size_t n = ( (_motionblur == 0.) || _passThrough ) ? 1 : _invtransformsize;
        for (std::size_t i = 0; i < n; ++i) {
            if ( !rendersAsNone(_invtransform[i]) ) {
                return _downscale;
            }
        }

        return eFilterDownscaleNone;
    }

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
        , _mixClamp(MixClampEnum::eMixClamp)
        , _process{true, true, true, true}
        , _downscale(eFilterDownscaleSupersampling)
        , _prefilter(false)
        , _edgeGrows(true)
        , _filter(filter)
        , _clamp(clamp)
        , _clampMode(FilterClampEnum::eFilterClampSourceRange)
        , _clipNegative(false)
        , _passThrough(false)
        , _rowsFormat(false)
        , _rowsFormatBox{0, 0, 0, 0}
    {
    }

    // The output format in pixels of the render, for Downscale Filtering's Rows (compat) in perspective: the reference
    // sizes its filter across a row from the ends of the row, which the format cuts when the output passes it
    // (ofxsFilterRowsCrossOfRow). Without it the output is taken to fit the format.
    void setRowsFormat(const OfxRectI& format)
    {
        _rowsFormat = (format.x1 < format.x2) && (format.y1 < format.y2);
        _rowsFormatBox = format;
    }

    // The plug-in's mode (FilterClampEnum, ofxsFilter.h): eFilterClampSourceRange by default (the released plug-in
    // versions). With eFilterClampNegative, the constructor's clamp is Deringing, and clipNegative Clamp.
    void setFilterClamp(FilterClampEnum mode,
                        bool clipNegative)
    {
        assert( !clipNegative || (mode == FilterClampEnum::eFilterClampNegative) );
        _clampMode = mode;
        _clipNegative = clipNegative;
    }

    // eFilterClampNegative at the identity, as the plug-in's isIdentity sees it (Transform3x3Plugin::setupAndProcess):
    // the source passes through, whatever the filter, Clamp and Deringing (passesThrough)
    void setPassThrough(bool passThrough)
    {
        assert( !passThrough || (_clampMode == FilterClampEnum::eFilterClampNegative) );
        _passThrough = passThrough;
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

    // what a Mix outside [0, 1] does (ofxsMixClamped), eMixClamp by default
    void setMixClamp(MixClampEnum mixClamp)
    {
        _mixClamp = mixClamp;
    }

    // Downscale Filtering (default Supersampling): Exact prefilters every transform per pixel
    // (ofxsFilterInterpolate2DPrefilter), Feline with EWA by Feline (ofxsFilterInterpolate2DFeline); both in
    // two passes for the separable transforms (renderPrefiltered). Rows and Rows (compat) filter along the rows of
    // the output (ofxsFilterInterpolate2DRows), through the row buffer OfxsFilterRowsRow (per pixel with motion
    // blur). Supersampling averages samples of the footprint where it is scaled down (ofxsFilterInterpolate2DSuper).
    // None interpolates one sample per pixel at every scale (ofxsFilterInterpolate2D), in two passes for the
    // separable transforms (renderTwoPass).
    void setDownscale(FilterDownscaleEnum v)
    {
        _downscale = v;
        _prefilter = (v == eFilterDownscaleExact) || (v == eFilterDownscaleFeline);
    }

    // With Black Outside, whether the antialiased edge grows by the filter's reach where the transform scales down
    // (OfxsFilterEdge::grows; default true): false where the render decides "scaled down" on another transform (a
    // fielded render, on the frame's)
    void setEdgeGrows(bool v)
    {
        _edgeGrows = v;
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

struct Transform3x3EdgeCut;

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
    bool rowsCompat = false; // with rows: Rows (compat) (OfxsFilterRowsCompatTraits)
    bool rowsFormat = false; // with rowsCompat: format is set (setRowsFormat)
    OfxRectI format = {0, 0, 0, 0}; // the output format in pixels: Rows (compat) in perspective depends on it
    bool none = false; // ofxsFilterInterpolate2D at every scale: None, and the options that render as None (rendersAsNone)
    // clamp's neighbourhood (FilterClampEnum): eFilterClampNegative's Deringing is separable in Exact and Rows
    FilterClampEnum clampMode = FilterClampEnum::eFilterClampSourceRange;
    // eFilterClampNegative's Clamp: Rows sets its first pass to 0 where negative (the caller clips the output)
    bool clipNegative = false;
    // Rows' row buffer, kept by the caller (one per thread): with it, Rows renders a row through OfxsFilterRowsRow (the
    // filter across the row once per source column); without it (motion blur, one pixel per call), per pixel
    OfxsFilterRowsScratch* rowsScratch = nullptr;
    bool edgeGrows = true; // with Black Outside, the edge grows where scaled down (OfxsFilterEdge::grows)
    // Supersampling, Exact, Feline and Rows with Black Outside: the antialiased edge of the inverse transform that
    // transform3x3InterpolateRow is called with (transform3x3EdgeCutOf), computed once by the caller, or NULL: computed
    // by each call; with Rows (compat), also what it knows of that transform
    const Transform3x3EdgeCut* edgeCut = NULL;
    // Rows (compat) in perspective: the widths across the row that transform3x3InterpolateRow is called with
    // (ofxsFilterRowsCrossOfRow), computed once by the caller (motion blur, which renders a row one sample at a time), or
    // NULL: computed by each call
    const OfxsFilterRowsCross* rowsCross = NULL;
    // Rows (compat): every sample of the source that the window may read is known to be finite and below
    // kTransform3x3RowsTame in magnitude (the caller tested it, transform3x3SourceTame), so that no sample of weight 0 is
    // read (OfxsFilterRowsCompatTraits::zeroTaps) and the residues are left out (ofxsFilterRowsResidue); false: it may
    // hold another, and the row is rendered per pixel
    bool rowsFinite = false;
};

// Rows (compat): the source pixels that the output pixels `window` may read, the samples of weight 0 included
// (ofxsFilterRowsZeroTapsPixel), for the inverse transforms H[0], ..., H[n - 1] (in pixel coordinates; with motion blur,
// every sample's), inside `bounds` (the source image's, not empty). It is the bounding box of the window's image grown,
// on each axis, by the reach of the samples of weight 0 along the row and across it, at the widths bounded over the
// window as for the source RoI (ofxsFilterPrefilterWidthsBound over ofxsFilterRowsWidthsRegion, rod the source RoD in
// pixels): ofxsFilterRowsZeroReachPixels(), (RZ + 0.5) / n source pixels for n entries per pixel, on each axis, and one
// pixel for the rounding to pixels. Across the row, the line shifts from the sample by its slope (at most 1) times the
// distance along the row to the column where it is crossed: the tap's column, at most the reach along the row away;
// where the taps along the row repeat the edge (ofxsFilterRowsCrossColumn), the edge column, which is that close only
// because Rows (compat) with Black Outside leaves black every output pixel more than one source pixel beyond the source
// (cutEdge): then at most 2 pixels, under (RZ + 0.5) / 64 (about 2.008) and only just, so a change to that cut must
// revisit this bound. Taps beyond the source read its edge pixels (when they are not black), so the box is moved into
// `bounds`: at least its edge row or column. `bounds` where the window's image is not bounded (a corner on or behind
// the horizon, a transform that is not finite).
inline OfxRectI
transform3x3RowsFootprint(const OFX::Matrix3x3* H,
                          size_t n,
                          FilterEnum filter,
                          const OfxRectI& window,
                          const OfxRectI& bounds,
                          const OfxRectI& rod)
{
    double x1 = HUGE_VAL, y1 = HUGE_VAL, x2 = -HUGE_VAL, y2 = -HUGE_VAL;
    const OfxRectD dst = { (double)window.x1, (double)window.y1, (double)window.x2, (double)window.y2 };
    for (size_t t = 0; t < n; ++t) {
        for (int c = 0; c < 4; ++c) {
            const OFX::Point3D p = H[t] * OFX::Point3D( (c & 1) ? dst.x2 : dst.x1, (c & 2) ? dst.y2 : dst.y1, 1. );
            if ( !(p.z > 0.) || !std::isfinite(p.x / p.z) || !std::isfinite(p.y / p.z) ) {
                return bounds;
            }
            x1 = (std::min)(x1, p.x / p.z);
            x2 = (std::max)(x2, p.x / p.z);
            y1 = (std::min)(y1, p.y / p.z);
            y2 = (std::max)(y2, p.y / p.z);
        }
        const OfxPointD w = ofxsFilterPrefilterWidthsBound(H[t], ofxsFilterRowsWidthsRegion(H[t], dst, &rod), kOfxsFilterRowsMaxWidth);
        const double m = ofxsFilterRowsZeroReachPixels(filter, w.x) + ofxsFilterRowsZeroReachPixels(filter, w.y) + 1.;
        x1 -= m;
        x2 += m;
        y1 -= m;
        y2 += m;
    }
    if ( !(x1 <= x2) || !(y1 <= y2) ) {
        return bounds;
    }
    // into bounds, at least one pixel wide (std::floor and std::ceil of finite values, clamped before the casts)
    const auto in = [](double v, int lo, int hi) {
        return (int)(std::max)( (double)lo, (std::min)( (double)hi, v ) );
    };
    OfxRectI r;
    r.x1 = in(std::floor(x1), bounds.x1, bounds.x2 - 1);
    r.x2 = (std::max)(r.x1 + 1, in(std::ceil(x2), bounds.x1, bounds.x2) );
    r.y1 = in(std::floor(y1), bounds.y1, bounds.y2 - 1);
    r.y2 = (std::max)(r.y1 + 1, in(std::ceil(y2), bounds.y1, bounds.y2) );

    return r;
}

// Rows (compat): the magnitude from which a finite sample is rendered per pixel, as a sample that is not finite is
// (transform3x3SourceTame), so that it gets the residues of Mitchell and Parzen (ofxsFilterRowsResidue) as in the
// reference: 2^24. Below it, the residues' part of a pixel, at most 3 2^-52 of the sample along the row and as much
// across it, is under 2^-25, less than half a float ulp of 1: the fast path that leaves them out is within the
// rounding of the output.
constexpr double kTransform3x3RowsTame = 0x1p24;

// Whether every sample of the image in rect (inside its bounds) is finite and under kTransform3x3RowsTame in
// magnitude (always, for integer pixels): Rows (compat) (Transform3x3Sampling::rowsFinite)
template <class PIX, int nComponents>
bool
transform3x3SourceTame(const OFX::Image* img,
                       const OfxRectI& rect)
{
    if constexpr ( !std::is_floating_point<PIX>::value ) {
        return true;
    } else {
        static_assert(std::is_same<PIX, float>::value, "OFX has no floating-point depth but float");
        if ( !img || !img->getPixelData() ) {
            return true;
        }
        const size_t n = (size_t)(std::max)(0, rect.x2 - rect.x1) * nComponents;
        for (int y = rect.y1; y < rect.y2; ++y) {
            const PIX* const row = (const PIX*)img->getPixelAddress(rect.x1, y);
            // on the exponent bits, which GCC vectorizes (measured with GCC 13 on x86-64: 1.6 ms less than
            // isnan(v - v) per 1024 x 1024 RGBA float source; about the same with Apple clang): a biased exponent
            // of 127 + 24 or more is a magnitude of 2^24 or more, an infinity or a NaN (all of its bits set)
            static_assert(kTransform3x3RowsTame == 0x1p24, "the exponent below is that of kTransform3x3RowsTame");
            constexpr std::uint32_t tame = (127u + 24u) << 23;
            std::uint32_t all = 0;
            for (size_t i = 0; i < n; ++i) {
                std::uint32_t b;
                std::memcpy(&b, &row[i], sizeof(b));
                all |= ( (b & 0x7f800000u) >= tame );
            }
            if (all != 0) {
                return false;
            }
        }

        return true;
    }
}

// The antialiased edge of Supersampling, Exact, Feline and Rows with Black Outside for the inverse transform H (in
// pixel coordinates) and filter (ofxsFilterEdgeBox): without cut, no edge (None, Impulse, or no box)
struct Transform3x3EdgeCut
{
    bool cut = false;
    OfxsFilterEdge rule;
    // Rows (compat) (s.rowsCompat), what doesn't depend on the row: whether its taps along a row repeat the source's
    // edge (ofxsFilterRowsRepeatsEdge, with Black Outside), and the reference's box of the output (boxed: there is one,
    // ofxsFilterRowsReferenceBox) and its quad
    bool repeatAlong = false;
    bool boxed = false;
    OfxRectI box = {0, 0, 0, 0};
    OfxsFilterOutputQuad quad = {};
};

inline Transform3x3EdgeCut
transform3x3EdgeCutOf(const Transform3x3Sampling& s,
                      const OFX::Matrix3x3& H,
                      FilterEnum filter)
{
    Transform3x3EdgeCut c;
    const bool edge = s.blackOutside && !s.none && (filter != eFilterImpulse);
    const FilterDownscaleEnum downscale = s.rows ? eFilterDownscaleRows : !s.prefilter ? eFilterDownscaleSupersampling :
                                          s.feline ? eFilterDownscaleFeline : eFilterDownscaleExact;
    c.cut = edge && s.srcImg && ofxsFilterEdgeBox(H, s.srcImg->getRegionOfDefinition(), filter, downscale, s.edgeGrows, &c.rule);
    if (s.rowsCompat && s.srcImg) {
        c.repeatAlong = s.blackOutside && ofxsFilterRowsRepeatsEdge(H);
        c.boxed = ofxsFilterRowsReferenceBox(H, s.srcImg->getRegionOfDefinition(), &c.box, &c.quad);
    }

    return c;
}

// Rows (compat): whether its cut (ofxsFilterRowsCompatMeets) replaces Rows' edge, with the edge c of the transform
inline bool
transform3x3RowsCompatCuts(const Transform3x3Sampling& s,
                           const Transform3x3EdgeCut& c,
                           FilterEnum filter)
{
    return s.blackOutside && (filter != eFilterBox) && c.boxed;
}

// The interpolation of transform3x3InterpolateRow at the source position (fx, fy), with the derivatives J. Traits: the
// variant of Rows, and with Rows (compat), compat what it knows of the row (ofxsFilterInterpolate2DRows). limit: the
// pixel test of Bilinear and Cubic (ofxsFilterInterpolate2D).
template <class PIX, int nComponents, FilterEnum filter, bool clamp, class Traits = OfxsFilterRowsTraits, bool limit = true>
void
transform3x3Interpolate(const Transform3x3Sampling& s,
                        double fx,
                        double fy,
                        const double J[4],
                        float* pix,
                        OfxsFilterRowsRow<PIX, nComponents, filter, Traits>* rowsRow = nullptr, // Rows' row buffer, or nullptr
                        const OfxsFilterRowsCompatRow* compat = nullptr)
{
    if constexpr (ofxsFilterRadius(filter) > 0) {
        if (rowsRow) {
            rowsRow->interpolate(fx, fy, J, pix);

            return;
        }
    }
    if (s.rows) {
        ofxsFilterInterpolate2DRows<PIX, nComponents, filter, clamp, Traits>(fx, fy, J[0], J[1], J[2], J[3], s.srcImg, s.blackOutside, pix, s.clampMode,
                                                                             s.clipNegative, compat);
    } else if constexpr (filter == eFilterImpulse) {
        ofxsFilterInterpolate2D<PIX, nComponents, filter, clamp>(fx, fy, s.srcImg, s.blackOutside, pix);
    } else if (s.none) {
        ofxsFilterInterpolate2D<PIX, nComponents, filter, clamp, limit>(fx, fy, s.srcImg, s.blackOutside, pix);
    } else if (s.prefilter && s.feline) {
        ofxsFilterInterpolate2DFeline<PIX, nComponents, filter, clamp>(fx, fy, J[0], J[1], J[2], J[3], s.srcImg, s.blackOutside, pix, s.felineCache,
                                                                       s.clampMode);
    } else if (s.prefilter) {
        ofxsFilterInterpolate2DPrefilter<PIX, nComponents, filter, clamp>(fx, fy, J[0], J[1], J[2], J[3], s.srcImg, s.blackOutside, pix, s.clampMode);
    } else {
        ofxsFilterInterpolate2DSuper<PIX, nComponents, filter, clamp, limit>(fx, fy, J[0], J[1], J[2], J[3], s.srcImg, s.blackOutside, pix);
    }
}

// The kernel of Transform3x3Processor: the source pixels of the output pixels [x1, x2) of row y for the
// inverse transform H (in pixel coordinates), nComponents floats each in pixels. Templated on the filter, so
// that the compiler optimizes the interpolation of each filter; Clamp is chosen per pixel (it doesn't change
// the loops, only which interpolation is called), and the Clamp variant is only instantiated for the filters
// whose kernel has negative weights. With eFilterClampNegative's Clamp (s.clipNegative), the pixels are not
// clipped (Rows clips its first pass): the caller clips them (Transform3x3Processor clips the output rows of every
// path). Traits: the variant of Rows (transform3x3InterpolateRow chooses it). limit: the pixel test of Bilinear and
// Cubic (ofxsFilterInterpolate2D) in every pixel, for the pixels that the row test finds NaN.
template <class PIX, int nComponents, FilterEnum filter, class Traits, bool limit = false, bool sample = false>
void
transform3x3InterpolateRowOf(const Transform3x3Sampling& s,
                             const OFX::Matrix3x3& H,
                             int y,
                             int x1,
                             int x2,
                             float* pixels)
{
    // with Black Outside, Supersampling, Exact, Feline and Rows give their filters (with the derivatives) to the output
    // pixels that they reach from the image of the source, and beyond, black where it is scaled down, else the plain
    // filter (ofxsFilterEdgeCovers), but Rows, which keeps its own. Impulse and None read one pixel at every scale (no
    // edge).
    // the edge (transform3x3EdgeCutOf), from the caller or computed here
    const Transform3x3EdgeCut ownEdge = s.edgeCut ? Transform3x3EdgeCut() : transform3x3EdgeCutOf(s, H, filter);
    const Transform3x3EdgeCut& edge = s.edgeCut ? *s.edgeCut : ownEdge;
    bool edgeCut = edge.cut;
    // Rows (compat): what it knows of the row (OfxsFilterRowsCompatRow), and with Black Outside the reference's cut of the
    // edge instead (cutEdge: the pixels that meet the image of the source grown by one source pixel, ofxsFilterRowsCompatMeets)
    [[maybe_unused]] OfxsFilterRowsCompatRow compatRow;
    [[maybe_unused]] bool compatCut = false;
    [[maybe_unused]] OfxsFilterOutputQuad compatQuad = {};
    [[maybe_unused]] OfxRectI compatBox = {0, 0, 0, 0};
    const OfxsFilterRowsCompatRow* compat = nullptr;
    if constexpr (Traits::perspectiveLine || Traits::repeatEdgeX || Traits::cutEdge) {
        if (s.srcImg) {
            if constexpr (Traits::perspectiveLine) {
                if (s.rowsCross) {
                    compatRow.cross = *s.rowsCross;
                } else {
                    ofxsFilterRowsCrossOfRow(H, y, s.srcImg->getRegionOfDefinition(), s.rowsFormat, s.format, edge.boxed ? &edge.box : nullptr,
                                             &compatRow.cross);
                }
            }
            if constexpr (Traits::repeatEdgeX) {
                compatRow.repeatAlong = edge.repeatAlong;
            }
            if constexpr (Traits::zeroTaps) {
                compatRow.finite = s.rowsFinite;
            }
            if constexpr (Traits::cutEdge) {
                compatCut = transform3x3RowsCompatCuts(s, edge, filter);
                if (compatCut) {
                    compatQuad = edge.quad;
                    compatBox = edge.box;
                    edgeCut = false; // the cut replaces Rows' edge
                }
            }
            compat = &compatRow;
        }
    }
    const OfxsFilterEdge& rule = edge.rule;
    // Where that box exists, the derivatives are kept outside the source too: the filters reach the image from there,
    // which antialiases its edges. Without a box (a corner of the source behind the camera), the plain filter is kept
    // outside the source, which the RoD contains, except with Rows, which keeps the derivatives (also Rows' Impulse, whose
    // nearest pixel on the row's line reads black beyond the source).
    const bool keepJacobian = s.rows || edgeCut;
    const OfxRectI& jacobianBounds = keepJacobian ? kOfxsFilterAnywhere : s.srcBounds;
    // Rows (compat)'s cut: the pixels [compatX1, compatX2) of the row that meet the image of the source
    [[maybe_unused]] int compatX1 = x1, compatX2 = x1;
    if constexpr (Traits::cutEdge) {
        if (compatCut) {
            ofxsFilterRowsCompatRun(compatQuad, compatBox, y, x1, x2, &compatX1, &compatX2);
        }
    }
    const bool jacobianBlackOutside = !keepJacobian && s.blackOutside;
    // Box under a perspective, in every mode but None (Exact, Feline and Rows delegate Box to the supersampling): the
    // bounding box of the output pixel's projected corners (ofxsFilterInterpolate2DBoxCorners), not of its footprint
    // linearized at the centre, which reaches beyond the image of the pixel where the source is compressed, and so beyond
    // the source that a host fetches for a tile, whatever the RoI action can see (a transform that the host concatenates
    // from upstream). An affine H keeps the linearized footprint, which is then exact.
    const bool boxCorners = (filter == eFilterBox) && !s.none;
    // Rows' row buffer: the filter across the row of each source column, once per row (OfxsFilterRowsRow)
    std::optional< OfxsFilterRowsRow<PIX, nComponents, filter, Traits> > rowsRowStore;
    OfxsFilterRowsRow<PIX, nComponents, filter, Traits>* rowsRow = nullptr;
    if constexpr (ofxsFilterRadius(filter) > 0) {
        if ( s.rows && s.rowsScratch && s.srcImg && s.srcImg->getPixelData() ) {
            rowsRowStore.emplace(H, y, s.srcImg, s.blackOutside, s.clamp && ofxsFilterUsesClamp(filter), s.clampMode, s.clipNegative,
                                 s.rowsScratch, compat);
            rowsRow = &*rowsRowStore;
        }
    }
    // None and Impulse, except under Rows, don't use the derivatives: the source position only, without their four
    // divisions
    const bool positionOnly = !s.rows && ( s.none || (filter == eFilterImpulse) );
    // Bilinear and Cubic: the row without their pixel test (limit), then one vectorized test of the row, and the
    // pixels that are NaN again with it (a NaN made from infinite samples gives their limit, a NaN sample NaN); Rows
    // takes its own limits
    constexpr bool rowTest = !limit && !sample && ( (filter == eFilterBilinear) || (filter == eFilterCubic) );
    constexpr bool pixelLimit = !rowTest && !( sample && ( (filter == eFilterBilinear) || (filter == eFilterCubic) ) );
    [[maybe_unused]] float* const row = pixels;
    for (int x = x1; x < x2; ++x, pixels += nComponents) {
        double fx, fy, J[4] = { 0., 0., 0., 0. };
        OFX::Point3D t;
        bool ok = s.srcImg && ( positionOnly ? ofxsFilterTransformCentre(H, x, y, &fx, &fy, &t) :
                                ofxsFilterTransformPixel(H, x, y, jacobianBounds, jacobianBlackOutside, &fx, &fy, J) );
        if constexpr (Traits::cutEdge) {
            ok = ok && ( !compatCut || ( (compatX1 <= x) && (x < compatX2) ) );
        }
        if ( ok && edgeCut && !ofxsFilterEdgeCovers(rule, x, y, fx, fy, J) ) {
            // beyond the edge: black where it is scaled down (the widened filter gives 0), else the plain filter, as before
            // the edge; Rows keeps its own filter there, with the derivatives (along the rotated row), as at every pixel
            ok = !ofxsFilterEdgeBlack(rule, J) &&
                 ( s.rows || ofxsFilterTransformPixel(H, x, y, s.srcBounds, s.blackOutside, &fx, &fy, J) );
        }
        if (!ok) {
            // the back-transformed point is at infinity (==0) or behind the camera (<0), or beyond the edge
            for (int c = 0; c < nComponents; ++c) {
                pixels[c] = 0;
            }
        } else if constexpr ( ofxsFilterUsesClamp(filter) ) {
            if (s.clamp) {
                transform3x3Interpolate<PIX, nComponents, filter, true, Traits, pixelLimit>(s, fx, fy, J, pixels, rowsRow, compat);
            } else {
                transform3x3Interpolate<PIX, nComponents, filter, false, Traits, pixelLimit>(s, fx, fy, J, pixels, rowsRow, compat);
            }
        } else if ( !boxCorners || !ofxsFilterInterpolate2DBoxCorners<PIX, nComponents>(H, x, y, fx, fy, J, s.srcImg, s.blackOutside, pixels) ) {
            transform3x3Interpolate<PIX, nComponents, filter, false, Traits, pixelLimit>(s, fx, fy, J, pixels, rowsRow, compat);
        }
    }
    if constexpr (rowTest) {
        if (s.rows) {
            return;
        }
        const int n = (x2 - x1) * nComponents;
        const bool nan = ofxsFilterAnyNaN( row, (size_t)n );
        if ( UNLIKELY(nan) ) {
            for (int x = x1; x < x2; ++x) {
                float* p = &row[(size_t)(x - x1) * nComponents];
                const bool pixelNaN = ofxsFilterAnyNaN<nComponents>(p);
                if (pixelNaN) {
                    transform3x3InterpolateRowOf<PIX, nComponents, filter, Traits, true>(s, H, y, x, x + 1, p);
                }
            }
        }
    }
}

// The kernel of Transform3x3Processor (transform3x3InterpolateRowOf): Rows (compat) or every other mode. sample: Bilinear
// and Cubic without their row test, for the motion blur's samples, whose mean the motion blur tests.
template <class PIX, int nComponents, FilterEnum filter, bool sample = false>
void
transform3x3InterpolateRow(const Transform3x3Sampling& s,
                           const OFX::Matrix3x3& H,
                           int y,
                           int x1,
                           int x2,
                           float* pixels)
{
    if (s.rowsCompat) {
        transform3x3InterpolateRowOf<PIX, nComponents, filter, OfxsFilterRowsCompatTraits, false, sample>(s, H, y, x1, x2, pixels);
    } else {
        transform3x3InterpolateRowOf<PIX, nComponents, filter, OfxsFilterRowsTraits, false, sample>(s, H, y, x1, x2, pixels);
    }
}

// The filters whose interpolation at a source pixel centre (dx = dy = 0 in ofxsFilterInterpolate2D) gives
// that pixel where the samples it reads are finite: the neighbours' weights are exactly 0 (#313; ofxsFilterBCWeights;
// for the sinc-based filters since #317, see ofxsFilterSincWeights). Not the smoothing filters (Mitchell, Parzen,
// Notch average the centre with its neighbours), nor Box (an area).
constexpr bool
transform3x3FilterCopiesPixels(FilterEnum filter)
{
    return filter == eFilterImpulse || filter == eFilterBilinear || filter == eFilterCubic || filter == eFilterKeys ||
           filter == eFilterSimon || filter == eFilterRifman || filter == eFilterLanczos4 || filter == eFilterLanczos6 ||
           filter == eFilterSinc4;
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

// Rows (compat) through the pixel map m: whether the copy is its render on a source whose samples are not all finite.
// Rows (compat) reads the samples of weight 0 along the row unless one step along the output row is one source pixel
// forward (ofxsFilterRowsZeroTapsPixel): the row follows the source rows (xx != 0) with xx = 1, or its columns with
// yx = 1; across it, the line has no slope. Impulse reads none.
inline bool
transform3x3PixelMapCopiesRowsCompat(const Transform3x3PixelMap& m,
                                     FilterEnum filter)
{
    return (filter == eFilterImpulse) || ( ( (m.xx != 0) ? m.xx : m.yx ) == 1 );
}

// One axis of ofxsFilterInterpolate2D (see its comment) at a source position (fx or fy): its taps (clamped to the
// bounds without Black Outside), the position d between them, and the weights of the (B, C) cubic and sinc-based
// filters, which ofxsFilterInterpolate2D computes with the same functions (ofxsFilterBCWeights, ofxsFilterSincAxis).
// At most 6 taps (Lanczos6).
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
            if constexpr ( ofxsFilterIsBC(filter) ) {
                ofxsFilterBCWeights<filter>(a->d, a->w);
            }
        }
    }

    // the interpolation of the samples v at the taps of a (clamp: the plug-in's Clamp, true only for the filters
    // that use it, see transform3x3TwoPassRowsOf; limit: the limit of the sum where it is NaN, see
    // ofxsFilterWeightedSum and OfxsFilterLimit)
    template <bool clamp, bool limit = true>
    static double interpolate(const Transform3x3Axis& a,
                              const double (&v)[n])
    {
        if constexpr ( (filter == eFilterBilinear) || (filter == eFilterCubic) ) {
            // with limit, on the limits of the samples (OfxsFilterLimit)
            typedef typename std::conditional<limit, OfxsFilterLimit, double>::type T;
            const T Ic = v[0], In = v[1];

            return ofxsFilterLimitValue( (filter == eFilterBilinear) ? ofxsFilterLinear<T, false>(Ic, In, a.d) :
                                         ofxsFilterCubic<T, false>(Ic, In, a.d, clamp) );
        } else {
            // the weighted sum of the taps, clamped to the two nearest (as ofxsFilterSeparable2D)
            return ofxsFilterWeightedSum<n, clamp, limit>(a.w, v);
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
    // across's NaN values, made from infinite samples, replaced by their limits
    void (*acrossLimit[2])(const PIX* row, int x1, int x2, const Transform3x3Axis* a, int n, double* out);
    // out[r * nComponents + c], r < rows: across at a of the source rows row, row + rowBytes, ... (inside the
    // bounds): one call per output row in the swapped path, instead of one per source row (#323)
    void (*acrossRows[2])(const PIX* row, std::ptrdiff_t rowBytes, int rows, int x1, int x2, const Transform3x3Axis& a, double* out);
    // pixels[x * nComponents + c], x < n: the interpolation along y at a of the rows h[0] ... h[taps - 1]
    // (true if a pixel is NaN: the caller replaces the NaN values of the rows h, acrossLimit, then calls downLimit)
    bool (*down[2])(const double* const* h, const Transform3x3Axis& a, int n, float* pixels);
    void (*downLimit[2])(const double* const* h, const Transform3x3Axis& a, int n, float* pixels);
    // pixels[x * nComponents + c], x < n: the interpolation along y at a[x] of the rows v of the source rows
    // [jlo, jhi], and outside them of outside
    void (*gather[2])(const double* v, int jlo, int jhi, double outside, const Transform3x3Axis* a, int n, float* pixels);
    // Rows (or Rows (compat)) for an affine axis-aligned inverse transform H, the rows of window into out
    // (transform3x3RenderRowsAligned): false, and nothing rendered, where it doesn't apply
    bool (*rowsAligned)(const Transform3x3Sampling& s, const OFX::Matrix3x3& H, const OfxRectI& window, OfxsFilterPrefilterOutput& out);
};

template <class PIX, int nComponents, FilterEnum filter, bool clamp>
struct Transform3x3TwoPassSteps
{
    typedef Transform3x3AxisOf<filter> Of;

    // The values out[i * nComponents + c], i < n, that the plain sums made NaN, computed again by value(i, c) with the
    // limits of the sums (ofxsFilterWeightedSum): one vectorized test of the results, out of the sums' loops
    template <class T, class Value>
    static void repairNaN(T* out,
                          int n,
                          const Value& value)
    {
        const bool nan = ofxsFilterAnyNaN( out, (size_t)(n * nComponents) );
        if ( UNLIKELY(nan) ) {
            for (int i = 0; i < n * nComponents; ++i) {
                if ( std::isnan(out[i]) ) {
                    out[i] = value(i / nComponents, i % nComponents);
                }
            }
        }
    }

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

    // across without its NaN test (transform3x3RenderTwoPass tests the output row, and calls acrossLimit on the rows
    // that it read where a pixel is NaN), or with it (test, acrossRows), or only the test and the limits (repair)
    template <bool test, bool repair = false>
    static void acrossOf(const PIX* row,
                         int x1,
                         int x2,
                         const Transform3x3Axis* a,
                         int n,
                         double* out)
    {
        const auto value = [&](int k, int c, auto limit) {
            double v[Of::n];
            for (int i = 0; i < Of::n; ++i) {
                const int t = a[k].tap[i];
                v[i] = ( row && (x1 <= t) && (t < x2) ) ? (double)row[(size_t)(t - x1) * nComponents + c] : 0.;
            }

            return Of::template interpolate<clamp, decltype(limit)::value>(a[k], v);
        };
        if constexpr (!repair) {
            for (int k = 0; k < n; ++k) {
                for (int c = 0; c < nComponents; ++c) {
                    out[(size_t)k * nComponents + c] = value(k, c, std::false_type());
                }
            }
        }
        if constexpr (test || repair) {
            repairNaN(out, n, [&](int k, int c) { return value(k, c, std::true_type()); });
        }
    }

    static void across(const PIX* row,
                       int x1,
                       int x2,
                       const Transform3x3Axis* a,
                       int n,
                       double* out)
    {
        acrossOf<false>(row, x1, x2, a, n, out);
    }

    NEVER_INLINE static void acrossLimit(const PIX* row,
                                         int x1,
                                         int x2,
                                         const Transform3x3Axis* a,
                                         int n,
                                         double* out)
    {
        acrossOf<false, true>(row, x1, x2, a, n, out);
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
            acrossOf<true>( (const PIX*)( (const char*)row + r * rowBytes ), x1, x2, &a, 1, &out[(size_t)r * nComponents] );
        }
    }

    // down, or with repair the limits of its NaN pixels (downLimit); returns whether a pixel is NaN (without repair)
    template <bool repair>
    static bool downOf(const double* const* h,
                       const Transform3x3Axis& a,
                       int n,
                       float* pixels)
    {
        const auto value = [&](int x, int c, auto limit) {
            double v[Of::n];
            for (int k = 0; k < Of::n; ++k) {
                v[k] = h[k][(size_t)x * nComponents + c];
            }

            return (float)Of::template interpolate<clamp, decltype(limit)::value>(a, v);
        };
        if constexpr (repair) {
            repairNaN(pixels, n, [&](int x, int c) { return value(x, c, std::true_type()); });

            return false;
        } else {
            for (int x = 0; x < n; ++x) {
                for (int c = 0; c < nComponents; ++c) {
                    pixels[(size_t)x * nComponents + c] = value(x, c, std::false_type());
                }
            }
            const bool nan = ofxsFilterAnyNaN( pixels, (size_t)(n * nComponents) );

            return nan;
        }
    }

    static bool down(const double* const* h,
                     const Transform3x3Axis& a,
                     int n,
                     float* pixels)
    {
        return downOf<false>(h, a, n, pixels);
    }

    NEVER_INLINE static void downLimit(const double* const* h,
                                       const Transform3x3Axis& a,
                                       int n,
                                       float* pixels)
    {
        downOf<true>(h, a, n, pixels);
    }

    static void gather(const double* rows,
                       int jlo,
                       int jhi,
                       double outside,
                       const Transform3x3Axis* a,
                       int n,
                       float* pixels)
    {
        const auto value = [&](int x, int c, auto limit) {
            double v[Of::n];
            for (int k = 0; k < Of::n; ++k) {
                const int j = a[x].tap[k];
                v[k] = ( (jlo <= j) && (j <= jhi) ) ? rows[(size_t)(j - jlo) * nComponents + c] : outside;
            }

            return (float)Of::template interpolate<clamp, decltype(limit)::value>(a[x], v);
        };
        for (int x = 0; x < n; ++x) {
            for (int c = 0; c < nComponents; ++c) {
                pixels[(size_t)x * nComponents + c] = value(x, c, std::false_type());
            }
        }
        repairNaN(pixels, n, [&](int x, int c) { return value(x, c, std::true_type()); });
    }
};

// Rows and Rows (compat) for an inverse transform H that is affine and axis-aligned (ofxsFilterIsAffine,
// ofxsFilterIsAxisAligned), without motion blur: the rows of window, the pixels of transform3x3InterpolateRow within a
// few units in the last place (the same sums in the same order, which the compiler may fuse differently), into out.
// There the source position along the rows depends on x only, so each output column's taps along the row are computed
// once per window (OfxsFilterRowsRow::alongOf), not at each pixel, and each row's columns once per run of pixels
// (OfxsFilterRowsRow::interpolateAligned): where the image is not scaled down, the cost per pixel was 4 to 5 times that
// of the two-pass render of the other options. With Black Outside, the pixels beyond the edge are black where
// transform3x3InterpolateRow makes them black (ofxsFilterEdgeBlack; with Rows (compat), its cut of the edge,
// ofxsFilterRowsCompatMeets, and its taps along the row repeat the source's edge where transform3x3InterpolateRow's
// do). Traits: the variant of Rows. False, and nothing rendered, where it doesn't apply.
template <class PIX, int nComponents, FilterEnum filter, class Traits>
bool
transform3x3RenderRowsAlignedOf(const Transform3x3Sampling& s,
                                const OFX::Matrix3x3& H,
                                const OfxRectI& window,
                                OfxsFilterPrefilterOutput& out)
{
    if ( !s.rows || !s.srcImg || !s.srcImg->getPixelData() || !ofxsFilterIsAffine(H) || !ofxsFilterIsAxisAligned(H) ||
         (window.x1 >= window.x2) || (window.y1 >= window.y2) ) {
        return false;
    }
    const Transform3x3EdgeCut edge = s.edgeCut ? *s.edgeCut : transform3x3EdgeCutOf(s, H, filter);
    const bool clamp = s.clamp && ofxsFilterUsesClamp(filter);
    // Rows (compat), as transform3x3InterpolateRowOf: whether the taps along the row repeat the edge, and with Black
    // Outside its cut instead of Rows' edge (an affine H has no widths of perspective)
    [[maybe_unused]] OfxsFilterRowsCompatRow compatRow;
    const OfxsFilterRowsCompatRow* compat = nullptr;
    bool compatCut = false;
    if constexpr (Traits::repeatEdgeX || Traits::cutEdge) {
        static_assert(Traits::repeatEdgeX && Traits::cutEdge, "the variants of Rows have all of these or none");
        compatRow.repeatAlong = edge.repeatAlong;
        if constexpr (Traits::zeroTaps) {
            compatRow.finite = s.rowsFinite;
        }
        compat = &compatRow;
        compatCut = transform3x3RowsCompatCuts(s, edge, filter);
    }
    const bool edgeCut = edge.cut && !compatCut;
    OfxsFilterRowsScratch scratch;
    typedef OfxsFilterRowsRow<PIX, nComponents, filter, Traits> Row;
    typename Row::Along along;
    {
        Row first(H, window.y1, s.srcImg, s.blackOutside, clamp, s.clampMode, s.clipNegative, &scratch, compat);
        if ( !first.alongOf(H, window.x1, window.x2, window.y1, &along) ) {
            return false;
        }
    }
    const int w = window.x2 - window.x1;
    std::vector<float> pixels( (size_t)w * nComponents );
    std::vector<unsigned char> black( (edgeCut || compatCut) ? w : 0 );
    for (int y = window.y1; y < window.y2; ++y) {
        if ( out.abort() ) {
            break;
        }
        double fx, fy, J[4];
        ofxsFilterTransformPixel(H, window.x1, y, kOfxsFilterAnywhere, false, &fx, &fy, J);
        // beyond the edge where it is scaled down, or beyond Rows (compat)'s cut: black (transform3x3InterpolateRowOf),
        // and its columns are not computed; a row that is all black is not filtered at all
        bool any = black.empty();
        if (compatCut) {
            int xa, xb;
            ofxsFilterRowsCompatRun(edge.quad, edge.box, y, window.x1, window.x2, &xa, &xb);
            for (int i = 0; i < w; ++i) {
                black[i] = (window.x1 + i < xa) || (window.x1 + i >= xb);
            }
            any = (xa < xb);
        } else if (edgeCut) {
            const bool blackJ = ofxsFilterEdgeBlack(edge.rule, J);
            for (int i = 0; i < w; ++i) {
                black[i] = blackJ && !ofxsFilterEdgeCovers(edge.rule, window.x1 + i, y, along.fx[i], fy, J);
                any = any || !black[i];
            }
        }
        if (any) {
            Row row(H, y, s.srcImg, s.blackOutside, clamp, s.clampMode, s.clipNegative, &scratch, compat);
            row.interpolateAligned(along, window.x1, window.x2, fy, J, black.empty() ? nullptr : black.data(), pixels.data());
        } else {
            std::fill(pixels.begin(), pixels.end(), 0.f);
        }
        out.row(y, window.x1, window.x2, pixels.data());
    }

    return true;
}

// transform3x3RenderRowsAlignedOf for the variant of Rows of s (Rows or Rows (compat))
template <class PIX, int nComponents, FilterEnum filter>
bool
transform3x3RenderRowsAligned(const Transform3x3Sampling& s,
                              const OFX::Matrix3x3& H,
                              const OfxRectI& window,
                              OfxsFilterPrefilterOutput& out)
{
    if constexpr (ofxsFilterRadius(filter) == 0) {
        unused(s);
        unused(H);
        unused(window);
        unused(out);

        return false;
    } else if (s.rowsCompat) {
        return transform3x3RenderRowsAlignedOf<PIX, nComponents, filter, OfxsFilterRowsCompatTraits>(s, H, window, out);
    } else {
        return transform3x3RenderRowsAlignedOf<PIX, nComponents, filter, OfxsFilterRowsTraits>(s, H, window, out);
    }
}

// The steps of a filter (taps 0 for Impulse and Box, which are not interpolations)
template <class PIX, int nComponents, FilterEnum filter>
Transform3x3TwoPassRows<PIX, nComponents>
transform3x3TwoPassRowsOf()
{
    if constexpr ( !ofxsFilterIsKernel(filter) ) {
        return Transform3x3TwoPassRows<PIX, nComponents>{ 0, false, nullptr, { nullptr, nullptr }, { nullptr, nullptr }, { nullptr, nullptr }, { nullptr, nullptr }, { nullptr, nullptr }, { nullptr, nullptr }, nullptr };
    } else {
        typedef Transform3x3TwoPassSteps<PIX, nComponents, filter, false> S;
        // [1], clamped: the clamped steps for the filters that use Clamp; for the others, the same steps as [0],
        // never used (transform3x3RenderTwoPass tests k.clamps)
        typedef Transform3x3TwoPassSteps<PIX, nComponents, filter, ofxsFilterUsesClamp(filter)> Sc;

        return Transform3x3TwoPassRows<PIX, nComponents>{ Transform3x3AxisOf<filter>::n, ofxsFilterUsesClamp(filter), &S::axes,
                                                          { &S::across, &Sc::across }, { &S::acrossLimit, &Sc::acrossLimit },
                                                          { &S::acrossRows, &Sc::acrossRows }, { &S::down, &Sc::down },
                                                          { &S::downLimit, &Sc::downLimit }, { &S::gather, &Sc::gather },
                                                          &transform3x3RenderRowsAligned<PIX, nComponents, filter> };
    }
}

// The render of window for an inverse transform H that is axis-aligned or swaps the axes
// (ofxsFilterPrefilterIsSeparable) and that scales no pixel down (or, with None, see renderTwoPass), in two passes
// (#314): each output pixel is ofxsFilterInterpolate2D at its source position, which interpolates the source rows along
// x, then the results along y. Here fx depends on one output coordinate and fy on the other, so the interpolations
// along x are shared: per source row, by the output rows that read it (axis-aligned), or per output row, by its pixels
// (axes swapped). The same operations on the same values, so the same result within a few units in the last place (the
// compiler may fuse the multiply-adds of the two renders differently). One render per depth and component count: the
// filter's steps (k) are called once per line.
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
    const int W = window.x2 - window.x1;
    double fx, fy, J[4];
    // the source axis of the output columns: x (axis-aligned) or y (swapped)
    std::vector<double> f(W);
    for (int x = window.x1; x < window.x2; ++x) {
        ofxsFilterTransformPixel(H, x, window.y1, kOfxsFilterAnywhere, false, &fx, &fy, J);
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
        bool limits[6]; // the slot's NaN values are replaced by their limits (acrossLimit)
        for (int i = 0; i < T; ++i) {
            cached[i] = LLONG_MIN;
            limits[i] = false;
        }
        for (int y = window.y1; y < window.y2; ++y) {
            if ( out.abort() ) {
                break;
            }
            ofxsFilterTransformPixel(H, window.x1, y, kOfxsFilterAnywhere, false, &fx, &fy, J);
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
                    limits[slot] = false;
                }
                h[i] = hs;
            }
            // a NaN pixel: the limits of the NaN values of the rows it read (each row once), then of the pixels
            if ( UNLIKELY( k.down[clamp](h, ay, W, pixels.data()) ) ) {
                for (int i = 0; i < T; ++i) {
                    const int j = ay.tap[i];
                    const int slot = (int)( ( (long long)j % T + T ) % T );
                    if (!limits[slot]) {
                        k.acrossLimit[clamp](srcRow(j), b.x1, b.x2, cols.data(), W, &rows[(size_t)slot * W * nComponents]);
                        limits[slot] = true;
                    }
                }
                k.downLimit[clamp](h, ay, W, pixels.data());
            }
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
            ofxsFilterTransformPixel(H, window.x1, y, kOfxsFilterAnywhere, false, &fx, &fy, J);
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

// The render of Transform3x3Plugin, one class per depth and component count. It renders row by row: the
// kernel (transform3x3InterpolateRow, chosen per filter by Transform3x3Plugin's render) fills a row of float
// pixels, and row() sets its negative values to 0 if eFilterClampNegative's Clamp is on, then mixes it with the
// source and masks it into the destination image (ofxsMaskMix), masked if the plug-in is. The two-pass
// prefilter (OfxsFilterPrefilterSeparable) writes its rows through the same row().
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
                          bool clamp,
                          InterpolateRow sampleRow = nullptr)
        : Transform3x3ProcessorBase(instance, filter, clamp)
        , _interpolateRow(interpolateRow)
        , _sampleRow(sampleRow ? sampleRow : interpolateRow)
        , _twoPassRows(twoPassRows)
        , _masked(masked)
    {
        assert(interpolateRow);
    }

private:
    const InterpolateRow _interpolateRow;
    const InterpolateRow _sampleRow; // the motion blur's samples (transform3x3InterpolateRow with sample)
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
    // eFilterClampNegative at the identity (setPassThrough): the source passes through, whatever the filter, Clamp
    // and Deringing, as the reference host's Transform does; Clamp then only sets its negative values to 0 (row()),
    // before the mask and Mix (renderPixelCopy with anyFilter)
    bool passesThrough() const
    {
        return _passThrough;
    }

    bool rendersInBands() const
    {
        const OFX::Matrix3x3& H = _invtransform[0];

        // Rows renders row by row (its row buffer, the aligned path or a copy), whatever H, and so does the
        // pass-through: blocks
        return (_motionblur == 0.) && !ofxsFilterDownscaleIsRows(_downscale) && !passesThrough() &&
               ( ofxsFilterPrefilterIsSeparable(H) || ( _prefilter && (_downscale == eFilterDownscaleFeline) && ofxsFilterIsAffine(H) ) );
    }

    void multiThreadProcessImages(const OfxRectI& procWindow, const OfxPointD& rs) OVERRIDE
    {
        unused(rs);
        assert(_invtransform);
        // keep rendersInBands() in step with this dispatch
        if ( passesThrough() && renderPixelCopy(procWindow, true) ) {
            return;
        }
        if (_motionblur == 0.) { // no motion blur
            if ( ofxsFilterDownscaleIsRows(_downscale) ) {
                // every pixel is ofxsFilterInterpolate2DRows(), which copies the pixels of a pixel map too
                if ( !renderPixelCopy(procWindow) && !renderRowsAligned(procWindow) ) {
                    renderRows(procWindow);
                }
            } else if ( !renderPixelCopy(procWindow) && !renderTwoPass(procWindow) && !renderPrefiltered(procWindow) ) {
                renderRows(procWindow);
            }
        } else { // motion blur
            renderRowsMotionBlur(procWindow);
        }
    } // multiThreadProcessImages

    // the output rows: ofxsMaskMix() of the pixels [x1, x2) of row y into the destination image, masked if
    // the plug-in is (OfxsFilterPrefilterOutput), after eFilterClampNegative's clip (Clamp)
    void row(int y,
             int x1,
             int x2,
             const float* pixels) OVERRIDE
    {
        if (_clipNegative) {
            // eFilterClampNegative's Clamp: every render path writes its rows here, so this is the one place where that
            // mode's output is set to 0 where negative, before the mask and Mix; in chunks on the stack, since every
            // thread writes its rows through the same processor
            constexpr int chunk = 256;
            float clipped[chunk * nComponents];
            for (int a = x1; a < x2; a += chunk) {
                const int b = (std::min)(x2, a + chunk);
                const float* p = pixels + (size_t)(a - x1) * nComponents;
                std::copy(p, p + (size_t)(b - a) * nComponents, clipped);
                ofxsFilterClipNegative( clipped, (b - a) * nComponents );
                maskMixRows(y, a, b, clipped);
            }

            return;
        }
        maskMixRows(y, x1, x2, pixels);
    }

    // the mask and Mix of the row's pixels from x1 to x2, written to the destination
    void maskMixRows(int y,
                     int x1,
                     int x2,
                     const float* pixels) const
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
            ofxsMaskMix<PIX, nComponents, maxValue, masked>(pixels, x, y, _srcImg, _domask, _maskImg, (float)_mix, _maskInvert, dstPix, _maskFringe, _maskClamp,
                                                           _mixClamp);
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

    // What the interpolation reads, for the inverse transform H: None also where the downscale filtering renders as None
    // (rendersAsNone), which the renders without motion blur decide here, once; with motion blur (no H), the
    // downscale filtering as it is
    Transform3x3Sampling sampling(const OFX::Matrix3x3* H = nullptr) const
    {
        Transform3x3Sampling s{ _srcImg, _srcImg ? _srcImg->getBounds() : OfxRectI{0, 0, 0, 0}, _blackOutside, _prefilter, _clamp,
                                _downscale == eFilterDownscaleFeline };
        s.rows = ofxsFilterDownscaleIsRows(_downscale);
        s.rowsCompat = (_downscale == eFilterDownscaleRowsCompat);
        s.rowsFormat = _rowsFormat;
        s.format = _rowsFormatBox;
        s.none = H ? rendersAsNone(*H) : (_downscale == eFilterDownscaleNone);
        s.clampMode = _clampMode;
        s.clipNegative = _clipNegative;
        s.edgeGrows = _edgeGrows;

        return s;
    }

    // Rows (compat): whether the source pixels that procWindow may read are all finite and tame (transform3x3RowsFootprint,
    // transform3x3SourceTame), tested by each thread for its window (Transform3x3Sampling::rowsFinite). True without a
    // test for Impulse and Box, which read no sample of weight 0 and have no residue.
    bool rowsFiniteIn(const OfxRectI& procWindow) const
    {
        if ( (_downscale != eFilterDownscaleRowsCompat) || !_srcImg || !_srcImg->getPixelData() ) {
            return false;
        }
        if ( (_filter == eFilterImpulse) || (_filter == eFilterBox) ) {
            return true;
        }
        const OfxRectI b = _srcImg->getBounds();
        if ( (b.x1 >= b.x2) || (b.y1 >= b.y2) ) {
            return true;
        }
        const OfxRectI r = transform3x3RowsFootprint(_invtransform, _invtransformsize, _filter, procWindow, b,
                                                     _srcImg->getRegionOfDefinition());

        return transform3x3SourceTame<PIX, nComponents>(_srcImg, r);
    }

    // a row of float pixels as wide as procWindow
    static std::vector<float> rowBuffer(const OfxRectI& procWindow)
    {
        return std::vector<float>( (size_t)(std::max)(0, procWindow.x2 - procWindow.x1) * nComponents );
    }

    // An axis-aligned or axis-swapping transform (ofxsFilterPrefilterIsSeparable) that scales no pixel down,
    // with any Downscale Filtering but Rows and Rows (compat), or with None an axis-aligned one at any scale, or an
    // axis-swapping one whose output rows are scaled by 1/T or more (T taps per axis): every pixel is then
    // ofxsFilterInterpolate2D, rendered in two passes (transform3x3RenderTwoPass, #314). The transforms that
    // scale down are otherwise rendered by renderPrefiltered() (Exact and Feline) or per pixel
    // (supersampling, and None with the axes swapped and the output rows scaled by less than 1/T). False if
    // not rendered.
    bool renderTwoPass(const OfxRectI& procWindow)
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
        ofxsFilterTransformPixel(H, procWindow.x1, procWindow.y1, kOfxsFilterAnywhere, false, &fx, &fy, J);
        // None is one sample per pixel at every scale: in two passes when axis-aligned, which read T source rows per
        // output row (T taps). With the axes swapped, the second pass reads every source row of the window's columns:
        // about d W rows per output row, for W the window's width and d = |Jx| the source pixels per output pixel along
        // the output rows, against T^2 W taps per output row rendered per pixel. So two passes up to d = T, per pixel
        // beyond it (the same output within a few ulp). T is a conservative bound: per pixel also computes the T^2
        // weights at every pixel, so the sinc filters stay faster in two passes up to about d = 2T. Measured with Cubic
        // (T = 2) and Lanczos6 (T = 6): at 1/2, Lanczos6 in two passes is 7x faster than per pixel; at 1/32, per pixel
        // is 6x (Lanczos6) to 21x (Cubic) faster than two passes. The other options render as None where they scale
        // nothing down (rendersAsNone).
        const Transform3x3Sampling sH = sampling(&H);
        const bool none = sH.none &&
                          ( ofxsFilterIsAxisAligned(H) ||
                            ( J[0] * J[0] + J[2] * J[2] <= (double)_twoPassRows.taps * _twoPassRows.taps ) );
        const bool down = !none && ( _prefilter ?
                          ofxsFilterScalesDown(J) :
                          ( (J[0] * J[0] + J[2] * J[2] > 1.) || (J[1] * J[1] + J[3] * J[3] > 1.) ) );
        if (down) {
            return false;
        }
        transform3x3RenderTwoPass<PIX, nComponents>(sH, H, procWindow, _twoPassRows, *this);

        return true;
    }

    // Rows (or Rows (compat)) for an affine axis-aligned transform (transform3x3RenderRowsAligned): renderRows' pixels,
    // with each output column's taps along the rows computed once. False if not rendered.
    bool renderRowsAligned(const OfxRectI& procWindow)
    {
        if (!_twoPassRows.rowsAligned) {
            return false;
        }
        const OFX::Matrix3x3& H = _invtransform[0];
        Transform3x3Sampling s = sampling(&H);
        s.rowsFinite = rowsFiniteIn(procWindow);
        const Transform3x3EdgeCut edgeCut = transform3x3EdgeCutOf(s, H, _filter);
        s.edgeCut = &edgeCut;

        return _twoPassRows.rowsAligned(s, H, procWindow, *this);
    }

    // A pixel map (Transform3x3PixelMap) with a filter that interpolates the pixels (transform3x3FilterCopiesPixels):
    // the render copies the source pixels, at scale 1 (#313), the output of renderPrefiltered() and renderRows() where
    // no sample is NaN or -0: infinite samples are copied, as the interpolation's limits give them (a zero weight
    // ignores its sample, OfxsFilterLimit). NaN and -0 samples are copied as they are, where the interpolation would
    // spread a NaN (0 x NaN) over its neighbours' taps and give +0 for -0: a copy copies. Rows (compat) spreads NaN and
    // infinite samples as the reference does (its samples of weight 0): it copies only where it reads none, or where
    // the samples it may read are tame (transform3x3PixelMapCopiesRowsCompat, rowsFiniteIn). False if not rendered.
    // anyFilter (passesThrough): the identity map, whatever the filter (the inverse transform may then differ from the
    // identity by rounding, e.g. once the PAR is applied).
    bool renderPixelCopy(const OfxRectI& procWindow,
                         bool anyFilter = false)
    {
        Transform3x3PixelMap m = { 1, 0, 0, 1, 0, 0 }; // xx, xy, yx, yy, x0, y0: the identity
        if ( ( !anyFilter && !transform3x3FilterCopiesPixels(_filter) ) || !_srcImg || !_srcImg->getPixelData() ||
             (procWindow.x1 >= procWindow.x2) || (procWindow.y1 >= procWindow.y2) ||
             ( !anyFilter && !transform3x3PixelMapOf(_invtransform[0], &m) ) ) {
            return false;
        }
        if ( !anyFilter && (_downscale == eFilterDownscaleRowsCompat) && !transform3x3PixelMapCopiesRowsCompat(m, _filter) &&
             !rowsFiniteIn(procWindow) ) {
            return false;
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
            row(y, procWindow.x1, procWindow.x2, pixels.data());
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
    bool renderPrefiltered(const OfxRectI& procWindow)
    {
        if ( !_prefilter || !ofxsFilterIsKernel(_filter) || !_srcImg || !_srcImg->getPixelData() ) {
            return false;
        }
        const OFX::Matrix3x3& H = _invtransform[0];
        if ( ofxsFilterPrefilterIsSeparable(H) ) {
            OfxsFilterPrefilterSeparable<PIX, nComponents> s(H, _srcImg, _blackOutside, _filter, _clamp, procWindow, _downscale,
                                                             _edgeGrows, _clampMode);
            s.render(*this);

            return true;
        }
        if ( (_downscale == eFilterDownscaleFeline) && ofxsFilterIsAffine(H) ) {
            OfxsFilterFelineLazy<PIX, nComponents> a(H, _srcImg, _blackOutside, _filter, _clamp, procWindow, _edgeGrows, _clampMode);
            if ( a.lazy() ) {
                a.render(*this);

                return true;
            }
        }

        return false;
    }

    // the render without motion blur, row by row
    void renderRows(const OfxRectI &procWindow)
    {
        const OFX::Matrix3x3 & H = _invtransform[0];
        OfxsFilterFelineGaussCache felineCache; // this thread's
        OfxsFilterRowsScratch rowsScratch; // this thread's
        Transform3x3Sampling s = sampling(&H);
        s.felineCache = &felineCache;
        s.rowsScratch = &rowsScratch;
        s.rowsFinite = rowsFiniteIn(procWindow);
        const Transform3x3EdgeCut edgeCut = transform3x3EdgeCutOf(s, H, _filter); // once, not per row
        s.edgeCut = &edgeCut;
        std::vector<float> pixels = rowBuffer(procWindow);

        for (int y = procWindow.y1; y < procWindow.y2; ++y) {
            if ( _effect.abort() ) {
                break;
            }
            _interpolateRow(s, H, y, procWindow.x1, procWindow.x2, pixels.data());
            row(y, procWindow.x1, procWindow.x2, pixels.data());
        }
    } // renderRows
    // the render with motion blur, row by row: the kernel is called per sample, for one pixel
    void renderRowsMotionBlur(const OfxRectI &procWindow)
    {
        float tmpPix[nComponents];
        const double maxErr2 = kTransform3x3ProcessorMotionBlurMaxError * kTransform3x3ProcessorMotionBlurMaxError; // maximum expected squared error
        const int maxIt = kTransform3x3ProcessorMotionBlurMaxIterations; // maximum number of iterations
        OfxsFilterFelineGaussCache felineCache; // this thread's
        Transform3x3Sampling s = sampling();
        s.felineCache = &felineCache;
        s.rowsFinite = rowsFiniteIn(procWindow);
        // the edge of each sample's transform (and with Rows (compat), what it knows of the transform), once, not per
        // pixel and sample
        std::vector<Transform3x3EdgeCut> edgeCuts;
        if (s.blackOutside || s.rowsCompat) {
            edgeCuts.reserve(_invtransformsize);
            for (std::size_t t = 0; t < _invtransformsize; ++t) {
                edgeCuts.push_back( transform3x3EdgeCutOf(s, _invtransform[t], _filter) );
            }
        }
        std::vector<float> pixels = rowBuffer(procWindow);
        // Rows (compat): the widths across the row of each sample's transform, computed at its first sample in the row
        std::vector<OfxsFilterRowsCross> rowsCrosses;
        std::vector<unsigned char> rowsCrossed;
        const bool crossPerRow = s.rowsCompat && s.srcImg;
        if (crossPerRow) {
            rowsCrosses.resize(_invtransformsize);
        }

        // Monte Carlo integration, starting with at least 13 regularly spaced samples, and then low discrepancy
        // samples from the van der Corput sequence.
        for (int y = procWindow.y1; y < procWindow.y2; ++y) {
            if ( _effect.abort() ) {
                break;
            }
            if (crossPerRow) {
                rowsCrossed.assign(_invtransformsize, 0);
            }

            float* pix = pixels.data();

            for (int x = procWindow.x1; x < procWindow.x2; ++x, pix += nComponents) {
                // the sample k of the pixel, whose seed is seedOf, into tmpPix; returns its transform
                bool replay = false; // the samples again, each with its limits
                const auto sampleAt = [&](int k,
                                          unsigned int seedOf,
                                          int minsamples) {
                    int t;
                    if (k < minsamples) {
                        // distribute the first samples evenly over the interval
                        t = (int)( ( k  + ofxsTransform3x3VanDerCorput2(seedOf) ) * _invtransformsize / (double)minsamples );
                    } else {
                        t = (int)(ofxsTransform3x3VanDerCorput2(seedOf) * _invtransformsize);
                    }
                    // NON-GENERIC TRANSFORM
                    s.edgeCut = edgeCuts.empty() ? nullptr : &edgeCuts[t];
                    if (crossPerRow) {
                        if (!rowsCrossed[t]) {
                            ofxsFilterRowsCrossOfRow(_invtransform[t], y, s.srcImg->getRegionOfDefinition(), s.rowsFormat, s.format,
                                                     edgeCuts[t].boxed ? &edgeCuts[t].box : nullptr, &rowsCrosses[t]);
                            rowsCrossed[t] = 1;
                        }
                        s.rowsCross = &rowsCrosses[t];
                    }
                    (replay ? _interpolateRow : _sampleRow)(s, _invtransform[t], y, x, x + 1, tmpPix);

                    return t;
                };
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
                const unsigned int seed0 = (unsigned int)( hash(hash( x + (unsigned int)(0x10000 * _motionblur) ) + y) );
                unsigned int seed = seed0;
                int sample = 0;
                const int minsamples = kTransform3x3ProcessorMotionBlurMinIterations; // minimum number of samples (at most maxIt/3
                int maxsamples = minsamples;
                while (sample < maxsamples) {
                    for (; sample < maxsamples; ++sample, ++seed) {
                        const int t = sampleAt(sample, seed, minsamples);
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
                // +inf and -inf samples, or an infinite sample of weight 0, made a NaN mean: the same samples again (a NaN
                // mean doesn't change their number), summed on their limits (OfxsFilterLimit)
                const bool nan = ofxsFilterAnyNaN<nComponents>(mean);
                if ( UNLIKELY(nan) && (sample > 0) ) {
                    OfxsFilterLimit lim[nComponents];
                    replay = true;
                    seed = seed0;
                    for (int k = 0; k < sample; ++k, ++seed) {
                        const int t = sampleAt(k, seed, minsamples);
                        const double w = _invtransformalpha ? _invtransformalpha[t] : 1.;
                        for (int c = 0; c < nComponents; ++c) {
                            lim[c] += w * OfxsFilterLimit(tmpPix[c]);
                        }
                    }
                    for (int c = 0; c < nComponents; ++c) {
                        if ( std::isnan(mean[c]) ) {
                            mean[c] = ( lim[c] / (_invtransformalpha ? acc : (double)sample) ).value();
                        }
                    }
                }
                for (int c = 0; c < nComponents; ++c) {
                    pix[c] = (float)mean[c];
                }
            }
            row(y, procWindow.x1, procWindow.x2, pixels.data());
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
