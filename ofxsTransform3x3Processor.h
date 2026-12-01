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


// The output of the prefilter renders (OfxsFilterPrefilterSeparable, OfxsFilterPrefilterGrid): each row is
// mixed with the source and masked into the destination image (ofxsMaskMix). It only depends on the depth,
// components and masked, so the renders are instantiated once for every filter, Clamp and masked.
template <class PIX, int nComponents, int maxValue, bool masked>
class Transform3x3ProcessorOutput
    : public OfxsFilterPrefilterOutput
{
public:
    Transform3x3ProcessorOutput(OFX::ImageEffect& effect,
                                OFX::Image* dstImg,
                                const OFX::Image* srcImg,
                                bool domask,
                                const OFX::Image* maskImg,
                                float mix,
                                bool maskInvert)
        : _effect(effect)
        , _dstImg(dstImg)
        , _srcImg(srcImg)
        , _domask(domask)
        , _maskImg(maskImg)
        , _mix(mix)
        , _maskInvert(maskInvert)
    {
    }

    void row(int y,
             int x1,
             int x2,
             const float* pixels) OVERRIDE
    {
        PIX* dstPix = (PIX*)_dstImg->getPixelAddress(x1, y);
        for (int x = x1; x < x2; ++x, dstPix += nComponents, pixels += nComponents) {
            ofxsMaskMix<PIX, nComponents, maxValue, masked>(pixels, x, y, _srcImg, _domask, _maskImg, _mix, _maskInvert, dstPix);
        }
    }

    bool abort() OVERRIDE
    {
        return _effect.abort();
    }

private:
    OFX::ImageEffect& _effect;
    OFX::Image* const _dstImg;
    const OFX::Image* const _srcImg;
    const bool _domask;
    const OFX::Image* const _maskImg;
    const float _mix;
    const bool _maskInvert;
};

// Prefilter Downscaling of window into out, with OfxsFilterPrefilterGrid if grid, else
// OfxsFilterPrefilterSeparable. A function of the depth and components only, so that the processors (one
// per filter) share it.
template <class PIX, int nComponents>
void
transform3x3ProcessorPrefilter(bool grid,
                               const OFX::Matrix3x3& H,
                               const OFX::Image* srcImg,
                               bool blackOutside,
                               FilterEnum filter,
                               bool clamp,
                               const OfxRectI& window,
                               OfxsFilterPrefilterOutput& out)
{
    if (grid) {
        OfxsFilterPrefilterGrid<PIX, nComponents> g(H, srcImg, blackOutside, filter, clamp);
        g.renderTiles(window, out);
    } else {
        OfxsFilterPrefilterSeparable<PIX, nComponents> s(H, srcImg, blackOutside, filter, clamp, window);
        s.render(out);
    }
}

