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
 * The per-pixel interpolation of the resampling filters of ofxsFilter.h on the GPU (doc/gpu-filters.md, Sections 3
 * to 5.1), in the kernel dialect: the source position in float-float, the weights of the 13 filters, the separable
 * sums of the taps, the clamps, and the CPU's limit rule and overflow recomputation for non-finite results. The
 * kernel ofxsGPUTransformNone renders Downscale Filtering None: one sample per output pixel.
 *
 * Two arithmetics (OfxsGPUTransformParams::arith): OFXS_GPU_ARITH_MIXED, float weights and float sums of the taps in
 * the CPU's order (Section 4.2); OFXS_GPU_ARITH_FF, the fraction of the position, the weights of the polynomial
 * filters and the sums in float-float (the sinc filters' weights stay float: no backend has a float-float sinpi).
 * The positions are float-float in both.
 */

#ifndef openfx_supportext_gpu_ofxsGPUResample_h
#define openfx_supportext_gpu_ofxsGPUResample_h

#include "ofxsGPUDialect.h"
#include "ofxsGPUParams.h"
#include "ofxsGPUPixel.h"

#define OFXS_GPU_RESAMPLE_MAX_TAPS 6 // 2R for Lanczos6

// ofxsFilterClampVal: I clamped to the range of Ic and In
OFXS_GPU_FUNC float
ofxsGPUClampVal(float I,
                float Ic,
                float In)
{
    const float lo = ofxsGPUMinF(Ic, In);
    if (I < lo) {
        return lo;
    }
    const float hi = ofxsGPUMaxF(Ic, In);
    if (I > hi) {
        return hi;
    }

    return I;
}

// The values of the exact evaluation (Section 4.2): a float-float value scaled by an exact power of two, or +-inf
// or NaN in hi (lo 0). Its order is the CPU's order of doubles, NaN unordered
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUExtOfTap(float v,
                float scale)
{
    return isfinite(v) ? ofxsGPUMakeFF(v * scale, 0.f) : ofxsGPUMakeFF(v, 0.f);
}

OFXS_GPU_FUNC int
ofxsGPUExtLess(OfxsGPUFF x,
               OfxsGPUFF y)
{
    return (x.hi < y.hi) || ( (x.hi == y.hi) && (x.lo < y.lo) );
}

// ofxsFilterClampVal on these values: std::min and std::max of Ic and In, NaN as the CPU's
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUExtClampVal(OfxsGPUFF I,
                   OfxsGPUFF Ic,
                   OfxsGPUFF In)
{
    const OfxsGPUFF lo = ofxsGPUExtLess(In, Ic) ? In : Ic;
    if ( ofxsGPUExtLess(I, lo) ) {
        return lo;
    }
    const OfxsGPUFF hi = ofxsGPUExtLess(Ic, In) ? In : Ic;
    if ( ofxsGPUExtLess(hi, I) ) {
        return hi;
    }

    return I;
}

// the limit value of a sum (OfxsFilterLimit::value): NaN with a NaN sample, +-inf by the sign of the coefficient m
// of the infinite samples, else the finite part f
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUExtLimit(int nan,
                float m,
                OfxsGPUFF f)
{
    if (nan) {
        return ofxsGPUMakeFF(OFXS_GPU_NAN, 0.f);
    }
    if (m != 0.f) {
        return ofxsGPUMakeFF( (m > 0.f) ? OFXS_GPU_INFINITY : -OFXS_GPU_INFINITY, 0.f );
    }

    return f;
}

// a value of the exact evaluation as a float, unscaled by 1 / scale: infinite where it is beyond the float range
OFXS_GPU_FUNC float
ofxsGPUExtToFloat(OfxsGPUFF x,
                  float invScale)
{
    if ( !isfinite(x.hi) ) {
        return x.hi;
    }

    return x.hi * invScale + x.lo * invScale;
}

OFXS_GPU_FUNC int
ofxsGPUFilterSincRadius(int filter)
{
    return (filter == OFXS_GPU_FILTER_LANCZOS6) ? 3 : 2;
}

OFXS_GPU_FUNC int
ofxsGPUFilterIsBC(int filter)
{
    return (filter >= OFXS_GPU_FILTER_KEYS) && (filter <= OFXS_GPU_FILTER_NOTCH);
}

OFXS_GPU_FUNC int
ofxsGPUFilterIsSinc(int filter)
{
    return filter >= OFXS_GPU_FILTER_LANCZOS4;
}

// ofxsFilterUsesClamp: the filters with negative weights, whose 1D interpolations Deringing clamps
OFXS_GPU_FUNC int
ofxsGPUFilterUsesClamp(int filter)
{
    return ( ofxsGPUFilterIsBC(filter) && (filter != OFXS_GPU_FILTER_PARZEN) && (filter != OFXS_GPU_FILTER_NOTCH) ) ||
           ofxsGPUFilterIsSinc(filter);
}

// The axis of a position f (float-float, in source pixel coordinates): the tap c whose centre is at or before f, as
// ofxsFloorToPixel(f - 0.5) gives it (clamped to [INT_MIN + 1, INT_MAX - 2], NaN to INT_MIN + 1), and the position
// d = f - 0.5 - c, clamped to [0, 1] as the CPU clamps it (NaN gives 0), in float-float
typedef struct OfxsGPUAxis
{
    OFXS_GPU_INT64 c;
    OfxsGPUFF d;
} OfxsGPUAxis;

OFXS_GPU_FUNC OfxsGPUAxis
ofxsGPUAxisOf(OfxsGPUFF f)
{
    OfxsGPUAxis a;
    const OfxsGPUFF g = ofxsGPUFFAdd( f, ofxsGPUMakeFF(-0.5f, 0.f) );
    const float cf = isfinite(g.hi) ? ofxsGPUFFFloor(g) : g.hi;

    // beyond the int range (and NaN): the clamped tap, from which f - 0.5 is more than 1 away (d = 1) or below it
    // (d = 0), as on the CPU
    if ( !(cf < 2147483645.f) || !(cf > -2147483647.f) ) {
        a.c = (cf > 0.f) ? 2147483645 : -2147483647;
        a.d = ofxsGPUMakeFF( (cf > 0.f) ? 1.f : 0.f, 0.f );

        return a;
    }
    a.c = (OFXS_GPU_INT64)cf;
    // the fraction: g.hi - cf is exact where |g.hi| >= 1 (Sterbenz's lemma), and g.lo is added in float-float
    const OfxsGPUFF dd = ofxsGPUFFAdd( ofxsGPUTwoSum(g.hi, -cf), ofxsGPUMakeFF(g.lo, 0.f) );
    if ( ofxsGPUExtLess( dd, ofxsGPUMakeFF(0.f, 0.f) ) ) {
        a.d = ofxsGPUMakeFF(0.f, 0.f);
    } else if ( ofxsGPUExtLess( ofxsGPUMakeFF(1.f, 0.f), dd ) ) {
        a.d = ofxsGPUMakeFF(1.f, 0.f);
    } else {
        a.d = dd;
    }

    return a;
}

// d as ofxsFilterInterpolate2D computes it from the tap c clamped to [lo, hi): 0 below the bounds, 1 beyond them
// (f - 0.5 lies at least 1 before or after the clamped tap there); the axis keeps its unclamped c for the taps
OFXS_GPU_FUNC void
ofxsGPUClampAxis(OFXS_GPU_PRIVATE OfxsGPUAxis* a,
                 int lo,
                 int hi)
{
    if (lo >= hi) {
        return;
    }
    if (a->c < lo) {
        a->d = ofxsGPUMakeFF(0.f, 0.f);
    } else if (a->c > hi - 1) {
        a->d = ofxsGPUMakeFF(1.f, 0.f);
    }
}

// The pixel that contains f, for Impulse and Box (ofxsNearestPixel): a position within 1e-9 pixel of a pixel edge is
// on the edge
OFXS_GPU_FUNC OFXS_GPU_INT64
ofxsGPUNearestPixel(OfxsGPUFF f)
{
    if ( !isfinite(f.hi) || (f.hi >= 2147483648.f) || (f.hi <= -2147483648.f) ) {
        return (f.hi > 0.f) ? 2147483645 : -2147483647;
    }
    const float r = round(f.hi);
    const OfxsGPUFF diff = ofxsGPUFFAdd( ofxsGPUTwoSum(f.hi, -r), ofxsGPUMakeFF(f.lo, 0.f) );
    const float ad = fabs( ofxsGPUFFToFloat(diff) );
    const float fl = (ad < 1e-9f) ? r : ofxsGPUFFFloor(f);
    OFXS_GPU_INT64 m = (OFXS_GPU_INT64)fl;

    return (m > 2147483645) ? 2147483645 : m;
}

// The weights w[0 ... 3] of a (B, C) filter at d (ofxsFilterBCWeights), the polynomials' coefficients from p->bc,
// in float (their hi parts)
OFXS_GPU_FUNC void
ofxsGPUBCWeights(OFXS_GPU_CONSTANT const float* bc,
                 float d,
                 OFXS_GPU_PRIVATE float* w)
{
    w[0] = (1.f - d) * ( bc[0] + d * ( bc[2] + d * bc[4] ) );
    for (int t = 1; t < 3; ++t) {
        OFXS_GPU_CONSTANT const float* k = bc + 8 * t;
        w[t] = k[0] + d * ( k[2] + d * ( k[4] + d * k[6] ) );
    }
    w[3] = d * ( bc[24] + d * ( bc[26] + d * bc[28] ) );
}

// the same in float-float, the coefficients as hi + lo
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUBCCoef(OFXS_GPU_CONSTANT const float* bc,
              int t,
              int k)
{
    return ofxsGPUMakeFF(bc[8 * t + 2 * k], bc[8 * t + 2 * k + 1]);
}

OFXS_GPU_FUNC void
ofxsGPUBCWeightsFF(OFXS_GPU_CONSTANT const float* bc,
                   OfxsGPUFF d,
                   OFXS_GPU_PRIVATE OfxsGPUFF* w)
{
    for (int t = 0; t < 4; ++t) {
        const int deg = (t == 0 || t == 3) ? 2 : 3;
        OfxsGPUFF h = ofxsGPUBCCoef(bc, t, deg);
        for (int k = deg - 1; k >= 0; --k) {
            h = ofxsGPUFFAdd( ofxsGPUFFMul(d, h), ofxsGPUBCCoef(bc, t, k) );
        }
        if (t == 0) {
            h = ofxsGPUFFMul( ofxsGPUFFAdd( ofxsGPUMakeFF(1.f, 0.f), ofxsGPUFFNeg(d) ), h );
        } else if (t == 3) {
            h = ofxsGPUFFMul(d, h);
        }
        w[t] = h;
    }
}

// The exact cos(m pi / R) and sin(m pi / R) of the sinc filters' windows, R = 2 and 3, for m mod 2R (the CPU's
// constants, ofxsFilter.h)
OFXS_GPU_TABLE float kOfxsGPUCosPiOver2[4] = { 1.f, 0.f, -1.f, 0.f };
OFXS_GPU_TABLE float kOfxsGPUSinPiOver2[4] = { 0.f, 1.f, 0.f, -1.f };
OFXS_GPU_TABLE float kOfxsGPUCosPiOver3[6] = { 1.f, 0.5f, -0.5f, -1.f, -0.5f, 0.5f };
OFXS_GPU_TABLE float kOfxsGPUSinPiOver3[6] = { 0.f, 0.866025403784438646763723f, 0.866025403784438646763723f, 0.f,
                                               -0.866025403784438646763723f, -0.866025403784438646763723f }; // sqrt(3) / 2

OFXS_GPU_FUNC float
ofxsGPUCosPiOver(int m,
                 int R)
{
    const int i = ( (m % (2 * R)) + 2 * R ) % (2 * R);

    return (R == 2) ? kOfxsGPUCosPiOver2[i] : kOfxsGPUCosPiOver3[i];
}

OFXS_GPU_FUNC float
ofxsGPUSinPiOver(int m,
                 int R)
{
    const int i = ( (m % (2 * R)) + 2 * R ) % (2 * R);

    return (R == 2) ? kOfxsGPUSinPiOver2[i] : kOfxsGPUSinPiOver3[i];
}

// The 2R weights of a sinc filter at d (ofxsFilterSincWeights), in float: at e = min(d, 1 - d), sin(pi e) by R - 1
// rotations of the window's angle pi e / R (Lanczos), each tap's window sine from the exact constants cos(m pi / R)
// and sin(m pi / R), the weights divided by their sum
OFXS_GPU_FUNC void
ofxsGPUSincWeights(int filter,
                   float d,
                   OFXS_GPU_PRIVATE float* w)
{
    const int R = ofxsGPUFilterSincRadius(filter);
    const int lanczos = (filter != OFXS_GPU_FILTER_SINC4);
    const int mirror = (d > 0.5f);
    const float e = mirror ? 1.f - d : d;
    const float pi = 3.14159265358979323846f;

    if (e == 0.f) {
        for (int k = 0; k < 2 * R; ++k) {
            w[k] = 0.f;
        }
        w[mirror ? R : R - 1] = 1.f;

        return;
    }
    float ca = 1.f;
    float sa = 0.f;
    float s = 0.f;
    if (lanczos) {
        const float a = e / (float)R;
        ca = cospi(a);
        sa = sinpi(a);
        float c = ca;
        s = sa;
        for (int r = 1; r < R; ++r) {
            const float s1 = s * ca + c * sa;
            c = c * ca - s * sa;
            s = s1;
        }
    } else {
        s = sinpi(e);
    }
    float sum = 0.f;
    for (int k = 0; k < 2 * R; ++k) {
        const int m = R - 1 - k;
        const float x = e + (float)m;
        const float px = pi * x;
        const float sx = (m % 2 == 0) ? s : -s;
        float v = 0.f;
        if (lanczos) {
            const float sxR = sa * ofxsGPUCosPiOver(m, R) + ca * ofxsGPUSinPiOver(m, R);
            v = ( (float)R * sx * sxR ) / (px * px);
        } else {
            v = sx / px;
        }
        w[mirror ? 2 * R - 1 - k : k] = v;
        sum += v;
    }
    for (int k = 0; k < 2 * R; ++k) {
        w[k] /= sum;
    }
}

// The taps of one axis of the separable filters: the first tap and their number n, and the weights, float (w) and
// float-float (wf, filled for OFXS_GPU_ARITH_FF only; the recomputation of non-finite samples computes them in both
// arithmetics)
typedef struct OfxsGPUTaps
{
    OFXS_GPU_INT64 first;
    int n;
    float w[OFXS_GPU_RESAMPLE_MAX_TAPS];
    OfxsGPUFF wf[OFXS_GPU_RESAMPLE_MAX_TAPS];
} OfxsGPUTaps;

OFXS_GPU_FUNC OfxsGPUTaps
ofxsGPUTapsOf(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
              OfxsGPUAxis a)
{
    OfxsGPUTaps t;
    const int ff = (p->arith == OFXS_GPU_ARITH_FF);
    const float d = ofxsGPUFFToFloat(a.d);

    if ( ofxsGPUFilterIsBC(p->filter) ) {
        t.n = 4;
        t.first = a.c - 1;
        ofxsGPUBCWeights(p->bc, d, t.w); // also for the float evaluation of non-finite taps
        if (ff) {
            ofxsGPUBCWeightsFF(p->bc, a.d, t.wf);
        }
    } else {
        const int R = ofxsGPUFilterSincRadius(p->filter);
        t.n = 2 * R;
        t.first = a.c - R + 1;
        ofxsGPUSincWeights(p->filter, d, t.w);
        if (ff) {
            for (int k = 0; k < t.n; ++k) {
                t.wf[k] = ofxsGPUMakeFF(t.w[k], 0.f);
            }
        }
    }

    return t;
}

// the tap (x, y) of channel c, after the edge mode
OFXS_GPU_FUNC float
ofxsGPUResampleTap(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                   OFXS_GPU_GLOBAL const OFXS_GPU_UINT8* src,
                   OFXS_GPU_INT64 x,
                   OFXS_GPU_INT64 y,
                   int c)
{
    return ofxsGPUFetch(&p->srcDesc, src, x, y, c, p->blackOutside ? OFXS_GPU_EDGE_BLACK : OFXS_GPU_EDGE_NEAREST,
                        p->bounds);
}

// Bilinear or Cubic between Ic and In at d (ofxsFilterLinear, ofxsFilterCubic), in float, unclamped
OFXS_GPU_FUNC float
ofxsGPULinearCubic(int cubic,
                   float Ic,
                   float In,
                   float d)
{
    if (!cubic) {
        return Ic + d * (In - Ic);
    }

    return Ic + d * d * ( (-3.f * Ic + 3.f * In) + d * (2.f * Ic - 2.f * In) );
}

// The same on values of the exact evaluation, on their limits (ofxsFilterLinearCubic2DLimit): the finite parts in
// float-float, the infinite ones as the coefficient of M, then Deringing's clamp (Cubic)
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPULinearCubicExt(int cubic,
                      OfxsGPUFF Ic,
                      OfxsGPUFF In,
                      OfxsGPUFF d,
                      int clamp)
{
    if ( isnan(Ic.hi) || isnan(In.hi) ) {
        return ofxsGPUMakeFF(OFXS_GPU_NAN, 0.f);
    }
    const float mc = isinf(Ic.hi) ? ( (Ic.hi > 0.f) ? 1.f : -1.f ) : 0.f;
    const float mn = isinf(In.hi) ? ( (In.hi > 0.f) ? 1.f : -1.f ) : 0.f;
    const OfxsGPUFF fc = (mc != 0.f) ? ofxsGPUMakeFF(0.f, 0.f) : Ic;
    const OfxsGPUFF fn = (mn != 0.f) ? ofxsGPUMakeFF(0.f, 0.f) : In;
    const OfxsGPUFF diff = ofxsGPUFFAdd( fn, ofxsGPUFFNeg(fc) );
    const float df = ofxsGPUFFToFloat(d);
    OfxsGPUFF f;
    float m = 0.f;
    if (!cubic) {
        f = ofxsGPUFFAdd( fc, ofxsGPUFFMul(d, diff) );
        m = mc + df * (mn - mc);
    } else {
        // (-3 Ic + 3 In) + d (2 Ic - 2 In) = 3 diff - 2 d diff, then Ic + d^2 times it
        const OfxsGPUFF three = ofxsGPUFFMulF(diff, 3.f);
        const OfxsGPUFF inner = ofxsGPUFFAdd( three, ofxsGPUFFMul( d, ofxsGPUMakeFF(-2.f * diff.hi, -2.f * diff.lo) ) );
        f = ofxsGPUFFAdd( fc, ofxsGPUFFMul( ofxsGPUFFMul(d, d), inner ) );
        m = mc + df * df * ( (-3.f * mc + 3.f * mn) + df * (2.f * mc - 2.f * mn) );
    }
    const OfxsGPUFF I = ofxsGPUExtLimit(0, m, f);

    return clamp ? ofxsGPUExtClampVal(I, Ic, In) : I;
}

// One pass of a separable filter on values of the exact evaluation: the limit of the weighted sum (the CPU's double
// sum where it isn't NaN, ofxsFilterWeightedSumLimit where it is), then Deringing's clamp to the two nearest values
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUPassExt(OFXS_GPU_PRIVATE const OfxsGPUFF* w,
               OFXS_GPU_PRIVATE const OfxsGPUFF* v,
               int n,
               int clamp)
{
    int nan = 0;
    OfxsGPUFF m = ofxsGPUMakeFF(0.f, 0.f);
    OfxsGPUFF f = ofxsGPUMakeFF(0.f, 0.f);

    for (int i = 0; i < n; ++i) {
        if ( isnan(v[i].hi) ) {
            nan = 1;
        } else if ( isinf(v[i].hi) ) {
            m = ofxsGPUFFAdd( m, (v[i].hi > 0.f) ? w[i] : ofxsGPUFFNeg(w[i]) );
        } else {
            f = ofxsGPUFFAdd( f, ofxsGPUFFMul(w[i], v[i]) );
        }
    }
    const OfxsGPUFF I = ofxsGPUExtLimit( nan, ofxsGPUFFToFloat(m), f );

    return clamp ? ofxsGPUExtClampVal(I, v[n / 2 - 1], v[n / 2]) : I;
}

// The interpolation of channel c on values of the exact evaluation, the finite taps scaled by 2^-3 (Section 4.2:
// float-float sums, the CPU's limit rule for infinite taps, and room for the rows' and the sums' exact values beyond
// the float range): the float-float arithmetic, and the recomputation of the mixed one where its float evaluation
// isn't finite
OFXS_GPU_FUNC float
ofxsGPUInterpolateExt(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                      OFXS_GPU_GLOBAL const OFXS_GPU_UINT8* src,
                      OfxsGPUAxis ax,
                      OfxsGPUAxis ay,
                      OFXS_GPU_PRIVATE const OfxsGPUTaps* tx,
                      OFXS_GPU_PRIVATE const OfxsGPUTaps* ty,
                      int c)
{
    const float scale = 0.125f;
    const int filter = p->filter;

    if ( (filter == OFXS_GPU_FILTER_BILINEAR) || (filter == OFXS_GPU_FILTER_CUBIC) ) {
        const int cubic = (filter == OFXS_GPU_FILTER_CUBIC);
        const int clamp = cubic && p->deringing;
        OfxsGPUFF r[2];
        for (int j = 0; j < 2; ++j) {
            const OfxsGPUFF Ic = ofxsGPUExtOfTap(ofxsGPUResampleTap(p, src, ax.c, ay.c + j, c), scale);
            const OfxsGPUFF In = ofxsGPUExtOfTap(ofxsGPUResampleTap(p, src, ax.c + 1, ay.c + j, c), scale);
            r[j] = ofxsGPULinearCubicExt(cubic, Ic, In, ax.d, clamp);
        }

        return ofxsGPUExtToFloat(ofxsGPULinearCubicExt(cubic, r[0], r[1], ay.d, clamp), 8.f);
    }
    const int clamp = p->deringing && ofxsGPUFilterUsesClamp(filter);
    // The weights in float-float in both arithmetics: the limit rule depends on which weights are 0 and on their
    // signs, and a float BC weight next to a zero of the kernel cancels (Parzen's (1 - d)^3 / 6 near d = 1 rounds to 0
    // where the CPU's double weight is 1e-13), which would drop or flip an infinite tap. The sinc filters' weights
    // are float in both.
    OfxsGPUFF wx[OFXS_GPU_RESAMPLE_MAX_TAPS];
    OfxsGPUFF wy[OFXS_GPU_RESAMPLE_MAX_TAPS];
    if ( ofxsGPUFilterIsBC(filter) ) {
        ofxsGPUBCWeightsFF(p->bc, ax.d, wx);
        ofxsGPUBCWeightsFF(p->bc, ay.d, wy);
    } else {
        for (int k = 0; k < tx->n; ++k) {
            wx[k] = ofxsGPUMakeFF(tx->w[k], 0.f);
            wy[k] = ofxsGPUMakeFF(ty->w[k], 0.f);
        }
    }
    OfxsGPUFF rows[OFXS_GPU_RESAMPLE_MAX_TAPS];
    for (int j = 0; j < ty->n; ++j) {
        OfxsGPUFF v[OFXS_GPU_RESAMPLE_MAX_TAPS];
        for (int i = 0; i < tx->n; ++i) {
            v[i] = ofxsGPUExtOfTap(ofxsGPUResampleTap(p, src, tx->first + i, ty->first + j, c), scale);
        }
        rows[j] = ofxsGPUPassExt(wx, v, tx->n, clamp);
    }

    return ofxsGPUExtToFloat(ofxsGPUPassExt(wy, rows, ty->n, clamp), 8.f);
}

// One pass of a separable filter in float, in the CPU's order (ofxsFilterWeightedSum), then Deringing's clamp to the
// two nearest samples; *finite is cleared where the raw sum isn't finite
OFXS_GPU_FUNC float
ofxsGPUPass(OFXS_GPU_PRIVATE const float* w,
            OFXS_GPU_PRIVATE const float* v,
            int n,
            int clamp,
            OFXS_GPU_PRIVATE int* finite)
{
    float I = 0.f; // 0 + w[0] v[0] is exact
    for (int i = 0; i < n; ++i) {
        I += w[i] * v[i];
    }
    if ( !isfinite(I) ) {
        *finite = 0;
    }

    return clamp ? ofxsGPUClampVal(I, v[n / 2 - 1], v[n / 2]) : I;
}

// The footprint of an interpolation at the source position (fx, fy): its axes and, for the separable filters, their
// taps and weights, computed once per pixel for every channel
typedef struct OfxsGPUFootprint
{
    OfxsGPUAxis ax;
    OfxsGPUAxis ay;
    OfxsGPUTaps tx;
    OfxsGPUTaps ty;
} OfxsGPUFootprint;

OFXS_GPU_FUNC OfxsGPUFootprint
ofxsGPUFootprintOf(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                   OfxsGPUFF fx,
                   OfxsGPUFF fy)
{
    const int filter = p->filter;
    OfxsGPUFootprint fp;

    if ( (filter == OFXS_GPU_FILTER_IMPULSE) || (filter == OFXS_GPU_FILTER_BOX) ) {
        // the nearest pixel, in ax.c and ay.c
        fp.ax.c = ofxsGPUNearestPixel(fx);
        fp.ay.c = ofxsGPUNearestPixel(fy);
        fp.ax.d = fp.ay.d = ofxsGPUMakeFF(0.f, 0.f);
        fp.tx.n = fp.ty.n = 0;

        return fp;
    }
    fp.ax = ofxsGPUAxisOf(fx);
    fp.ay = ofxsGPUAxisOf(fy);
    if ( !p->blackOutside && !ofxsGPUFilterIsSinc(filter) ) {
        // Bilinear, Cubic and the (B, C) filters take the position from the tap c clamped to the bounds (as
        // ofxsFilterInterpolate2D clamps it before it computes d), the taps from c unclamped, each clamped
        ofxsGPUClampAxis(&fp.ax, p->bounds.x1, p->bounds.x2);
        ofxsGPUClampAxis(&fp.ay, p->bounds.y1, p->bounds.y2);
    }
    if ( (filter == OFXS_GPU_FILTER_BILINEAR) || (filter == OFXS_GPU_FILTER_CUBIC) ) {
        fp.tx.first = fp.ax.c;
        fp.ty.first = fp.ay.c;
        fp.tx.n = fp.ty.n = 2;
    } else {
        fp.tx = ofxsGPUTapsOf(p, fp.ax);
        fp.ty = ofxsGPUTapsOf(p, fp.ay);
    }

    return fp;
}

// The per-pixel interpolation of channel c over the footprint fp (ofxsFilterInterpolate2D): Impulse and Box the
// nearest pixel; Bilinear and Cubic per row, then along the column; the (B, C) and sinc filters separable. The mixed
// arithmetic evaluates in float; where a pass's raw result isn't finite (an infinite or NaN tap, or an overflow where
// the CPU's double doesn't overflow), the sample is evaluated again exactly (ofxsGPUInterpolateExt), which the
// float-float arithmetic always does
OFXS_GPU_FUNC float
ofxsGPUInterpolate(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                   OFXS_GPU_GLOBAL const OFXS_GPU_UINT8* src,
                   OFXS_GPU_PRIVATE const OfxsGPUFootprint* fp,
                   int c)
{
    const int filter = p->filter;

    if ( (filter == OFXS_GPU_FILTER_IMPULSE) || (filter == OFXS_GPU_FILTER_BOX) ) {
        return ofxsGPUResampleTap(p, src, fp->ax.c, fp->ay.c, c);
    }
    if (p->arith == OFXS_GPU_ARITH_FF) {
        return ofxsGPUInterpolateExt(p, src, fp->ax, fp->ay, &fp->tx, &fp->ty, c);
    }
    int finite = 1;
    float I = 0.f;
    if ( (filter == OFXS_GPU_FILTER_BILINEAR) || (filter == OFXS_GPU_FILTER_CUBIC) ) {
        const int cubic = (filter == OFXS_GPU_FILTER_CUBIC);
        const int clamp = cubic && p->deringing;
        const float dx = ofxsGPUFFToFloat(fp->ax.d);
        const float dy = ofxsGPUFFToFloat(fp->ay.d);
        float r[2];
        for (int j = 0; j < 2; ++j) {
            const float Ic = ofxsGPUResampleTap(p, src, fp->ax.c, fp->ay.c + j, c);
            const float In = ofxsGPUResampleTap(p, src, fp->ax.c + 1, fp->ay.c + j, c);
            const float raw = ofxsGPULinearCubic(cubic, Ic, In, dx);
            finite = finite && isfinite(raw);
            r[j] = clamp ? ofxsGPUClampVal(raw, Ic, In) : raw;
        }
        const float raw = ofxsGPULinearCubic(cubic, r[0], r[1], dy);
        finite = finite && isfinite(raw);
        I = clamp ? ofxsGPUClampVal(raw, r[0], r[1]) : raw;
    } else {
        const int clamp = p->deringing && ofxsGPUFilterUsesClamp(filter);
        float rows[OFXS_GPU_RESAMPLE_MAX_TAPS];
        for (int j = 0; j < fp->ty.n; ++j) {
            float v[OFXS_GPU_RESAMPLE_MAX_TAPS];
            for (int i = 0; i < fp->tx.n; ++i) {
                v[i] = ofxsGPUResampleTap(p, src, fp->tx.first + i, fp->ty.first + j, c);
            }
            rows[j] = ofxsGPUPass(fp->tx.w, v, fp->tx.n, clamp, &finite);
        }
        I = ofxsGPUPass(fp->ty.w, rows, fp->ty.n, clamp, &finite);
    }

    return finite ? I : ofxsGPUInterpolateExt(p, src, fp->ax, fp->ay, &fp->tx, &fp->ty, c);
}

// The source position of the centre of the output pixel at offset (i, j) from the window's first one: p0 + i hx +
// j hy in float-float, then the division by the third component; 0 where that component is not positive (behind
// the camera: the pixel is black)
OFXS_GPU_FUNC int
ofxsGPUSourcePosition(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                      int i,
                      int j,
                      OFXS_GPU_PRIVATE OfxsGPUFF* fx,
                      OFXS_GPU_PRIVATE OfxsGPUFF* fy)
{
    OfxsGPUFF t[3];
    const float fi = (float)i;
    const float fj = (float)j;

    for (int k = 0; k < 3; ++k) {
        OfxsGPUFF v = ofxsGPUMakeFF(p->p0[2 * k], p->p0[2 * k + 1]);
        v = ofxsGPUFFAddScaled( v, fi, ofxsGPUMakeFF(p->hx[2 * k], p->hx[2 * k + 1]) );
        v = ofxsGPUFFAddScaled( v, fj, ofxsGPUMakeFF(p->hy[2 * k], p->hy[2 * k + 1]) );
        t[k] = v;
    }
    if ( !(t[2].hi > 0.f) ) {
        *fx = *fy = ofxsGPUMakeFF(0.f, 0.f);

        return 0;
    }
    *fx = ofxsGPUFFDiv(t[0], t[2]);
    *fy = ofxsGPUFFDiv(t[1], t[2]);

    return 1;
}

// buffers: 1 src, 2 dst; dst has src's components
OFXS_GPU_KERNEL(ofxsGPUTransformNone)(OFXS_GPU_ARG_PARAMS(OfxsGPUTransformParams, p),
                                      OFXS_GPU_ARG_BUFFER(const OFXS_GPU_UINT8, src, 1),
                                      OFXS_GPU_ARG_BUFFER(OFXS_GPU_UINT8, dst, 2) OFXS_GPU_KERNEL_IDS)
{
    const int x = p->win.x1 + OFXS_GPU_ID_X;
    const int y = p->win.y1 + OFXS_GPU_ID_Y;

    if ( (x >= p->win.x2) || (y >= p->win.y2) ) {
        return;
    }
    const int n = p->dstDesc.nComponents;
    const float dstMax = ofxsGPUMaxValue(p->dstDesc.depth);
    OfxsGPUFF fx;
    OfxsGPUFF fy;
    const int front = ofxsGPUSourcePosition(p, OFXS_GPU_ID_X, OFXS_GPU_ID_Y, &fx, &fy);
    const OfxsGPUFootprint fp = ofxsGPUFootprintOf(p, fx, fy); // (at 0, 0 behind the camera, unused)
    for (int c = 0; c < n; ++c) {
        float v = front ? ofxsGPUInterpolate(p, src, &fp, c) : 0.f;
        if ( p->clipNegative && (v < 0.f) ) {
            v = 0.f;
        }
        ofxsGPUStore(&p->dstDesc, dst, x, y, c, v * dstMax);
    }
}

#endif // openfx_supportext_gpu_ofxsGPUResample_h
