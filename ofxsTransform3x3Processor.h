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
#include <vector>

#include "ofxsProcessing.H"
#include "ofxsMatrix2D.h"
#include "ofxsFilter.h"
#include "ofxsMaskMix.h"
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
    bool _prefilter; // prefilter when scaling down, instead of supersampling
    bool _prefilterFast; // approximate the prefilter of the transforms that are not separable
    const FilterEnum _filter; // see getFilter()
    const bool _clamp; // the plug-in's Clamp, see getClamp()

public:

    Transform3x3ProcessorBase(OFX::ImageEffect &instance)
        : Transform3x3ProcessorBase(instance, eFilterCubic, false)
    {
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
        , _prefilter(false)
        , _prefilterFast(false)
        , _filter(filter)
        , _clamp(clamp)
    {
    }

    // The filter and Clamp of the render (the constructor's). Virtual only so that the subclasses that
    // still override them compile (openfx-misc's GodRays): nothing calls them.
    virtual FilterEnum getFilter() const
    {
        return _filter;
    }

    virtual bool getClamp() const
    {
        return _clamp;
    }

    /** @brief set the src image */
    void setSrcImg(const OFX::Image *v)
    {
        _srcImg = v;
    }

    /** @brief set the optional mask image */
    void setMaskImg(const OFX::Image *v,
                    bool maskInvert)
    {
        _maskImg = v; _maskInvert = maskInvert;
    }

    // Are we masking. We can't derive this from the mask image being set as NULL is a valid value for an input image
    void doMasking(bool v)
    {
        _domask = v;
    }

    // Prefilter when scaling down (ofxsFilterInterpolate2DPrefilter), instead of supersampling (default)
    void setPrefilter(bool v)
    {
        _prefilter = v;
    }

    // With the prefilter, approximate it for the transforms that are not separable (OfxsFilterPrefilterGrid)
    void setPrefilterFast(bool v)
    {
        _prefilterFast = v;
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


// What the interpolation of a render reads, the same for all its rows (transform3x3InterpolateRow)
struct Transform3x3Sampling
{
    const OFX::Image* srcImg; // NULL: every output pixel is 0
    OfxRectI srcBounds;
    bool blackOutside;
    bool prefilter; // ofxsFilterInterpolate2DPrefilter, else ofxsFilterInterpolate2DSuper
    bool clamp; // the plug-in's Clamp, used if the filter's kernel has negative weights (ofxsFilterUsesClamp)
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
    if constexpr (filter == eFilterImpulse) {
        ofxsFilterInterpolate2D<PIX, nComponents, filter, clamp>(fx, fy, s.srcImg, s.blackOutside, pix);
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
    for (int x = x1; x < x2; ++x, pixels += nComponents) {
        double fx, fy, J[4];
        if ( !s.srcImg || !ofxsFilterTransformPixel(H, x, y, s.srcBounds, s.blackOutside, &fx, &fy, J) ) {
            // the back-transformed point is at infinity (==0) or behind the camera (<0)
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

// The render of Transform3x3Plugin, one class per depth and component count. It renders row by row: the
// kernel (transform3x3InterpolateRow, chosen per filter by Transform3x3Plugin's render) fills a row of float
// pixels, and row() mixes it with the source and masks it into the destination image (ofxsMaskMix), masked
// if the plug-in is. The prefilter renders (OfxsFilterPrefilterSeparable, OfxsFilterPrefilterGrid) write
// their rows through the same row().
template <class PIX, int nComponents, int maxValue>
class Transform3x3Processor
    : public Transform3x3ProcessorBase
    , private OfxsFilterPrefilterOutput
{
public:
    typedef void (*InterpolateRow)(const Transform3x3Sampling& s, const OFX::Matrix3x3& H, int y, int x1, int x2, float* pixels);

    // interpolateRow is transform3x3InterpolateRow<PIX, nComponents, filter>
    Transform3x3Processor(OFX::ImageEffect &instance,
                          FilterEnum filter,
                          InterpolateRow interpolateRow,
                          bool masked,
                          bool clamp)
        : Transform3x3ProcessorBase(instance, filter, clamp)
        , _interpolateRow(interpolateRow)
        , _masked(masked)
    {
        assert(interpolateRow);
    }

private:
    const InterpolateRow _interpolateRow;
    const bool _masked;

    void multiThreadProcessImages(const OfxRectI& procWindow, const OfxPointD& rs) OVERRIDE
    {
        unused(rs);
        assert(_invtransform);
        if (_motionblur == 0.) { // no motion blur
            if ( !renderPrefiltered(procWindow) ) {
                renderRows(procWindow);
            }
        } else { // motion blur
            renderRowsMotionBlur(procWindow);
        }
    } // multiThreadProcessImages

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
        for (int x = x1; x < x2; ++x, dstPix += nComponents, pixels += nComponents) {
            ofxsMaskMix<PIX, nComponents, maxValue, masked>(pixels, x, y, _srcImg, _domask, _maskImg, (float)_mix, _maskInvert, dstPix);
        }
    }

    bool abort() OVERRIDE
    {
        return _effect.abort();
    }

    Transform3x3Sampling sampling() const
    {
        return Transform3x3Sampling{ _srcImg, _srcImg ? _srcImg->getBounds() : OfxRectI{0, 0, 0, 0}, _blackOutside, _prefilter, _clamp };
    }

    // a row of float pixels as wide as procWindow
    static std::vector<float> rowBuffer(const OfxRectI& procWindow)
    {
        return std::vector<float>( (size_t)(std::max)(0, procWindow.x2 - procWindow.x1) * nComponents );
    }

    // Prefilter Downscaling of procWindow, for the transforms that the prefilter renders by itself: in two
    // passes per output row or column for a scale-only or axis-swapping transform (OfxsFilterPrefilterSeparable,
    // the same result as per pixel), or with Fast Prefiltering for the other ones (renderPrefilteredUnaligned).
    // False if procWindow is to be rendered per pixel (renderRows). Impulse and Box are not kernel filters, and
    // are always rendered per pixel.
    bool renderPrefiltered(const OfxRectI& procWindow)
    {
        if ( !_prefilter || (_filter == eFilterImpulse) || (_filter == eFilterBox) || !_srcImg || !_srcImg->getPixelData() ) {
            return false;
        }
        const OFX::Matrix3x3& H = _invtransform[0];
        if ( ofxsFilterPrefilterIsSeparable(H) ) {
            OfxsFilterPrefilterSeparable<PIX, nComponents> s(H, _srcImg, _blackOutside, _filter, _clamp, procWindow);
            s.render(*this);

            return true;
        }
        if ( _prefilterFast && (ofxsFilterPrefilterGridMinArea(_filter) < HUGE_VAL) ) {
            renderPrefilteredUnaligned(procWindow);

            return true;
        }

        return false;
    }

    // Fast Prefiltering of a transform that is not separable (rotated, skewed, perspective): the grid
    // approximation of OfxsFilterPrefilterGrid, which writes its rows through row(). The only place that
    // calls it, to replace it with another prefilter of unaligned footprints.
    void renderPrefilteredUnaligned(const OfxRectI& procWindow)
    {
        OfxsFilterPrefilterGrid<PIX, nComponents> g(_invtransform[0], _srcImg, _blackOutside, _filter, _clamp);
        g.renderTiles(procWindow, *this);
    }

    // the render without motion blur, row by row
    void renderRows(const OfxRectI &procWindow)
    {
        const OFX::Matrix3x3 & H = _invtransform[0];
        const Transform3x3Sampling s = sampling();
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
        const Transform3x3Sampling s = sampling();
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
                        //int t = 0.5*(van_der_corput<2>(seed1) + van_der_corput<3>(seed2)) * _invtransform.size();
                        int t;
                        if (sample < minsamples) {
                            // distribute the first samples evenly over the interval
                            t = (int)( ( sample  + van_der_corput<2>(seed) ) * _invtransformsize / (double)minsamples );
                        } else {
                            t = (int)(van_der_corput<2>(seed) * _invtransformsize);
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
            row(y, procWindow.x1, procWindow.x2, pixels.data());
        }
    } // renderRowsMotionBlur

    // Compute the /seed/th element of the van der Corput sequence
    // see http://en.wikipedia.org/wiki/Van_der_Corput_sequence
    template <int base>
    double van_der_corput(unsigned int seed)
    {
        double base_inv;
        int digit;
        double r;

        r = 0.0;

        base_inv = 1.0 / ( (double)base );

        while (seed != 0) {
            digit = seed % base;
            r = r + ( (double)digit ) * base_inv;
            base_inv = base_inv / ( (double)base );
            seed = seed / base;
        }

        return r;
    }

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
