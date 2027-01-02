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
 * The (un)premultiply, mask, mix and premultiply stage of the GPU kernels (doc/gpu-layer.md, Section 9.3): each
 * helper reproduces one function of ofxsMaskMix.h, decision for decision, with the codes of OfxsGPUMaskMixParams for
 * its enums, and run-time component counts for its template parameters. Pixels are private float[4] arrays:
 * - raw: the samples as stored, converted to float (ofxsGPUFetchPixelRaw), as the CPU's PIX samples;
 * - unp: normalized, unpremultiplied, four components (ofxsToRGBA's expansion);
 * - tmp and out: in [0, maxValue] (not clamped), the values that ofxsGPUStore writes.
 * ofxsMixValue's double products are replaced by the float method of Section 8.3.
 */

#ifndef openfx_supportext_gpu_ofxsGPUMaskMix_h
#define openfx_supportext_gpu_ofxsGPUMaskMix_h

#include "ofxsGPUDialect.h"
#include "ofxsGPUParams.h"

// sampleToFloat (ofxsNonFinite.h) of a raw sample: a float sample (maxValue 1) as stored, else divided by maxValue
OFXS_GPU_FUNC float
ofxsGPUSampleToFloat(float raw,
                     float maxValue)
{
    return (maxValue == 1.f) ? raw : raw / maxValue;
}

// ofxsPremultReferenceFactor: b = a, or 1 - a with Invert; 0 where b <= 0, b where 0 < b < 1, 1 otherwise (NaN too)
OFXS_GPU_FUNC float
ofxsGPUPremultReferenceFactor(float a,
                              int premultInvert)
{
    const float b = premultInvert ? 1.f - a : a;

    return (b <= 0.f) ? 0.f : ( (b < 1.f) ? b : 1.f );
}

// ofxsUnPremult, for a pixel whose raw samples are raw (has: 0 where there is no pixel, which gives (0, 0, 0, 0))
OFXS_GPU_FUNC void
ofxsGPUUnPremult(OFXS_GPU_PRIVATE const float* raw,
                 int has,
                 int nComponents,
                 float maxValue,
                 int premult,
                 int premultInvert,
                 int premultRule,
                 OFXS_GPU_PRIVATE float* unp)
{
    if (!has) {
        for (int c = 0; c < 4; ++c) {
            unp[c] = 0.f;
        }

        return;
    }
    if (nComponents == 1) {
        unp[0] = 0.f;
        unp[1] = 0.f;
        unp[2] = 0.f;
        unp[3] = raw[0] / maxValue;

        return;
    }
    if (nComponents == 2) {
        unp[0] = raw[0] / maxValue;
        unp[1] = raw[1] / maxValue;
        unp[2] = 0.f;
        unp[3] = 1.f;

        return;
    }
    if ( premult && (nComponents == 4) && (premultRule == OFXS_GPU_PREMULT_RULE_REFERENCE) ) {
        const float a = ofxsGPUSampleToFloat(raw[3], maxValue);
        const float b = ofxsGPUPremultReferenceFactor(a, premultInvert);
        for (int c = 0; c < 3; ++c) {
            const float v = ofxsGPUSampleToFloat(raw[c], maxValue);
            unp[c] = ( (b > 0.f) && (b < 1.f) ) ? v / b : v;
        }
        unp[3] = a;

        return;
    }
    if (premult && premultInvert && (nComponents == 4) ) {
        const float a = raw[3] / maxValue;
        const float d = 1.f - a;
        for (int c = 0; c < 3; ++c) {
            const float v = raw[c] / maxValue;
            unp[c] = ( (OFXS_GPU_FLT_EPSILON < d) && (d < 1.f) ) ? v / d : v;
        }
        unp[3] = a;

        return;
    }
    if ( !premult || (nComponents == 3) || (raw[3] <= 0.f) ) {
        unp[0] = raw[0] / maxValue;
        unp[1] = raw[1] / maxValue;
        unp[2] = raw[2] / maxValue;
        unp[3] = (nComponents == 4) ? raw[3] / maxValue : 1.f;

        return;
    }
    // the threshold (PIX)(FLT_EPSILON * maxValue): FLT_EPSILON for float, 0 for 8 and 16 bits; an infinite alpha
    // divides as FLT_MAX
    const float threshold = (maxValue == 1.f) ? OFXS_GPU_FLT_EPSILON : 0.f;
    if (raw[3] > threshold) {
        const float a = ofxsGPUMinF(raw[3], OFXS_GPU_FLT_MAX);
        for (int c = 0; c < 3; ++c) {
            unp[c] = raw[c] / a;
        }
    } else {
        for (int c = 0; c < 3; ++c) {
            unp[c] = raw[c] / maxValue;
        }
    }
    unp[3] = raw[3] / maxValue;
}

// ofxsPremult: premultiplies unp and denormalizes it to tmp (nComponents values). premultRule legacy: the
// five-argument ofxsPremult, by the processed alpha unp[3] (with Invert, by 1 - it); reference: the overload with an
// input alpha (hasInputAlpha 0 where the input has none), through ofxsPremultByInput
OFXS_GPU_FUNC void
ofxsGPUPremult(OFXS_GPU_PRIVATE const float* unp,
               OFXS_GPU_PRIVATE float* tmp,
               int nComponents,
               float maxValue,
               int premult,
               int premultInvert,
               int premultRule,
               int hasInputAlpha,
               float inputAlpha)
{
    const int nColour = ofxsGPUMinI(nComponents, 3);

    if (nComponents == 1) {
        tmp[0] = unp[3] * maxValue;

        return;
    }
    if ( (premultRule == OFXS_GPU_PREMULT_RULE_REFERENCE) && premult && hasInputAlpha ) {
        const float b = ofxsGPUPremultReferenceFactor(inputAlpha, premultInvert);
        OFXS_GPU_FOR_COMPONENTS(c, nColour) {
            tmp[c] = (b > 0.f) ? ( (b < 1.f) ? unp[c] * b * maxValue : unp[c] * maxValue ) : 0.f;
        }
        if (nComponents == 4) {
            tmp[3] = (maxValue == 1.f) ? inputAlpha : inputAlpha * maxValue;
        }

        return;
    }
    // the reference rule without an input alpha is the legacy one without premult
    if ( !premult || (premultRule == OFXS_GPU_PREMULT_RULE_REFERENCE) ) {
        OFXS_GPU_FOR_COMPONENTS(c, nComponents) {
            tmp[c] = unp[c] * maxValue;
        }

        return;
    }
    if (premultInvert && (nComponents == 4) ) {
        const float d = 1.f - unp[3];
        for (int c = 0; c < 3; ++c) {
            tmp[c] = (d > 0.f) ? ( (d >= 1.f) ? unp[c] * maxValue : unp[c] * d * maxValue ) : copysign(0.f, unp[c]);
        }
        tmp[3] = unp[3] * maxValue;

        return;
    }
    // by alpha <= 0: a signed zero; by an infinite alpha as by FLT_MAX
    const float alpha = ofxsGPUMinF(ofxsGPUMaxF(0.f, unp[3]), OFXS_GPU_FLT_MAX);
    OFXS_GPU_FOR_COMPONENTS(c, nColour) {
        tmp[c] = (alpha == 0.f) ? copysign(0.f, unp[c]) : unp[c] * alpha * maxValue;
    }
    if (nComponents >= 4) {
        tmp[3] = alpha * maxValue;
    }
}

// ofxsMaskFringeUnclamped: 4 m (1 - m) on the raw mask m, its complement with Invert Mask
OFXS_GPU_FUNC float
ofxsGPUMaskFringeUnclamped(float m,
                           int maskInvert)
{
    const float f = 4.f * m * (1.f - m);

    return maskInvert ? 1.f - f : f;
}

// ofxsMaskFringe: ofxsGPUMaskFringeUnclamped of the mask m clamped to [0, 1] (NaN gives 0)
OFXS_GPU_FUNC float
ofxsGPUMaskFringe(float m,
                  int maskInvert)
{
    return ofxsGPUMaskFringeUnclamped(ofxsGPUMaxF( 0.f, ofxsGPUMinF(m, 1.f) ), maskInvert);
}

// ofxsMixClamped (float): [0, 1] with OFXS_GPU_MIX_CLAMP and OFXS_GPU_MIX_CLAMP_WEIGHT (NaN gives 0), unchanged with
// OFXS_GPU_MIX_CLAMP_NONE
OFXS_GPU_FUNC float
ofxsGPUMixClamped(float mix,
                  int mixClamp)
{
    return (mixClamp == OFXS_GPU_MIX_CLAMP_NONE) ? mix : ofxsGPUMaxF( 0.f, ofxsGPUMinF(mix, 1.f) );
}

// ofxsMaskClampedWeight: with OFXS_GPU_MASK_CLAMP_WEIGHT, Fringe on the raw mask (ofxsGPUMaskFringeUnclamped), else on
// the mask clamped to [0, 1] (ofxsGPUMaskFringe)
OFXS_GPU_FUNC float
ofxsGPUMaskClampedWeight(float m,
                         int maskInvert,
                         int maskFringe,
                         float mix,
                         int maskClamp)
{
    const int rawFringe = (maskClamp == OFXS_GPU_MASK_CLAMP_WEIGHT);
    const float v = !maskFringe ? (maskInvert ? 1.f - m : m) :
                    rawFringe ? ofxsGPUMaskFringeUnclamped(m, maskInvert) : ofxsGPUMaskFringe(m, maskInvert);

    if (maskClamp == OFXS_GPU_MASK_CLAMP_NONE) {
        return v * mix;
    }
    if (maskClamp == OFXS_GPU_MASK_CLAMP_MASK) {
        return ofxsGPUMaxF( 0.f, ofxsGPUMinF(v, 1.f) ) * mix;
    }

    return ofxsGPUMaxF( 0.f, ofxsGPUMinF(v * ofxsGPUMaxF(0.f, mix), 1.f) );
}

// ofxsMaskMixWeight, with the mask sample maskValue (ofxsGPUMaskSample; not read without mm->domask)
OFXS_GPU_FUNC float
ofxsGPUMaskMixWeight(OFXS_GPU_CONSTANT const OfxsGPUMaskMixParams* mm,
                     float maskValue)
{
    const int clampWeight = (mm->mixClamp == OFXS_GPU_MIX_CLAMP_WEIGHT) && (mm->mix > 1.f);
    const float mix = clampWeight ? mm->mix : ofxsGPUMixClamped(mm->mix, mm->mixClamp);
    float alpha = mix;

    if (mm->domask) {
        alpha = ofxsGPUMaskClampedWeight(maskValue, mm->maskInvert, mm->maskFringe, mix, mm->maskClamp);
    }
    if (clampWeight) {
        alpha = ofxsGPUMaxF( 0.f, ofxsGPUMinF(alpha, 1.f) );
    }

    return alpha;
}

// the sign (1 or -1) of the exact product a b where it is infinite (an infinite factor times a non-zero one), else 0
OFXS_GPU_FUNC int
ofxsGPUInfiniteProductSign(float a,
                           float b)
{
    if ( isnan(a) || isnan(b) ) {
        return 0;
    }
    if ( ( isinf(a) && (b != 0.f) ) || ( isinf(b) && (a != 0.f) ) ) {
        return ( (a < 0.f) != (b < 0.f) ) ? -1 : 1;
    }

    return 0;
}

// 1 where the exact product a b is NaN: a NaN factor, or an infinite factor times 0
OFXS_GPU_FUNC int
ofxsGPUProductIsNaN(float a,
                    float b)
{
    return isnan(a) || isnan(b) || ( isinf(a) && (b == 0.f) ) || ( isinf(b) && (a == 0.f) );
}

// ofxsMixValue: tmp alpha + (1 - alpha) src (Section 8.3), its four cases decided as the CPU's double products
// decide them: A, opposite infinite exact products, gives the one whose weight is larger in magnitude (0 for equal
// ones); B, an infinite exact product and another one that is not NaN, gives that infinity; C, finite factors whose
// float product overflows, gives the exact sum rounded once (in float-float on factors scaled by 2^-65, then scaled
// back by 2^130, which overflows exactly where the sum is beyond the float range); D, otherwise, the float
// expression. A NaN gives 0.
OFXS_GPU_FUNC float
ofxsGPUMixValue(float tmp,
                float src,
                float alpha)
{
    const float beta = 1.f - alpha;
    const float p1 = tmp * alpha;
    const float p2 = src * beta;
    if ( isfinite(p1) && isfinite(p2) ) {
        return tmp * alpha + beta * src; // case D: written as at the end, for the same fused operations
    }
    const int s1 = ofxsGPUInfiniteProductSign(tmp, alpha);
    const int s2 = ofxsGPUInfiniteProductSign(src, beta);

    if ( (s1 != 0) && (s2 != 0) && (s1 != s2) ) {
        const float w1 = fabs(alpha);
        const float w2 = fabs(beta);

        return (w1 > w2) ? tmp * alpha : ( (w2 > w1) ? src * beta : 0.f );
    }
    if ( ( (s1 != 0) || (s2 != 0) ) && !ofxsGPUProductIsNaN(tmp, alpha) && !ofxsGPUProductIsNaN(src, beta) ) {
        return ( ( (s1 != 0) ? s1 : s2 ) > 0 ) ? OFXS_GPU_INFINITY : -OFXS_GPU_INFINITY;
    }
    if ( isfinite(tmp) && isfinite(alpha) && isfinite(src) && isfinite(beta) && ( isinf(p1) || isinf(p2) ) ) {
        const float down = 2.7105054312137610850e-20f; // 2^-65
        const float up = 36893488147419103232.f; // 2^65
        const OfxsGPUFF q1 = ofxsGPUTwoProd(tmp * down, alpha * down);
        const OfxsGPUFF q2 = ofxsGPUTwoProd(src * down, beta * down);
        const OfxsGPUFF s = ofxsGPUFFAdd(q1, q2);
        const float v = ofxsGPUFFToFloat(s);
        const float u = v * up;
        const float w = u * up;

        return isnan(w) ? 0.f : w;
    }
    const float v = tmp * alpha + beta * src;

    return isnan(v) ? 0.f : v;
}

// ofxsMixNoSourceValue: tmp alpha, a NaN gives 0
OFXS_GPU_FUNC float
ofxsGPUMixNoSourceValue(float tmp,
                        float alpha)
{
    const float v = tmp * alpha;

    return isnan(v) ? 0.f : v;
}

// ofxsMaskMixPix (ofxsMixPix without mm->domask): the source src (raw samples; hasSrc 0 where there is no source
// pixel, which gives 0) where the weight is 0, tmp where it is 1, and their mix otherwise
OFXS_GPU_FUNC void
ofxsGPUMaskMixPix(OFXS_GPU_CONSTANT const OfxsGPUMaskMixParams* mm,
                  OFXS_GPU_PRIVATE const float* tmp,
                  int nComponents,
                  int hasSrc,
                  OFXS_GPU_PRIVATE const float* src,
                  float maskValue,
                  OFXS_GPU_PRIVATE float* out)
{
    const float alpha = ofxsGPUMaskMixWeight(mm, maskValue);

    OFXS_GPU_FOR_COMPONENTS(c, nComponents) {
        if (alpha == 0.f) {
            out[c] = hasSrc ? src[c] : 0.f;
        } else if (alpha == 1.f) {
            out[c] = tmp[c];
        } else {
            out[c] = hasSrc ? ofxsGPUMixValue(tmp[c], src[c], alpha) : ofxsGPUMixNoSourceValue(tmp[c], alpha);
        }
    }
}

// ofxsPremultMaskMixPix: premultiplies unp by the input src (ofxsPremultByInput: under the reference rule, by the
// alpha of src, 0 without a pixel), masks and mixes it with src, and under the reference rule keeps the input alpha
// as stored (ofxsPremultKeepInputAlpha)
OFXS_GPU_FUNC void
ofxsGPUPremultMaskMixPix(OFXS_GPU_CONSTANT const OfxsGPUMaskMixParams* mm,
                         OFXS_GPU_PRIVATE const float* unp,
                         int nComponents,
                         float maxValue,
                         int hasSrc,
                         OFXS_GPU_PRIVATE const float* src,
                         float maskValue,
                         OFXS_GPU_PRIVATE float* out)
{
    const int reference = (mm->premultRule == OFXS_GPU_PREMULT_RULE_REFERENCE);
    const int hasInputAlpha = reference && (nComponents == 4);
    const float inputAlpha = (hasInputAlpha && hasSrc) ? ofxsGPUSampleToFloat(src[3], maxValue) : 0.f;
    float tmp[4] = { 0.f, 0.f, 0.f, 0.f };

    ofxsGPUPremult(unp, tmp, nComponents, maxValue, mm->premult, mm->premultInvert, mm->premultRule, hasInputAlpha,
                   inputAlpha);
    ofxsGPUMaskMixPix(mm, tmp, nComponents, hasSrc, src, maskValue, out);
    if (hasInputAlpha && mm->premult) {
        out[3] = hasSrc ? src[3] : 0.f;
    }
}

#endif // openfx_supportext_gpu_ofxsGPUMaskMix_h