// The render of Transform3x3Plugin. The "filter" template parameter allows filter-specific optimization by
// the compiler, using the same generic code for all filters. masked (the plug-in has a mask and Mix) and
// Clamp are chosen at run time, per pixel: they don't change the inner loops (the interpolation), only
// which one is called. clamp is the plug-in's Clamp, which each stage applies as ofxsFilterUsesClamp says:
// the per-pixel interpolation only for the filters whose kernel has negative weights (the others' Clamp
// variants are not instantiated), the prefilter renders by themselves.
template <class PIX, int nComponents, int maxValue, FilterEnum filter>
class Transform3x3Processor
    : public Transform3x3ProcessorBase
{
public:
    Transform3x3Processor(OFX::ImageEffect &instance,
                          bool masked,
                          bool clamp)
        : Transform3x3ProcessorBase(instance, filter, clamp)
        , _masked(masked)
    {
    }

private:
    const bool _masked;

    void multiThreadProcessImages(const OfxRectI& procWindow, const OfxPointD& rs) OVERRIDE
    {
        assert(_invtransform);
        if (_motionblur == 0.) { // no motion blur
            return multiThreadProcessImagesNoBlur(procWindow, rs);
        } else { // motion blur
            return multiThreadProcessImagesMotionBlur(procWindow, rs);
        }
    } // multiThreadProcessImages

private:
    // the source pixel of the output pixel (x, y) for the inverse transform H, in tmpPix
    void transformPixel(const OFX::Matrix3x3& H,
                        int x,
                        int y,
                        const OfxRectI& srcBounds,
                        float* tmpPix) const
    {
        double fx, fy, J[4];
        if ( !_srcImg || !ofxsFilterTransformPixel(H, x, y, srcBounds, _blackOutside, &fx, &fy, J) ) {
            // the back-transformed point is at infinity (==0) or behind the camera (<0)
            for (int c = 0; c < nComponents; ++c) {
                tmpPix[c] = 0;
            }
        } else if constexpr ( ofxsFilterUsesClamp(filter) ) {
            if (_clamp) {
                interpolate<true>(fx, fy, J, tmpPix);
            } else {
                interpolate<false>(fx, fy, J, tmpPix);
            }
        } else {
            interpolate<false>(fx, fy, J, tmpPix);
        }
    }

    // the interpolation of transformPixel() at the source position (fx, fy), with the derivatives J
    template <bool clamp>
    void interpolate(double fx,
                     double fy,
                     const double J[4],
                     float* tmpPix) const
    {
        if (filter == eFilterImpulse) {
            ofxsFilterInterpolate2D<PIX, nComponents, filter, clamp>(fx, fy, _srcImg, _blackOutside, tmpPix);
        } else if (_prefilter) {
            ofxsFilterInterpolate2DPrefilter<PIX, nComponents, filter, clamp>(fx, fy, J[0], J[1], J[2], J[3], _srcImg, _blackOutside, tmpPix);
        } else {
            ofxsFilterInterpolate2DSuper<PIX, nComponents, filter, clamp>(fx, fy, J[0], J[1], J[2], J[3], _srcImg, _blackOutside, tmpPix);
        }
    }

    // ofxsMaskMix() of the output pixel (x, y), masked if the plug-in is
    void maskMix(const float* tmpPix,
                 int x,
                 int y,
                 PIX* dstPix) const
    {
        if (_masked) {
            ofxsMaskMix<PIX, nComponents, maxValue, true>(tmpPix, x, y, _srcImg, _domask, _maskImg, (float)_mix, _maskInvert, dstPix);
        } else {
            ofxsMaskMix<PIX, nComponents, maxValue, false>(tmpPix, x, y, _srcImg, _domask, _maskImg, (float)_mix, _maskInvert, dstPix);
        }
    }

    // Prefilter Downscaling into the destination image: in two passes per output row or column for a
    // scale-only or axis-swapping transform (OfxsFilterPrefilterSeparable, the same result), or with Fast
    // Prefiltering of the other transforms if grid (OfxsFilterPrefilterGrid)
    void multiThreadProcessImagesPrefilter(bool grid,
                                           const OfxRectI &procWindow)
    {
        if (_masked) {
            Transform3x3ProcessorOutput<PIX, nComponents, maxValue, true> out(_effect, _dstImg, _srcImg, _domask, _maskImg, (float)_mix, _maskInvert);
            transform3x3ProcessorPrefilter<PIX, nComponents>(grid, _invtransform[0], _srcImg, _blackOutside, filter, _clamp, procWindow, out);
        } else {
            Transform3x3ProcessorOutput<PIX, nComponents, maxValue, false> out(_effect, _dstImg, _srcImg, _domask, _maskImg, (float)_mix, _maskInvert);
            transform3x3ProcessorPrefilter<PIX, nComponents>(grid, _invtransform[0], _srcImg, _blackOutside, filter, _clamp, procWindow, out);
        }
    }

    void multiThreadProcessImagesNoBlur(const OfxRectI &procWindow, const OfxPointD& rs)
    {
        unused(rs);
        float tmpPix[nComponents];
        const OFX::Matrix3x3 & H = _invtransform[0];
        // the prefilter paths are not instantiated for Impulse and Box, which are not kernel filters
        // (fewer sections in the object file, see cmake/SupportExt.cmake)
        if constexpr ( (filter != eFilterImpulse) && (filter != eFilterBox) ) {
            if ( _prefilter && _srcImg && _srcImg->getPixelData() ) {
                if ( ofxsFilterPrefilterIsSeparable(H) ) {
                    return multiThreadProcessImagesPrefilter(false, procWindow);
                }
                if ( _prefilterFast && (ofxsFilterPrefilterGridMinArea(filter) < HUGE_VAL) ) {
                    return multiThreadProcessImagesPrefilter(true, procWindow);
                }
            }
        }
        const OfxRectI srcBounds = _srcImg ? _srcImg->getBounds() : OfxRectI{0, 0, 0, 0};

        for (int y = procWindow.y1; y < procWindow.y2; ++y) {
            if ( _effect.abort() ) {
                break;
            }

            PIX *dstPix = (PIX *) _dstImg->getPixelAddress(procWindow.x1, y);

            for (int x = procWindow.x1; x < procWindow.x2; ++x, dstPix += nComponents) {
                // NON-GENERIC TRANSFORM
                transformPixel(H, x, y, srcBounds, tmpPix);
                maskMix(tmpPix, x, y, dstPix);
            }
        }
    } // multiThreadProcessImagesNoBlur

    void multiThreadProcessImagesMotionBlur(const OfxRectI &procWindow, const OfxPointD& rs)
    {
        unused(rs);
        float tmpPix[nComponents];
        const double maxErr2 = kTransform3x3ProcessorMotionBlurMaxError * kTransform3x3ProcessorMotionBlurMaxError; // maximum expected squared error
        const int maxIt = kTransform3x3ProcessorMotionBlurMaxIterations; // maximum number of iterations
        const OfxRectI srcBounds = _srcImg ? _srcImg->getBounds() : OfxRectI{0, 0, 0, 0};

        // Monte Carlo integration, starting with at least 13 regularly spaced samples, and then low discrepancy
        // samples from the van der Corput sequence.
        for (int y = procWindow.y1; y < procWindow.y2; ++y) {
            if ( _effect.abort() ) {
                break;
            }

            PIX *dstPix = (PIX *) _dstImg->getPixelAddress(procWindow.x1, y);

            for (int x = procWindow.x1; x < procWindow.x2; ++x, dstPix += nComponents) {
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
                        transformPixel(_invtransform[t], x, y, srcBounds, tmpPix);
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
                    tmpPix[c] = (float)mean[c];
                }
                maskMix(tmpPix, x, y, dstPix);
            }
        }
    } // multiThreadProcessImagesMotionBlur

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
