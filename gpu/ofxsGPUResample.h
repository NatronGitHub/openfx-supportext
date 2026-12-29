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
 * The arithmetic is mixed (Sections 4 and 7.2): float-float positions, float weights and float sums of the taps in the
 * CPU's order (Section 4.2), and the exact evaluation in float-float where a float sum isn't finite.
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

// the weight of the tap t (0 to 3: c - 1 to c + 2) at d: the polynomial of degree 3, or (1 - d) and d times one of
// degree 2 for the outer taps
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUBCTapFF(OFXS_GPU_CONSTANT const float* bc,
               int t,
               OfxsGPUFF d)
{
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

    return h;
}

OFXS_GPU_FUNC void
ofxsGPUBCWeightsFF(OFXS_GPU_CONSTANT const float* bc,
                   OfxsGPUFF d,
                   OFXS_GPU_PRIVATE OfxsGPUFF* w)
{
    for (int t = 0; t < 4; ++t) {
        w[t] = ofxsGPUBCTapFF(bc, t, d);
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

// The taps of one axis of the separable filters: the first tap and their number n, and the weights, float (w) and,
// for the sinc filters, the same as float-float (wf; ofxsGPUInterpolateExt computes the BC filters' own)
typedef struct OfxsGPUTaps
{
    OFXS_GPU_INT64 first;
    int n;
    float w[OFXS_GPU_RESAMPLE_MAX_TAPS];
    OfxsGPUFF wf[OFXS_GPU_RESAMPLE_MAX_TAPS];
} OfxsGPUTaps;

OFXS_GPU_FUNC OfxsGPUTaps
ofxsGPUTapsOf(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
              int filter,
              OfxsGPUAxis a)
{
    OfxsGPUTaps t;
    const float d = ofxsGPUFFToFloat(a.d);

    if ( ofxsGPUFilterIsBC(filter) ) {
        t.n = 4;
        t.first = a.c - 1;
        ofxsGPUBCWeights(p->bc, d, t.w);
    } else {
        const int R = ofxsGPUFilterSincRadius(filter);
        t.n = 2 * R;
        t.first = a.c - R + 1;
        ofxsGPUSincWeights(filter, d, t.w);
        // the float weights as float-float, for ofxsGPUInterpolateExt
        for (int k = 0; k < t.n; ++k) {
            t.wf[k] = ofxsGPUMakeFF(t.w[k], 0.f);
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
// the float range): the recomputation of ofxsGPUInterpolate where its float evaluation isn't finite
OFXS_GPU_FUNC float
ofxsGPUInterpolateExt(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                      OFXS_GPU_GLOBAL const OFXS_GPU_UINT8* src,
                      int filter,
                      OfxsGPUAxis ax,
                      OfxsGPUAxis ay,
                      OFXS_GPU_PRIVATE const OfxsGPUTaps* tx,
                      OFXS_GPU_PRIVATE const OfxsGPUTaps* ty,
                      int c)
{
    const float scale = 0.125f;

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
    // The BC filters' weights in float-float: the limit rule depends on which weights are 0 and on their signs, and a
    // float BC weight next to a zero of the kernel cancels (Parzen's (1 - d)^3 / 6 near d = 1 rounds to 0 where the
    // CPU's double weight is 1e-13), which would drop or flip an infinite tap. The sinc filters' weights are float
    // (the taps' wf).
    OfxsGPUFF wx[OFXS_GPU_RESAMPLE_MAX_TAPS];
    OfxsGPUFF wy[OFXS_GPU_RESAMPLE_MAX_TAPS];
    OFXS_GPU_PRIVATE const OfxsGPUFF* kx = tx->wf;
    OFXS_GPU_PRIVATE const OfxsGPUFF* ky = ty->wf;
    if ( ofxsGPUFilterIsBC(filter) ) {
        ofxsGPUBCWeightsFF(p->bc, ax.d, wx);
        ofxsGPUBCWeightsFF(p->bc, ay.d, wy);
        kx = wx;
        ky = wy;
    }
    OfxsGPUFF rows[OFXS_GPU_RESAMPLE_MAX_TAPS];
    for (int j = 0; j < ty->n; ++j) {
        OfxsGPUFF v[OFXS_GPU_RESAMPLE_MAX_TAPS];
        for (int i = 0; i < tx->n; ++i) {
            v[i] = ofxsGPUExtOfTap(ofxsGPUResampleTap(p, src, tx->first + i, ty->first + j, c), scale);
        }
        rows[j] = ofxsGPUPassExt(kx, v, tx->n, clamp);
    }

    return ofxsGPUExtToFloat(ofxsGPUPassExt(ky, rows, ty->n, clamp), 8.f);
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
                   int filter,
                   OfxsGPUFF fx,
                   OfxsGPUFF fy)
{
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
        fp.tx = ofxsGPUTapsOf(p, filter, fp.ax);
        fp.ty = ofxsGPUTapsOf(p, filter, fp.ay);
    }

    return fp;
}

// The class of Bilinear's or Cubic's plain evaluation in double (ofxsFilterLinear and ofxsFilterCubic without their
// limit): the same formula and clamps on the taps' classes, each finite tap 0, the others as they are. The taps are
// only added, subtracted and multiplied by nonzero constants, and the double sum of finite floats doesn't overflow, so
// that the result is NaN or infinite exactly where the double one is (0 times an infinite tap is NaN in both).
OFXS_GPU_FUNC float
ofxsGPULinearCubicClass(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                        OFXS_GPU_GLOBAL const OFXS_GPU_UINT8* src,
                        int cubic,
                        OFXS_GPU_PRIVATE const OfxsGPUFootprint* fp,
                        int c)
{
    const int clamp = cubic && p->deringing;
    const float dx = ofxsGPUFFToFloat(fp->ax.d);
    const float dy = ofxsGPUFFToFloat(fp->ay.d);
    float r[2];

    for (int j = 0; j < 2; ++j) {
        float Ic = ofxsGPUResampleTap(p, src, fp->ax.c, fp->ay.c + j, c);
        float In = ofxsGPUResampleTap(p, src, fp->ax.c + 1, fp->ay.c + j, c);
        Ic = isfinite(Ic) ? 0.f : Ic;
        In = isfinite(In) ? 0.f : In;
        const float raw = ofxsGPULinearCubic(cubic, Ic, In, dx);
        r[j] = clamp ? ofxsGPUClampVal(raw, Ic, In) : raw;
    }
    const float raw = ofxsGPULinearCubic(cubic, r[0], r[1], dy);

    return clamp ? ofxsGPUClampVal(raw, r[0], r[1]) : raw;
}

// The per-pixel interpolation of channel c over the footprint fp (ofxsFilterInterpolate2D): Impulse and Box the
// nearest pixel; Bilinear and Cubic per row, then along the column; the (B, C) and sinc filters separable. It
// evaluates in float; where a pass's raw result isn't finite (an infinite or NaN tap, or an overflow where the CPU's
// double doesn't overflow), the sample is evaluated again exactly (ofxsGPUInterpolateExt). plain: Bilinear and Cubic
// without their limit, as the motion blur's samples are (transform3x3InterpolateRow with sample): NaN or infinite
// where the CPU's double evaluation is (ofxsGPULinearCubicClass), else as without plain
OFXS_GPU_FUNC float
ofxsGPUInterpolateAs(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                     OFXS_GPU_GLOBAL const OFXS_GPU_UINT8* src,
                     int filter,
                     OFXS_GPU_PRIVATE const OfxsGPUFootprint* fp,
                     int c,
                     int plain)
{

    if ( (filter == OFXS_GPU_FILTER_IMPULSE) || (filter == OFXS_GPU_FILTER_BOX) ) {
        return ofxsGPUResampleTap(p, src, fp->ax.c, fp->ay.c, c);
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
        if (plain && !finite) {
            const float k = ofxsGPULinearCubicClass(p, src, cubic, fp, c);
            if ( !isfinite(k) ) {
                return k;
            }
        }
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

    return finite ? I : ofxsGPUInterpolateExt(p, src, filter, fp->ax, fp->ay, &fp->tx, &fp->ty, c);
}

// ofxsGPUInterpolateAs with the limits, as the renders without motion blur evaluate
OFXS_GPU_FUNC float
ofxsGPUInterpolate(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                   OFXS_GPU_GLOBAL const OFXS_GPU_UINT8* src,
                   int filter,
                   OFXS_GPU_PRIVATE const OfxsGPUFootprint* fp,
                   int c)
{
    return ofxsGPUInterpolateAs(p, src, filter, fp, c, 0);
}

// The homogeneous image t of the output point at offset (u, v) from the centre of the pixel p->origin: p0 + u hx +
// v hy in float-float (u and v are exact floats: integers, or the half-integers of a pixel's corners)
OFXS_GPU_FUNC void
ofxsGPUHomogeneous(OFXS_GPU_PRIVATE const OfxsGPUTransformMatrix* m,
                   float u,
                   float v,
                   OFXS_GPU_PRIVATE OfxsGPUFF* t)
{
    for (int k = 0; k < 3; ++k) {
        OfxsGPUFF w = ofxsGPUMakeFF(m->p0[2 * k], m->p0[2 * k + 1]);
        w = ofxsGPUFFAddScaled( w, u, ofxsGPUMakeFF(m->hx[2 * k], m->hx[2 * k + 1]) );
        w = ofxsGPUFFAddScaled( w, v, ofxsGPUMakeFF(m->hy[2 * k], m->hy[2 * k + 1]) );
        t[k] = w;
    }
}

// The source position of the centre of the output pixel at offset (i, j) from the transform's origin, and its
// homogeneous image t: the division by t's third component; 0 where that component is not positive (behind the
// camera: the pixel is black)
OFXS_GPU_FUNC int
ofxsGPUSourcePosition(OFXS_GPU_PRIVATE const OfxsGPUTransformMatrix* m,
                      int i,
                      int j,
                      OFXS_GPU_PRIVATE OfxsGPUFF* fx,
                      OFXS_GPU_PRIVATE OfxsGPUFF* fy,
                      OFXS_GPU_PRIVATE OfxsGPUFF* t)
{
    ofxsGPUHomogeneous(m, (float)i, (float)j, t);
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
    const OfxsGPUTransformMatrix mat = p->m; // the transform, in private memory for the device functions
    OFXS_GPU_PRIVATE const OfxsGPUTransformMatrix* m = &mat;
    const int n = p->dstDesc.nComponents;
    const float dstMax = ofxsGPUMaxValue(p->dstDesc.depth);
    OfxsGPUFF fx;
    OfxsGPUFF fy;
    OfxsGPUFF t[3];
    const int front = ofxsGPUSourcePosition(m, x - p->origin[0], y - p->origin[1], &fx, &fy, t);
    const OfxsGPUFootprint fp = ofxsGPUFootprintOf(p, p->filter, fx, fy); // (at 0, 0 behind the camera, unused)
    for (int c = 0; c < n; ++c) {
        float v = front ? ofxsGPUInterpolate(p, src, p->filter, &fp, c) : 0.f;
        if ( p->clipNegative && (v < 0.f) ) {
            v = 0.f;
        }
        ofxsGPUStore(&p->dstDesc, dst, x, y, c, v * dstMax);
    }
}

// ---- Supersampling with Box, and Black Outside's antialiased edge (doc/gpu-filters.md, Sections 3.2, 4.3, 5.2) ----

// a (an integer below 2^62) as a float-float pair
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUFFOfInt(OFXS_GPU_INT64 a)
{
    const float h = (float)a;

    return ofxsGPUFastTwoSum( h, (float)(a - (OFXS_GPU_INT64)h) );
}

// a < b and a <= b of float-float values, false if either is NaN: the sign of their difference, which ofxsGPUFFAdd
// gets right (its error is relative)
OFXS_GPU_FUNC int
ofxsGPUFFLess(OfxsGPUFF a,
              OfxsGPUFF b)
{
    return ofxsGPUFFAdd( a, ofxsGPUFFNeg(b) ).hi < 0.f;
}

OFXS_GPU_FUNC int
ofxsGPUFFLessEq(OfxsGPUFF a,
                OfxsGPUFF b)
{
    return ofxsGPUFFAdd( a, ofxsGPUFFNeg(b) ).hi <= 0.f;
}

OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUFFAbs(OfxsGPUFF a)
{
    return (a.hi < 0.f) ? ofxsGPUFFNeg(a) : a;
}

// a float-float value times a power of two k, exactly
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUFFScale(OfxsGPUFF a,
               float k)
{
    return ofxsGPUMakeFF(a.hi * k, a.lo * k);
}

// The derivatives J = (dfx/dx, dfx/dy, dfy/dx, dfy/dy) of the source position f at the homogeneous point t
// (ofxsFilterHomographyJacobian): the host's for an affine transform; under a perspective, (H(r, k) - f_r H(2, k)) /
// t_z in float-float, which is the CPU's (H(r, k) t_z - t_r H(2, k)) / t_z^2 with t_r = f_r t_z, and doesn't underflow
// where t_z^2 would in float
OFXS_GPU_FUNC void
ofxsGPUJacobian(OFXS_GPU_PRIVATE const OfxsGPUTransformMatrix* m,
                OFXS_GPU_PRIVATE const OfxsGPUFF* t,
                OfxsGPUFF fx,
                OfxsGPUFF fy,
                OFXS_GPU_PRIVATE OfxsGPUFF* J)
{
    if (m->affine) {
        for (int k = 0; k < 4; ++k) {
            J[k] = ofxsGPUMakeFF(m->J[2 * k], m->J[2 * k + 1]);
        }

        return;
    }
    for (int k = 0; k < 2; ++k) {
        // column k of H: (H(0, k), H(1, k), H(2, k))
        OFXS_GPU_PRIVATE const float* col = k ? m->hy : m->hx;
        const OfxsGPUFF h2 = ofxsGPUMakeFF(col[4], col[5]);
        J[k] = ofxsGPUFFDiv( ofxsGPUFFAdd( ofxsGPUMakeFF(col[0], col[1]), ofxsGPUFFNeg( ofxsGPUFFMul(fx, h2) ) ), t[2] );
        J[2 + k] = ofxsGPUFFDiv( ofxsGPUFFAdd( ofxsGPUMakeFF(col[2], col[3]), ofxsGPUFFNeg( ofxsGPUFFMul(fy, h2) ) ), t[2] );
    }
}

// Whether the position f is inside [lo, hi) along an axis, as ofxsFilterTransformPixel tests it: lo <= f + 0.5 and
// f - 0.5 < hi (false for NaN)
OFXS_GPU_FUNC int
ofxsGPUInsideAxis(OfxsGPUFF f,
                  OFXS_GPU_INT64 lo,
                  OFXS_GPU_INT64 hi)
{
    return ofxsGPUFFLessEq( ofxsGPUFFOfInt(lo), ofxsGPUFFAdd( f, ofxsGPUMakeFF(0.5f, 0.f) ) ) &&
           ofxsGPUFFLess( ofxsGPUFFAdd( f, ofxsGPUMakeFF(-0.5f, 0.f) ), ofxsGPUFFOfInt(hi) );
}

// The derivatives that ofxsFilterTransformPixel keeps in J, for the bounds [x1, x2) x [y1, y2): those of fx where fx is
// inside, those of fy where fy is, and none where either is outside with blackOutside. Returns xin + 2 yin, the index
// of the levels of an affine transform.
OFXS_GPU_FUNC int
ofxsGPUKeepJacobian(OfxsGPUFF fx,
                    OfxsGPUFF fy,
                    OFXS_GPU_INT64 x1,
                    OFXS_GPU_INT64 y1,
                    OFXS_GPU_INT64 x2,
                    OFXS_GPU_INT64 y2,
                    int blackOutside,
                    OFXS_GPU_PRIVATE OfxsGPUFF* J)
{
    int xin = ofxsGPUInsideAxis(fx, x1, x2);
    int yin = ofxsGPUInsideAxis(fy, y1, y2);

    if ( blackOutside && !(xin && yin) ) {
        xin = yin = 0;
    }
    if (!xin) {
        J[0] = J[1] = ofxsGPUMakeFF(0.f, 0.f);
    }
    if (!yin) {
        J[2] = J[3] = ofxsGPUMakeFF(0.f, 0.f);
    }

    return xin + 2 * yin;
}

// The squared norm a^2 + b^2 of a row or column of J
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUNorm2(OfxsGPUFF a,
             OfxsGPUFF b)
{
    return ofxsGPUFFAdd( ofxsGPUFFMul(a, a), ofxsGPUFFMul(b, b) );
}

// The square root of a non-negative float-float a: the float root, corrected by one Newton step on the exact
// remainder a - s^2 (ofxsGPUTwoProd), which leaves a relative error of a few u^2; 0, inf and NaN as sqrt gives them
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUFFSqrt(OfxsGPUFF a)
{
    if ( !(a.hi > 0.f) || isinf(a.hi) ) {
        return ofxsGPUMakeFF(sqrt(a.hi), 0.f);
    }
    const float s = sqrt(a.hi);
    const OfxsGPUFF e = ofxsGPUFFAdd( a, ofxsGPUFFNeg( ofxsGPUTwoProd(s, s) ) );

    return ofxsGPUFastTwoSum(s, e.hi / (2.f * s));
}

// The radius of a filter's kernel (ofxsFilterRadius): 0 for Impulse and Box, 1 for Bilinear and Cubic, 2 for the (B, C)
// filters, Lanczos4 and Sinc4, 3 for Lanczos6
OFXS_GPU_FUNC int
ofxsGPUFilterRadius(int filter)
{
    return (filter <= OFXS_GPU_FILTER_BOX) ? 0 : (filter <= OFXS_GPU_FILTER_CUBIC) ? 1 : ofxsGPUFilterIsBC(filter) ? 2 :
           ofxsGPUFilterSincRadius(filter);
}

// Exact's width along a source axis from that row (Ja, Jb) of J (ofxsFilterPrefilterWidth), clamped to [1, 64]
// (ofxsFilterPrefilterClampWidth, kOfxsFilterPrefilterMaxWidth; 1 for a NaN)
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUPrefilterWidth(OfxsGPUFF Ja,
                      OfxsGPUFF Jb)
{
    const OfxsGPUFF one = ofxsGPUMakeFF(1.f, 0.f);
    const OfxsGPUFF cap = ofxsGPUMakeFF(64.f, 0.f);
    const OfxsGPUFF w = ofxsGPUFFSqrt( ofxsGPUNorm2(Ja, Jb) );

    return !ofxsGPUFFLess(one, w) ? one : ofxsGPUFFLess(cap, w) ? cap : w;
}

// Rows' table entries per pixel for a filter widened by w (clamped to [1, 64]): round(64 / w), in [1, 64]
// (ofxsFilterRowsEntries)
OFXS_GPU_FUNC int
ofxsGPURowsEntries(OfxsGPUFF w)
{
    const float e = ofxsGPUFFFloor( ofxsGPUFFAdd( ofxsGPUFFDiv(ofxsGPUMakeFF(64.f, 0.f), w), ofxsGPUMakeFF(0.5f, 0.f) ) );

    return (e < 1.f) ? 1 : (e > 64.f) ? 64 : (int)e;
}

// How far from the position Rows' taps have a weight, at entries per pixel: (64 R + 1/2) / entries
// (ofxsFilterRowsReach)
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPURowsReach(int filter,
                 int entries)
{
    return ofxsGPUFFDiv( ofxsGPUMakeFF(64.f * (float)ofxsGPUFilterRadius(filter) + 0.5f, 0.f), ofxsGPUMakeFF( (float)entries, 0.f ) );
}

// Feline's constants (ofxsFilter.h), as float-float pairs (hi, lo) of the CPU's doubles: the reconstruction rho of each
// filter (ofxsFilterFelineRecon, by OFXS_GPU_FILTER_*); the prefilter's standard deviation c
// (kOfxsFilterFelineGaussianSigma), c^2 and 4 c as the CPU rounds them
OFXS_GPU_TABLE float kOfxsGPUFelineRecon[26] = {
    0.763026476f, 2.51818371e-08f, 0.763026476f, 2.51818371e-08f, 1.07540643f, 4.58919907e-08f,
    0.957623839f, 2.4403489e-08f, 0.832159758f, 1.7062602e-08f, 0.770707965f, 1.10342233e-08f,
    0.709256172f, 5.00584374e-09f, 1.04724109f, -2.1442716e-08f, 1.51325059f, -4.52662583e-08f,
    1.94341314f, -3.0676055e-09f, 0.821917832f, -2.36785578e-08f, 0.681090772f, -2.72421685e-09f,
    0.381513238f, 1.25909185e-08f
};
OFXS_GPU_TABLE float kOfxsGPUFelineSigma[6] = { 0.390549988f, 1.244545e-08f, 0.152529299f, 3.24081428e-09f,
                                                1.56219995f, 4.97818e-08f };
#define OFXS_GPU_FELINE_MAX_PROBES 16 // kOfxsFilterFelineMaxProbes
#define OFXS_GPU_FELINE_MAX_WIDTH 16.f // kOfxsFilterFelineMaxWidth

OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUFelineRecon(int filter)
{
    return ofxsGPUMakeFF(kOfxsGPUFelineRecon[2 * filter], kOfxsGPUFelineRecon[2 * filter + 1]);
}

// ceil(x) of a finite float-float x, as a float
OFXS_GPU_FUNC float
ofxsGPUFFCeil(OfxsGPUFF x)
{
    return -ofxsGPUFFFloor( ofxsGPUFFNeg(x) );
}

// How far from its source position Feline reads the source along x, for the clamped widths wx and wy (at most
// Feline's cap) and a filter of radius R > 0 (ofxsFilterPrefilterFelineReach): max(R wx, wx + rho + R + N), the
// Gaussian's taps N = ceil(4 c r), r = max(sqrt(min(wx, wy)^2 + rho^2), 2 (sqrt(wx^2 + wy^2) + rho) / 17)
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUFelineReach(int filter,
                   OfxsGPUFF wx,
                   OfxsGPUFF wy)
{
    const float R = (float)ofxsGPUFilterRadius(filter);
    const OfxsGPUFF rho = ofxsGPUFelineRecon(filter);
    const OfxsGPUFF mn = ofxsGPUFFLess(wy, wx) ? wy : wx;
    const OfxsGPUFF r1 = ofxsGPUFFSqrt( ofxsGPUNorm2(mn, rho) );
    const OfxsGPUFF r2 = ofxsGPUFFDiv( ofxsGPUFFScale(ofxsGPUFFAdd( ofxsGPUFFSqrt( ofxsGPUNorm2(wx, wy) ), rho ), 2.f),
                                       ofxsGPUMakeFF( (float)(OFXS_GPU_FELINE_MAX_PROBES + 1), 0.f ) );
    const OfxsGPUFF r = ofxsGPUFFLess(r1, r2) ? r2 : r1;
    const float N = ofxsGPUFFCeil( ofxsGPUFFMul(ofxsGPUMakeFF(kOfxsGPUFelineSigma[4], kOfxsGPUFelineSigma[5]), r) );
    const OfxsGPUFF a = ofxsGPUFFMulF(wx, R);
    const OfxsGPUFF b = ofxsGPUFFAdd( ofxsGPUFFAdd(wx, rho), ofxsGPUMakeFF(R + N, 0.f) );

    return ofxsGPUFFLess(a, b) ? b : a;
}

// ofxsFilterScalesDown: a row of J is longer than 1 + kOfxsFilterScalesDownTolerance (compared squared)
OFXS_GPU_FUNC int
ofxsGPUScalesDown(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                  OFXS_GPU_PRIVATE const OfxsGPUFF* J)
{
    const OfxsGPUFF w2 = ofxsGPUMakeFF(p->scalesDown2[0], p->scalesDown2[1]);

    return ofxsGPUFFLess( w2, ofxsGPUNorm2(J[0], J[1]) ) || ofxsGPUFFLess( w2, ofxsGPUNorm2(J[2], J[3]) );
}

// Whether the output pixel (x, y), of source position f and derivatives J, gets the filter at the edge
// (ofxsFilterEdgeCovers): it is in the edge's box, and its footprint (just under the whole pixel, the half-extents
// (|Jxx| + |Jxy|) / 2 and (|Jyx| + |Jyy|) / 2 times the margin), grown by the reach where J scales down and the edge
// grows, meets the source's region of definition
OFXS_GPU_FUNC int
ofxsGPUEdgeCovers(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                  OFXS_GPU_PRIVATE const OfxsGPUTransformMatrix* m,
                  int x,
                  int y,
                  OfxsGPUFF fx,
                  OfxsGPUFF fy,
                  OFXS_GPU_PRIVATE const OfxsGPUFF* J)
{
    if ( (x < m->edgeBox.x1) || (x >= m->edgeBox.x2) || (y < m->edgeBox.y1) || (y >= m->edgeBox.y2) ) {
        return 0;
    }
    const OfxsGPUFF halfMargin = ofxsGPUFFScale(ofxsGPUMakeFF(p->margin[0], p->margin[1]), 0.5f);
    OfxsGPUFF hx = ofxsGPUFFMul( halfMargin, ofxsGPUFFAdd( ofxsGPUFFAbs(J[0]), ofxsGPUFFAbs(J[1]) ) );
    OfxsGPUFF hy = ofxsGPUFFMul( halfMargin, ofxsGPUFFAdd( ofxsGPUFFAbs(J[2]), ofxsGPUFFAbs(J[3]) ) );
    if ( p->edgeGrows && ofxsGPUScalesDown(p, J) ) {
        if ( (p->downscale == OFXS_GPU_DOWNSCALE_ROWS) && (ofxsGPUFilterRadius(p->filter) > 0) ) {
            // reach(wx) + reach(wy) - 0.5 on both axes (ofxsFilterEdgeReach, ofxsFilterRowsReach)
            const OfxsGPUFF r = ofxsGPUFFAdd( ofxsGPUFFAdd( ofxsGPURowsReach( p->filter, ofxsGPURowsEntries(ofxsGPUPrefilterWidth(J[0], J[1])) ),
                                                            ofxsGPURowsReach( p->filter, ofxsGPURowsEntries(ofxsGPUPrefilterWidth(J[2], J[3])) ) ),
                                              ofxsGPUMakeFF(-0.5f, 0.f) );
            hx = ofxsGPUFFAdd(hx, r);
            hy = ofxsGPUFFAdd(hy, r);
        } else if ( (p->downscale == OFXS_GPU_DOWNSCALE_EXACT) && (ofxsGPUFilterRadius(p->filter) > 0) ) {
            // R w - 0.5 on each axis, for the widths clamped (ofxsFilterEdgeReach)
            const float R = (float)ofxsGPUFilterRadius(p->filter);
            const OfxsGPUFF minusHalf = ofxsGPUMakeFF(-0.5f, 0.f);
            hx = ofxsGPUFFAdd( hx, ofxsGPUFFAdd( ofxsGPUFFMulF(ofxsGPUPrefilterWidth(J[0], J[1]), R), minusHalf ) );
            hy = ofxsGPUFFAdd( hy, ofxsGPUFFAdd( ofxsGPUFFMulF(ofxsGPUPrefilterWidth(J[2], J[3]), R), minusHalf ) );
        } else if ( (p->downscale == OFXS_GPU_DOWNSCALE_FELINE) && (ofxsGPUFilterRadius(p->filter) > 0) ) {
            // Feline's reach for the widths clamped, and at most its cap, plus a pixel (ofxsFilterEdgeReach)
            const OfxsGPUFF cap = ofxsGPUMakeFF(OFXS_GPU_FELINE_MAX_WIDTH, 0.f);
            const OfxsGPUFF one = ofxsGPUMakeFF(1.f, 0.f);
            OfxsGPUFF wx = ofxsGPUPrefilterWidth(J[0], J[1]);
            OfxsGPUFF wy = ofxsGPUPrefilterWidth(J[2], J[3]);
            wx = ofxsGPUFFLess(cap, wx) ? cap : wx;
            wy = ofxsGPUFFLess(cap, wy) ? cap : wy;
            hx = ofxsGPUFFAdd( hx, ofxsGPUFFAdd(ofxsGPUFelineReach(p->filter, wx, wy), one) );
            hy = ofxsGPUFFAdd( hy, ofxsGPUFFAdd(ofxsGPUFelineReach(p->filter, wy, wx), one) );
        } else {
            hx = ofxsGPUFFAdd( hx, ofxsGPUMakeFF(p->reach, 0.f) );
            hy = ofxsGPUFFAdd( hy, ofxsGPUMakeFF(p->reach, 0.f) );
        }
    }

    return ofxsGPUFFLess( ofxsGPUFFOfInt(p->rod.x1), ofxsGPUFFAdd(fx, hx) ) &&
           ofxsGPUFFLess( ofxsGPUFFAdd( fx, ofxsGPUFFNeg(hx) ), ofxsGPUFFOfInt(p->rod.x2) ) &&
           ofxsGPUFFLess( ofxsGPUFFOfInt(p->rod.y1), ofxsGPUFFAdd(fy, hy) ) &&
           ofxsGPUFFLess( ofxsGPUFFAdd( fy, ofxsGPUFFNeg(hy) ), ofxsGPUFFOfInt(p->rod.y2) );
}

// Whether the footprint grown by h (half-extents in x and y) about f misses the bounds (ofxsFilterInterpolate2DSuper's
// test where the centre's taps are all outside): then every bilinear sample is black
OFXS_GPU_FUNC int
ofxsGPUMissesBounds(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                    OfxsGPUFF fx,
                    OfxsGPUFF fy,
                    OfxsGPUFF hx,
                    OfxsGPUFF hy)
{
    return !ofxsGPUFFLess( ofxsGPUFFOfInt(p->bounds.x1), ofxsGPUFFAdd(fx, hx) ) ||
           !ofxsGPUFFLess( ofxsGPUFFAdd( fx, ofxsGPUFFNeg(hx) ), ofxsGPUFFOfInt(p->bounds.x2) ) ||
           !ofxsGPUFFLess( ofxsGPUFFOfInt(p->bounds.y1), ofxsGPUFFAdd(fy, hy) ) ||
           !ofxsGPUFFLess( ofxsGPUFFAdd( fy, ofxsGPUFFNeg(hy) ), ofxsGPUFFOfInt(p->bounds.y2) );
}

// Whether the interpolation over the footprint fp reads the image (ofxsFilterInterpolate2D's result): without Black
// Outside its taps are clamped to the bounds; with it, at least one tap is inside
OFXS_GPU_FUNC int
ofxsGPUFootprintReads(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                      int filter,
                      OFXS_GPU_PRIVATE const OfxsGPUFootprint* fp)
{
    if (!p->blackOutside) {
        return 1;
    }
    if ( (filter == OFXS_GPU_FILTER_IMPULSE) || (filter == OFXS_GPU_FILTER_BOX) ) {
        return (fp->ax.c >= p->bounds.x1) && (fp->ax.c < p->bounds.x2) && (fp->ay.c >= p->bounds.y1) && (fp->ay.c < p->bounds.y2);
    }

    return (fp->tx.first < p->bounds.x2) && (fp->tx.first + fp->tx.n > p->bounds.x1) &&
           (fp->ty.first < p->bounds.y2) && (fp->ty.first + fp->ty.n > p->bounds.y1);
}

// ofxsFilterSuperLevel in float-float: k = 0 where d2 <= 3 or NaN, else the number of the thresholds 3, 27, 243 and
// 2187 (3^(2k - 1), where log3(sqrt(d2)) rounds up to k) that d2 is above
OFXS_GPU_FUNC int
ofxsGPUSuperLevel(OfxsGPUFF d2)
{
    const float th[4] = { 3.f, 27.f, 243.f, 2187.f };
    int k = 0;

    for (int i = 0; i < 4; ++i) {
        k += ofxsGPUFFLess( ofxsGPUMakeFF(th[i], 0.f), d2 );
    }

    return k;
}

// The bilinear interpolation of channel c at f (Supersampling's samples), with the CPU's limits where it isn't finite
OFXS_GPU_FUNC float
ofxsGPUBilinearAt(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                  OFXS_GPU_GLOBAL const OFXS_GPU_UINT8* src,
                  OFXS_GPU_PRIVATE const OfxsGPUFootprint* fp,
                  int c)
{
    return ofxsGPUInterpolate(p, src, OFXS_GPU_FILTER_BILINEAR, fp, c);
}

// the position of Supersampling's sample (i, j): f + sa i + sb j, sa and sb the derivatives divided by the counts
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUSuperPos(OfxsGPUFF f,
                OfxsGPUFF sa,
                OfxsGPUFF sb,
                int i,
                int j)
{
    return ofxsGPUFFAdd( ofxsGPUFFAdd( f, ofxsGPUFFMulF( sa, (float)i ) ), ofxsGPUFFMulF( sb, (float)j ) );
}

// Supersampling's mean (ofxsFilterInterpolate2DSuperInternal), in v[0 ... n - 1] for the n channels: the centre
// samples (in v), then the grid of nx x ny bilinear samples over the footprint but its centre, added in the CPU's order
// in float, divided by their number; per channel where that is NaN (opposite infinite samples), the mean of the limits
// of the centre and of the samples, a sum of the samples' limits with the weights 1 / (nx ny) in float-float
// (OfxsGPUSum), as the CPU's sum of their limits in double
OFXS_GPU_FUNC void
ofxsGPUSuperMean(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                 OFXS_GPU_GLOBAL const OFXS_GPU_UINT8* src,
                 OfxsGPUFF fx,
                 OfxsGPUFF fy,
                 OFXS_GPU_PRIVATE const OfxsGPUFF* J,
                 int nx,
                 int ny,
                 int n,
                 OFXS_GPU_PRIVATE float* v)
{
    const OfxsGPUFF fnx = ofxsGPUMakeFF( (float)nx, 0.f );
    const OfxsGPUFF fny = ofxsGPUMakeFF( (float)ny, 0.f );
    const OfxsGPUFF sxx = ofxsGPUFFDiv(J[0], fnx), sxy = ofxsGPUFFDiv(J[1], fny);
    const OfxsGPUFF syx = ofxsGPUFFDiv(J[2], fnx), syy = ofxsGPUFFDiv(J[3], fny);
    float centre[4];
    for (int c = 0; c < n; ++c) {
        centre[c] = v[c];
    }
    for (int j = -ny / 2; j <= ny / 2; ++j) {
        for (int i = -nx / 2; i <= nx / 2; ++i) {
            if ( (i != 0) || (j != 0) ) {
                const OfxsGPUFootprint fp = ofxsGPUFootprintOf( p, OFXS_GPU_FILTER_BILINEAR, ofxsGPUSuperPos(fx, sxx, sxy, i, j),
                                                                ofxsGPUSuperPos(fy, syx, syy, i, j) );
                for (int c = 0; c < n; ++c) {
                    v[c] += ofxsGPUBilinearAt(p, src, &fp, c);
                }
            }
        }
    }
    const float count = (float)(nx * ny);
    int nan = 0;
    for (int c = 0; c < n; ++c) {
        v[c] /= count;
        nan = nan || isnan(v[c]);
    }
    if (!nan) {
        return;
    }
    const OfxsGPUFF w = ofxsGPUFFDiv( ofxsGPUMakeFF(1.f, 0.f), ofxsGPUMakeFF(count, 0.f) );
    OfxsGPUSum s[4];
    for (int c = 0; c < n; ++c) {
        s[c] = ofxsGPUSumInit();
        ofxsGPUSumAdd(&s[c], w, centre[c]);
    }
    for (int j = -ny / 2; j <= ny / 2; ++j) {
        for (int i = -nx / 2; i <= nx / 2; ++i) {
            if ( (i != 0) || (j != 0) ) {
                const OfxsGPUFootprint fp = ofxsGPUFootprintOf( p, OFXS_GPU_FILTER_BILINEAR, ofxsGPUSuperPos(fx, sxx, sxy, i, j),
                                                                ofxsGPUSuperPos(fy, syx, syy, i, j) );
                for (int c = 0; c < n; ++c) {
                    if ( isnan(v[c]) ) {
                        ofxsGPUSumAdd( &s[c], w, ofxsGPUBilinearAt(p, src, &fp, c) );
                    }
                }
            }
        }
    }
    for (int c = 0; c < n; ++c) {
        if ( isnan(v[c]) ) {
            v[c] = ofxsGPUSumResult(&s[c], 1.f);
        }
    }
}


// Box's accumulator (ofxsFilterIntegrate1d and 2d, V = float or OfxsFilterLimit): a float sum, or with lim the CPU's
// sum of limits in double, as a finite part f of the finite values scaled by 2^-64 (so that sums of up to 2^64 values
// of FLT_MAX don't overflow; values below 2^-62, which contribute less than the absolute floor, may be flushed), the
// coefficient m of the infinite ones and a NaN flag, in float-float, through the same operations in the same order, so
// that a coefficient that the CPU's rounded fractions leave nonzero is nonzero here too
typedef struct OfxsGPUBoxAcc
{
    int lim;
    int nan;
    float v;
    OfxsGPUFF f;
    OfxsGPUFF m;
} OfxsGPUBoxAcc;

OFXS_GPU_FUNC OfxsGPUBoxAcc
ofxsGPUBoxAccInit(int lim)
{
    OfxsGPUBoxAcc a;

    a.lim = lim;
    a.nan = 0;
    a.v = 0.f;
    a.f = a.m = ofxsGPUMakeFF(0.f, 0.f);

    return a;
}

// a += pix k (k = 1: a += pix; a -= pix k is a += pix (-k), the same float result)
OFXS_GPU_FUNC void
ofxsGPUBoxAddPix(OFXS_GPU_PRIVATE OfxsGPUBoxAcc* a,
                 float pix,
                 float k)
{
    if (!a->lim) {
        a->v += pix * k;
    } else if ( isnan(pix) ) {
        a->nan = 1;
    } else if ( isinf(pix) ) {
        a->m = ofxsGPUFFAdd( a->m, ofxsGPUMakeFF( (pix > 0.f) ? k : -k, 0.f ) );
    } else {
        a->f = ofxsGPUFFAdd( a->f, ofxsGPUTwoProd(pix * 5.42101086242752217e-20f, k) ); // 2^-64
    }
}

// a += b k
OFXS_GPU_FUNC void
ofxsGPUBoxAddAcc(OFXS_GPU_PRIVATE OfxsGPUBoxAcc* a,
                 OFXS_GPU_PRIVATE const OfxsGPUBoxAcc* b,
                 float k)
{
    if (!a->lim) {
        a->v += b->v * k;
    } else {
        a->nan = a->nan || b->nan;
        a->m = ofxsGPUFFAdd( a->m, ofxsGPUFFMulF(b->m, k) );
        a->f = ofxsGPUFFAdd( a->f, ofxsGPUFFMulF(b->f, k) );
    }
}

// the first and last pixel of [a1, a2) on an axis of n pixels (ofxsFilterIntegrate1d and 2d, where the interval meets
// the image), and the fractions of them to remove, as floats
OFXS_GPU_FUNC void
ofxsGPUBoxSpan(OfxsGPUFF a1,
               OfxsGPUFF a2,
               OFXS_GPU_INT64 n,
               OFXS_GPU_PRIVATE OFXS_GPU_INT64* first,
               OFXS_GPU_PRIVATE OFXS_GPU_INT64* last,
               OFXS_GPU_PRIVATE float* fracFirst,
               OFXS_GPU_PRIVATE float* fracLast)
{
    if ( ofxsGPUFFLess( a1, ofxsGPUMakeFF(0.f, 0.f) ) ) {
        *first = 0;
        *fracFirst = 0.f;
    } else {
        *first = (OFXS_GPU_INT64)ofxsGPUFFFloor(a1);
        *fracFirst = ofxsGPUFFToFloat( ofxsGPUFFAdd( a1, ofxsGPUFFNeg( ofxsGPUFFOfInt(*first) ) ) );
    }
    if ( ofxsGPUFFLessEq(ofxsGPUFFOfInt(n), a2) ) {
        *last = n - 1;
        *fracLast = 0.f;
    } else {
        *last = (OFXS_GPU_INT64)ofxsGPUFFFloor(a2);
        *fracLast = ofxsGPUFFToFloat( ofxsGPUFFAdd( ofxsGPUFFOfInt(*last + 1), ofxsGPUFFNeg(a2) ) );
    }
}

// the length b - a as a float, as the CPU's (float)(b - a)
OFXS_GPU_FUNC float
ofxsGPUFFLength(OfxsGPUFF a,
                OfxsGPUFF b)
{
    return ofxsGPUFFToFloat( ofxsGPUFFAdd( b, ofxsGPUFFNeg(a) ) );
}

// Box's integral of channel c over [x1, x2) in the line y (ofxsFilterIntegrate1d, coordinates relative to the bounds),
// added to *acc in the CPU's order: the edge pixel times the length beyond the image without Black Outside, the partial
// first pixel subtracted, the pixels covered added, the partial last one subtracted
OFXS_GPU_FUNC void
ofxsGPUIntegrate1d(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                   OFXS_GPU_GLOBAL const OFXS_GPU_UINT8* src,
                   OFXS_GPU_INT64 y,
                   OfxsGPUFF x1,
                   OfxsGPUFF x2,
                   int c,
                   OFXS_GPU_PRIVATE OfxsGPUBoxAcc* acc)
{
    const OFXS_GPU_INT64 nsamples = (OFXS_GPU_INT64)p->bounds.x2 - p->bounds.x1;
    const OfxsGPUFF zero = ofxsGPUMakeFF(0.f, 0.f);
    const OfxsGPUFF fn = ofxsGPUFFOfInt(nsamples);
    const int zeroOutside = p->blackOutside;
    const OFXS_GPU_INT64 bx = p->bounds.x1;
    const OFXS_GPU_INT64 by = p->bounds.y1 + y;

    if ( ofxsGPUFFLess(x2, zero) || ofxsGPUFFLessEq(fn, x1) ) {
        if (!zeroOutside) {
            const float e = ofxsGPUResampleTap( p, src, ofxsGPUFFLess(x2, zero) ? bx : bx + nsamples - 1, by, c );
            ofxsGPUBoxAddPix( acc, e, ofxsGPUFFLength(x1, x2) );
        }

        return;
    }
    OFXS_GPU_INT64 ifirst, ilast;
    float fracfirst, fraclast;
    ofxsGPUBoxSpan(x1, x2, nsamples, &ifirst, &ilast, &fracfirst, &fraclast);
    if ( ofxsGPUFFLess( x1, ofxsGPUFFOfInt(ifirst) ) && !zeroOutside ) {
        ofxsGPUBoxAddPix( acc, ofxsGPUResampleTap(p, src, bx + ifirst, by, c), ofxsGPUFFLength( x1, ofxsGPUFFOfInt(ifirst) ) );
    }
    if (fracfirst > 0.f) {
        ofxsGPUBoxAddPix(acc, ofxsGPUResampleTap(p, src, bx + ifirst, by, c), -fracfirst);
    }
    for (OFXS_GPU_INT64 i = ifirst; i <= ilast; ++i) {
        ofxsGPUBoxAddPix(acc, ofxsGPUResampleTap(p, src, bx + i, by, c), 1.f);
    }
    if (fraclast > 0.f) {
        ofxsGPUBoxAddPix(acc, ofxsGPUResampleTap(p, src, bx + ilast, by, c), -fraclast);
    }
    if ( ofxsGPUFFLess(fn, x2) && !zeroOutside ) {
        ofxsGPUBoxAddPix( acc, ofxsGPUResampleTap(p, src, bx + ilast, by, c), ofxsGPUFFLength(fn, x2) );
    }
}

// Box's integral of channel c over the area [x1, x2) x [y1, y2) (ofxsFilterIntegrate2d, coordinates relative to the
// bounds), in the CPU's order: the first line's integral l, times the height above the image without Black Outside,
// less its partial fraction, plus l; the lines between; the last line's, less its fraction; the height beyond the image
OFXS_GPU_FUNC OfxsGPUBoxAcc
ofxsGPUIntegrate2d(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                   OFXS_GPU_GLOBAL const OFXS_GPU_UINT8* src,
                   OfxsGPUFF x1,
                   OfxsGPUFF y1,
                   OfxsGPUFF x2,
                   OfxsGPUFF y2,
                   int c,
                   int lim)
{
    const OFXS_GPU_INT64 aheight = (OFXS_GPU_INT64)p->bounds.y2 - p->bounds.y1;
    const OfxsGPUFF zero = ofxsGPUMakeFF(0.f, 0.f);
    const OfxsGPUFF fh = ofxsGPUFFOfInt(aheight);
    const int zeroOutside = p->blackOutside;
    OfxsGPUBoxAcc v = ofxsGPUBoxAccInit(lim);
    OfxsGPUBoxAcc l = ofxsGPUBoxAccInit(lim);

    if ( ofxsGPUFFLess(y2, zero) || ofxsGPUFFLessEq(fh, y1) ) {
        if (!zeroOutside) {
            ofxsGPUIntegrate1d(p, src, ofxsGPUFFLess(y2, zero) ? 0 : aheight - 1, x1, x2, c, &l);
            ofxsGPUBoxAddAcc( &v, &l, ofxsGPUFFLength(y1, y2) );
        }

        return v;
    }
    OFXS_GPU_INT64 ifirst, ilast;
    float fracfirst, fraclast;
    ofxsGPUBoxSpan(y1, y2, aheight, &ifirst, &ilast, &fracfirst, &fraclast);
    ofxsGPUIntegrate1d(p, src, ifirst, x1, x2, c, &l);
    if ( ofxsGPUFFLess( y1, ofxsGPUFFOfInt(ifirst) ) && !zeroOutside ) {
        ofxsGPUBoxAddAcc( &v, &l, ofxsGPUFFLength( y1, ofxsGPUFFOfInt(ifirst) ) );
    }
    if (fracfirst > 0.f) {
        ofxsGPUBoxAddAcc(&v, &l, -fracfirst);
    }
    ofxsGPUBoxAddAcc(&v, &l, 1.f);
    for (OFXS_GPU_INT64 i = ifirst + 1; i < ilast; ++i) {
        ofxsGPUIntegrate1d(p, src, i, x1, x2, c, &v);
    }
    if (ilast > ifirst) {
        l = ofxsGPUBoxAccInit(lim);
        ofxsGPUIntegrate1d(p, src, ilast, x1, x2, c, &l);
        ofxsGPUBoxAddAcc(&v, &l, 1.f);
    }
    if (fraclast > 0.f) {
        ofxsGPUBoxAddAcc(&v, &l, -fraclast);
    }
    if ( ofxsGPUFFLess(fh, y2) && !zeroOutside ) {
        ofxsGPUBoxAddAcc( &v, &l, ofxsGPUFFLength(fh, y2) );
    }

    return v;
}

// Box's mean of channel c over the area (ofxsFilterIntegrateBox, coordinates relative to the bounds, s its area as the
// CPU's float): the float integral divided by s; where that is NaN (infinite samples, whole pixels added and partial
// ones subtracted), the integral of the limits divided by s (ofxsFilterIntegrate2dLimit)
OFXS_GPU_FUNC float
ofxsGPUBoxMean(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
               OFXS_GPU_GLOBAL const OFXS_GPU_UINT8* src,
               OfxsGPUFF x1,
               OfxsGPUFF y1,
               OfxsGPUFF x2,
               OfxsGPUFF y2,
               float s,
               int c)
{
    float v = ofxsGPUIntegrate2d(p, src, x1, y1, x2, y2, c, 0).v;
    if (s != 0.f) {
        v /= s;
    }
    if ( !isnan(v) ) {
        return v;
    }
    const OfxsGPUBoxAcc a = ofxsGPUIntegrate2d(p, src, x1, y1, x2, y2, c, 1);
    if (a.nan) {
        return OFXS_GPU_NAN;
    }
    if (a.m.hi != 0.f) {
        return (a.m.hi > 0.f) ? OFXS_GPU_INFINITY : -OFXS_GPU_INFINITY;
    }

    return ofxsGPUExtToFloat( ofxsGPUFFDiv( a.f, ofxsGPUMakeFF( (s != 0.f) ? s : 1.f, 0.f ) ), 18446744073709551616.f ); // 2^64
}

// Box over the box [x1, x2) x [y1, y2) in source pixels (ofxsFilterIntegrateBox): 0 where it is empty or not finite, or
// where its sides or area exceed FLT_MAX, which the caller then renders with the plain filter; else 1, with the means
// in v
OFXS_GPU_FUNC int
ofxsGPUIntegrateBox(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                    OFXS_GPU_GLOBAL const OFXS_GPU_UINT8* src,
                    OfxsGPUFF x1,
                    OfxsGPUFF y1,
                    OfxsGPUFF x2,
                    OfxsGPUFF y2,
                    int n,
                    OFXS_GPU_PRIVATE float* v)
{
    const OfxsGPUFF fmax = ofxsGPUMakeFF(OFXS_GPU_FLT_MAX, 0.f);
    const OfxsGPUFF w = ofxsGPUFFAdd( x2, ofxsGPUFFNeg(x1) );
    const OfxsGPUFF h = ofxsGPUFFAdd( y2, ofxsGPUFFNeg(y1) );
    const OfxsGPUFF area = ofxsGPUFFMul(w, h);

    for (int c = 0; c < n; ++c) {
        v[c] = 0.f;
    }
    if ( !(w.hi > 0.f) || !(h.hi > 0.f) || !ofxsGPUFFLessEq(w, fmax) || !ofxsGPUFFLessEq(h, fmax) ||
         !ofxsGPUFFLessEq(area, fmax) ) {
        return 0;
    }
    const OfxsGPUFF ox = ofxsGPUFFOfInt(p->bounds.x1);
    const OfxsGPUFF oy = ofxsGPUFFOfInt(p->bounds.y1);
    const OfxsGPUFF rx1 = ofxsGPUFFAdd( x1, ofxsGPUFFNeg(ox) ), rx2 = ofxsGPUFFAdd( x2, ofxsGPUFFNeg(ox) );
    const OfxsGPUFF ry1 = ofxsGPUFFAdd( y1, ofxsGPUFFNeg(oy) ), ry2 = ofxsGPUFFAdd( y2, ofxsGPUFFNeg(oy) );
    const float s = ofxsGPUFFToFloat(area);
    for (int c = 0; c < n; ++c) {
        v[c] = ofxsGPUBoxMean(p, src, rx1, ry1, rx2, ry2, s, c);
    }

    return 1;
}

// the smaller and the larger of a and b as std::min and std::max take them (a NaN b is kept only as a)
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUFFMin(OfxsGPUFF a,
             OfxsGPUFF b)
{
    return ofxsGPUFFLess(b, a) ? b : a;
}

OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUFFMax(OfxsGPUFF a,
             OfxsGPUFF b)
{
    return ofxsGPUFFLess(a, b) ? b : a;
}

// The bounding box of the footprint linearized at f (ofxsFilterInterpolate2DSuper's Box): its corners f +- J / 2, in
// the CPU's order
OFXS_GPU_FUNC void
ofxsGPUFootprintBox(OfxsGPUFF fx,
                    OfxsGPUFF fy,
                    OFXS_GPU_PRIVATE const OfxsGPUFF* J,
                    OFXS_GPU_PRIVATE OfxsGPUFF* box)
{
    for (int k = 0; k < 4; ++k) {
        const float sa = (k == 0 || k == 2) ? -0.5f : 0.5f;
        const float sb = (k < 2) ? -0.5f : 0.5f;
        const OfxsGPUFF x = ofxsGPUFFAdd( ofxsGPUFFAdd( fx, ofxsGPUFFScale(J[0], sa) ), ofxsGPUFFScale(J[1], sb) );
        const OfxsGPUFF y = ofxsGPUFFAdd( ofxsGPUFFAdd( fy, ofxsGPUFFScale(J[2], sa) ), ofxsGPUFFScale(J[3], sb) );
        box[0] = k ? ofxsGPUFFMin(box[0], x) : x;
        box[1] = k ? ofxsGPUFFMin(box[1], y) : y;
        box[2] = k ? ofxsGPUFFMax(box[2], x) : x;
        box[3] = k ? ofxsGPUFFMax(box[3], y) : y;
    }
}

// The bounding box of the projected corners of the output pixel (x, y) (ofxsFilterPixelCornersBox): each corner's image
// H (X, Y, 1), from H's columns and the integer corner (X, Y), exact where the CPU's double is (a corner on a source
// pixel's edge stays on it); 0 where a corner is behind the camera or at infinity, or not finite
OFXS_GPU_FUNC int
ofxsGPUCornersBox(OFXS_GPU_PRIVATE const OfxsGPUTransformMatrix* m,
                  int x,
                  int y,
                  OFXS_GPU_PRIVATE OfxsGPUFF* box)
{
    for (int k = 0; k < 4; ++k) {
        const float X = (float)(x + (k & 1));
        const float Y = (float)(y + (k >> 1));
        OfxsGPUFF t[3];
        for (int r = 0; r < 3; ++r) {
            const OfxsGPUFF a = ofxsGPUFFMulF(ofxsGPUMakeFF(m->hx[2 * r], m->hx[2 * r + 1]), X);
            const OfxsGPUFF b = ofxsGPUFFMulF(ofxsGPUMakeFF(m->hy[2 * r], m->hy[2 * r + 1]), Y);
            t[r] = ofxsGPUFFAdd( ofxsGPUFFAdd(a, b), ofxsGPUMakeFF(m->h2[2 * r], m->h2[2 * r + 1]) );
        }
        if ( !(t[2].hi > 0.f) ) {
            return 0;
        }
        const OfxsGPUFF cx = ofxsGPUFFDiv(t[0], t[2]);
        const OfxsGPUFF cy = ofxsGPUFFDiv(t[1], t[2]);
        if ( !isfinite(cx.hi) || !isfinite(cy.hi) ) {
            return 0;
        }
        box[0] = k ? ofxsGPUFFMin(box[0], cx) : cx;
        box[1] = k ? ofxsGPUFFMin(box[1], cy) : cy;
        box[2] = k ? ofxsGPUFFMax(box[2], cx) : cx;
        box[3] = k ? ofxsGPUFFMax(box[3], cy) : cy;
    }

    return 1;
}

// Supersampling at the source position f with the derivatives J (ofxsFilterInterpolate2DSuper, and Box's corners under
// a perspective, ofxsFilterInterpolate2DBoxCorners), for the output pixel (x, y), the n channels into v; plain: the
// centre sample of Bilinear and Cubic without its limit (ofxsGPUInterpolateAs), as the motion blur's samples take it
OFXS_GPU_FUNC void
ofxsGPUSuper(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
             OFXS_GPU_PRIVATE const OfxsGPUTransformMatrix* m,
             OFXS_GPU_GLOBAL const OFXS_GPU_UINT8* src,
             int x,
             int y,
             OfxsGPUFF fx,
             OfxsGPUFF fy,
             OFXS_GPU_PRIVATE const OfxsGPUFF* J,
             int jcase,
             int n,
             OFXS_GPU_PRIVATE float* v,
             int plain)
{
    const int filter = p->filter;
    const int noJ = (J[0].hi == 0.f) && (J[1].hi == 0.f) && (J[2].hi == 0.f) && (J[3].hi == 0.f);
    const OfxsGPUFootprint fp = ofxsGPUFootprintOf(p, filter, fx, fy);

    if (filter == OFXS_GPU_FILTER_BOX && !noJ) {
        OfxsGPUFF box[4];
        int boxed = 0;
        if ( !m->affine && !( (J[0].hi == 0.f) && (J[1].hi == 0.f) ) && !( (J[2].hi == 0.f) && (J[3].hi == 0.f) ) ) {
            boxed = ofxsGPUCornersBox(m, x, y, box);
        }
        if (!boxed) {
            ofxsGPUFootprintBox(fx, fy, J, box);
        }
        if ( ofxsGPUIntegrateBox(p, src, box[0], box[1], box[2], box[3], n, v) ) {
            return;
        }
    }
    for (int c = 0; c < n; ++c) {
        v[c] = ofxsGPUInterpolateAs(p, src, filter, &fp, c, plain);
    }
    if ( noJ || (filter == OFXS_GPU_FILTER_BOX) || (filter == OFXS_GPU_FILTER_IMPULSE) ) {
        return;
    }
    if ( !ofxsGPUFootprintReads(p, filter, &fp) ) {
        const OfxsGPUFF halfPixel = ofxsGPUMakeFF(0.5f, 0.f);
        const OfxsGPUFF hx = ofxsGPUFFAdd( ofxsGPUFFScale(ofxsGPUFFAdd( ofxsGPUFFAbs(J[0]), ofxsGPUFFAbs(J[1]) ), 0.5f), halfPixel );
        const OfxsGPUFF hy = ofxsGPUFFAdd( ofxsGPUFFScale(ofxsGPUFFAdd( ofxsGPUFFAbs(J[2]), ofxsGPUFFAbs(J[3]) ), 0.5f), halfPixel );
        if ( ofxsGPUMissesBounds(p, fx, fy, hx, hy) ) {
            return;
        }
    }
    int lx, ly;
    if (m->affine) {
        lx = m->levels[2 * jcase];
        ly = m->levels[2 * jcase + 1];
    } else {
        lx = ofxsGPUSuperLevel( ofxsGPUNorm2(J[0], J[2]) );
        ly = ofxsGPUSuperLevel( ofxsGPUNorm2(J[1], J[3]) );
    }
    const int pow3[5] = { 1, 3, 9, 27, 81 };
    if ( (lx == 0) && (ly == 0) ) {
        return; // the centre sample alone
    }
    ofxsGPUSuperMean(p, src, fx, fy, J, pow3[lx], pow3[ly], n, v);
}

// ---- Exact (doc/gpu-filters.md, Section 5.3) ----

// kOfxsFilterPrefilterMaxTaps: the taps of Lanczos6 at the largest width, 64, 2 R w + 2
#define OFXS_GPU_PREFILTER_MAX_TAPS 386

// The weight of the filter's kernel at the distance x (ofxsFilterKernel, and for the sinc filters
// ofxsFilterPrefilterSincWeights): the (B, C) filters, Bilinear and Cubic in float-float, their polynomials at |x| (the
// tap c's at |x| below 1, the tap c - 1's at |x| - 1 below 2); the sinc filters in float (hi), exactly 1 at 0 and 0 at
// the other integers, sin(pi x) = (-1)^k sin(pi e) and sin(pi x / R) from the exact constants for x = k + e, k the
// nearest integer
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUPrefilterKernel(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                       int filter,
                       OfxsGPUFF x)
{
    const OfxsGPUFF zero = ofxsGPUMakeFF(0.f, 0.f);
    const OfxsGPUFF one = ofxsGPUMakeFF(1.f, 0.f);
    const OfxsGPUFF ax = ofxsGPUFFAbs(x);

    if ( ofxsGPUFilterIsSinc(filter) ) {
        const int R = ofxsGPUFilterSincRadius(filter);
        if ( (x.lo == 0.f) && (x.hi == floor(x.hi)) ) {
            return (x.hi == 0.f) ? one : zero;
        }
        if ( !ofxsGPUFFLess( ax, ofxsGPUMakeFF( (float)R, 0.f ) ) ) {
            return zero;
        }
        const float k = round(x.hi);
        const int ki = (int)k;
        const float e = ofxsGPUFFToFloat( ofxsGPUFFAdd( x, ofxsGPUMakeFF(-k, 0.f) ) ); // in [-0.5, 0.5]
        const float sx = (ki % 2 == 0) ? sinpi(e) : -sinpi(e);
        const float px = 3.14159265358979323846f * ofxsGPUFFToFloat(x);
        if (filter == OFXS_GPU_FILTER_SINC4) {
            return ofxsGPUMakeFF(sx / px, 0.f);
        }
        const float a = e / (float)R;
        const float sw = ofxsGPUSinPiOver(ki, R) * cospi(a) + ofxsGPUCosPiOver(ki, R) * sinpi(a);

        return ofxsGPUMakeFF( ( (float)R * sx * sw ) / (px * px), 0.f );
    }
    if ( !ofxsGPUFFLess(ax, one) ) {
        if ( ofxsGPUFilterIsBC(filter) && ofxsGPUFFLess( ax, ofxsGPUMakeFF(2.f, 0.f) ) ) {
            return ofxsGPUBCTapFF( p->bc, 0, ofxsGPUFFAdd( ax, ofxsGPUFFNeg(one) ) );
        }

        return zero;
    }
    if (filter == OFXS_GPU_FILTER_BILINEAR) {
        return ofxsGPUFFAdd( one, ofxsGPUFFNeg(ax) );
    }
    if (filter == OFXS_GPU_FILTER_CUBIC) {
        // 1 + x^2 (-3 + 2 x)
        const OfxsGPUFF t = ofxsGPUFFAdd( ofxsGPUMakeFF(-3.f, 0.f), ofxsGPUFFScale(ax, 2.f) );

        return ofxsGPUFFAdd( one, ofxsGPUFFMul( ofxsGPUFFMul(ax, ax), t ) );
    }

    return ofxsGPUBCTapFF(p->bc, 1, ax);
}

// The source pixel xs of the tap at the pixel x along an axis of bounds [b1, b2) and RoD [r1, r2)
// (ofxsFilterPrefilterTapIndex): clamped to the bounds without Black Outside, and with it inside the RoD; 0 where the
// tap is black (xs outside the bounds)
OFXS_GPU_FUNC int
ofxsGPUPrefilterTapPixel(OFXS_GPU_INT64 x,
                         int blackOutside,
                         int b1,
                         int b2,
                         int r1,
                         int r2,
                         OFXS_GPU_PRIVATE OFXS_GPU_INT64* xs)
{
    OFXS_GPU_INT64 s = x;

    if ( !blackOutside || ( (r1 <= x) && (x < r2) ) ) {
        s = (x > b2 - 1) ? b2 - 1 : x;
        s = (s < b1) ? b1 : s;
    }
    *xs = s;

    return (b1 <= s) && (s < b2);
}

// floor(v) clamped to [-2147483647, 2147483645] (ofxsFloorToPixel)
OFXS_GPU_FUNC OFXS_GPU_INT64
ofxsGPUFloorToPixel(OfxsGPUFF v)
{
    const float f = isfinite(v.hi) ? ofxsGPUFFFloor(v) : v.hi;

    if ( (f > -2147483647.f) && (f < 2147483645.f) ) {
        return (OFXS_GPU_INT64)f;
    }

    return (f >= 2147483645.f) ? 2147483645 : -2147483647;
}

// The taps of Exact along one axis (ofxsFilterPrefilterTaps): the n pixels from first whose centre is within R w of the
// position f, w the clamped width, the sum of their weights (float-float, the CPU's sum of doubles), and whether one of
// them is black or inside the bounds [b1, b2)
typedef struct OfxsGPUPrefilterAxis
{
    OFXS_GPU_INT64 first;
    int n;
    int black;
    int any;
    OfxsGPUFF f;
    OfxsGPUFF w;
    OfxsGPUFF sum;
} OfxsGPUPrefilterAxis;

// the weight of the tap i, before the normalization: the kernel at (first + i + 0.5 - f) / w
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUPrefilterTapWeight(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                          OFXS_GPU_PRIVATE const OfxsGPUPrefilterAxis* a,
                          int i)
{
    const OfxsGPUFF d = ofxsGPUFFAdd( ofxsGPUFFAdd( ofxsGPUFFOfInt(a->first + i), ofxsGPUMakeFF(0.5f, 0.f) ), ofxsGPUFFNeg(a->f) );
    const int unit = (a->w.hi == 1.f) && (a->w.lo == 0.f);

    return ofxsGPUPrefilterKernel( p, p->filter, unit ? d : ofxsGPUFFDiv(d, a->w) );
}

// the normalized weight of the tap i, rounded to float: its sign and its zeros are the float-float weight's
OFXS_GPU_FUNC float
ofxsGPUPrefilterNormWeight(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                           OFXS_GPU_PRIVATE const OfxsGPUPrefilterAxis* a,
                           int i)
{
    return ofxsGPUFFDiv(ofxsGPUPrefilterTapWeight(p, a, i), a->sum).hi;
}

// 0 if there is no tap or the weights sum to 0 (then the CPU takes the plain filter)
OFXS_GPU_FUNC int
ofxsGPUPrefilterAxisOf(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                       OfxsGPUFF f,
                       OfxsGPUFF w,
                       int b1,
                       int b2,
                       int r1,
                       int r2,
                       OFXS_GPU_PRIVATE OfxsGPUPrefilterAxis* a)
{
    const OfxsGPUFF g = ofxsGPUFFAdd( f, ofxsGPUMakeFF(-0.5f, 0.f) );
    const OfxsGPUFF rw = ofxsGPUFFMulF( w, (float)ofxsGPUFilterRadius(p->filter) );
    const OFXS_GPU_INT64 i1 = ofxsGPUFloorToPixel( ofxsGPUFFAdd( g, ofxsGPUFFNeg(rw) ) ) + 1;
    const OFXS_GPU_INT64 n = ofxsGPUFloorToPixel( ofxsGPUFFAdd(g, rw) ) - i1 + 1;

    a->first = i1;
    a->n = (n > OFXS_GPU_PREFILTER_MAX_TAPS) ? OFXS_GPU_PREFILTER_MAX_TAPS : (int)n;
    a->f = f;
    a->w = w;
    a->black = 0;
    a->any = 0;
    a->sum = ofxsGPUMakeFF(0.f, 0.f);
    if (a->n <= 0) {
        return 0;
    }
    for (int i = 0; i < a->n; ++i) {
        OFXS_GPU_INT64 xs = 0;
        const int in = ofxsGPUPrefilterTapPixel(i1 + i, p->blackOutside, b1, b2, r1, r2, &xs);
        a->black = a->black || !in;
        a->any = a->any || in;
        a->sum = ofxsGPUFFAdd( a->sum, ofxsGPUPrefilterTapWeight(p, a, i) );
    }

    return a->sum.hi != 0.f;
}

// One sum of Exact, as the CPU's double sum and as its limit (OfxsFilterLimit) at once: the class of the double sum
// (cls: 1 an infinite term of sign +, 2 one of sign -, 4 a NaN term: a NaN sample, or a zero weight times an infinite
// one), the limit's NaN, its coefficient m of the infinite samples, and the finite part f (scaled, Section 4.2)
typedef struct OfxsGPUExactSum
{
    int cls;
    int nan;
    OfxsGPUFF m;
    OfxsGPUFF f;
} OfxsGPUExactSum;

OFXS_GPU_FUNC OfxsGPUExactSum
ofxsGPUExactSumInit(void)
{
    OfxsGPUExactSum s;

    s.cls = 0;
    s.nan = 0;
    s.m = ofxsGPUMakeFF(0.f, 0.f);
    s.f = ofxsGPUMakeFF(0.f, 0.f);

    return s;
}

// adds w v, for the weight w and the value v of the exact evaluation (a scaled finite value, +-inf or NaN)
OFXS_GPU_FUNC void
ofxsGPUExactSumAdd(OFXS_GPU_PRIVATE OfxsGPUExactSum* s,
                   float w,
                   OfxsGPUFF v)
{
    if ( isnan(v.hi) ) {
        s->cls |= 4;
        s->nan = 1;
    } else if ( isinf(v.hi) ) {
        s->cls |= (w == 0.f) ? 4 : ( (w > 0.f) == (v.hi > 0.f) ) ? 1 : 2;
        s->m = ofxsGPUFFAdd( s->m, ofxsGPUMakeFF( (v.hi > 0.f) ? w : -w, 0.f ) );
    } else {
        s->f = ofxsGPUFFAdd( s->f, ofxsGPUFFMulF(v, w) );
    }
}

// the value of the CPU's double sum: NaN, +-inf, or the finite part
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUExactSumDouble(OFXS_GPU_PRIVATE const OfxsGPUExactSum* s)
{
    if ( (s->cls & 4) || (s->cls == 3) ) {
        return ofxsGPUMakeFF(OFXS_GPU_NAN, 0.f);
    }
    if (s->cls) {
        return ofxsGPUMakeFF( (s->cls == 1) ? OFXS_GPU_INFINITY : -OFXS_GPU_INFINITY, 0.f );
    }

    return s->f;
}

// the value of its limit (OfxsFilterLimit::value)
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUExactSumLimit(OFXS_GPU_PRIVATE const OfxsGPUExactSum* s)
{
    return ofxsGPUExtLimit( s->nan, s->m.hi, s->f );
}

// Deringing's clamp of v to [lo, hi] (ofxsFilterClampToPass): none where the range is empty or v is NaN
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUClampToPass(OfxsGPUFF v,
                   OfxsGPUFF lo,
                   OfxsGPUFF hi)
{
    if ( isnan(v.hi) || ofxsGPUExtLess(hi, lo) ) {
        return v;
    }

    return ofxsGPUExtLess(v, lo) ? lo : ofxsGPUExtLess(hi, v) ? hi : v;
}

// the range [lo, hi] extended by v, NaN skipped (std::min and std::max)
OFXS_GPU_FUNC void
ofxsGPURangeAdd(OFXS_GPU_PRIVATE OfxsGPUFF* lo,
                OFXS_GPU_PRIVATE OfxsGPUFF* hi,
                OfxsGPUFF v)
{
    if ( ofxsGPUExtLess(v, *lo) ) {
        *lo = v;
    }
    if ( ofxsGPUExtLess(*hi, v) ) {
        *hi = v;
    }
}

// The prefilter's sum of the source over the taps tx and ty (their float weights kx and ky), the n channels into v
// (ofxsFilterPrefilterSum, Exact's and aligned Feline's): row by row as the CPU's double sum; where a channel's is NaN
// before its clamp, every channel again on the limits, column by column (row by row with Deringing, which this pass
// computes along). With clamp, the range clamp: with clampRange, to the range of every tap; else each row to the range
// of its taps, then the column of row results to theirs. A black tap is a zero sample of the ranges.
OFXS_GPU_FUNC void
ofxsGPUPrefilterSum(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                    OFXS_GPU_GLOBAL const OFXS_GPU_UINT8* src,
                    OFXS_GPU_PRIVATE const OfxsGPUPrefilterAxis* tx,
                    OFXS_GPU_PRIVATE const OfxsGPUPrefilterAxis* ty,
                    OFXS_GPU_PRIVATE const float* kx,
                    OFXS_GPU_PRIVATE const float* ky,
                    int clamp,
                    int clampRange,
                    int n,
                    OFXS_GPU_PRIVATE float* v)
{
    const float scale = 0.125f;
    const int perPass = clamp && !clampRange;
    const OfxsGPUFF inf = ofxsGPUMakeFF(OFXS_GPU_INFINITY, 0.f);
    const OfxsGPUFF ninf = ofxsGPUMakeFF(-OFXS_GPU_INFINITY, 0.f);
    const OfxsGPUFF zero = ofxsGPUMakeFF(0.f, 0.f);
    const int black = tx->black || ty->black;
    const int any = tx->any && ty->any;
    OfxsGPUExactSum acc[4]; // the column of row results, as doubles (Deringing: of the double rows)
    OfxsGPUExactSum accL[4]; // Deringing: the column of the limit rows
    OfxsGPUFF lo[4], hi[4], loL[4], hiL[4]; // the clamp's range (Deringing: of the row results)
    int nan = 0;

    for (int c = 0; c < n; ++c) {
        acc[c] = ofxsGPUExactSumInit();
        accL[c] = ofxsGPUExactSumInit();
        const int b = perPass ? ty->black : black;
        lo[c] = loL[c] = b ? zero : inf;
        hi[c] = hiL[c] = b ? zero : ninf;
    }
    for (int j = 0; j < ty->n; ++j) {
        OFXS_GPU_INT64 ys = 0;
        if ( !ofxsGPUPrefilterTapPixel(ty->first + j, p->blackOutside, p->bounds.y1, p->bounds.y2, p->rod.y1, p->rod.y2, &ys) ) {
            continue;
        }
        OfxsGPUExactSum row[4];
        OfxsGPUFF rlo[4], rhi[4];
        for (int c = 0; c < n; ++c) {
            row[c] = ofxsGPUExactSumInit();
            rlo[c] = tx->black ? zero : inf;
            rhi[c] = tx->black ? zero : ninf;
        }
        for (int i = 0; i < tx->n; ++i) {
            OFXS_GPU_INT64 xs = 0;
            if ( !ofxsGPUPrefilterTapPixel(tx->first + i, p->blackOutside, p->bounds.x1, p->bounds.x2, p->rod.x1, p->rod.x2, &xs) ) {
                continue;
            }
            for (int c = 0; c < n; ++c) {
                const OfxsGPUFF a = ofxsGPUExtOfTap(ofxsGPUFetchSample(&p->srcDesc, src, xs, ys, c), scale);
                ofxsGPUExactSumAdd(&row[c], kx[i], a);
                if (perPass) {
                    ofxsGPURangeAdd(&rlo[c], &rhi[c], a);
                } else if (clamp) {
                    ofxsGPURangeAdd(&lo[c], &hi[c], a);
                }
            }
        }
        for (int c = 0; c < n; ++c) {
            if (perPass) {
                const OfxsGPUFF r = ofxsGPUClampToPass(ofxsGPUExactSumDouble(&row[c]), rlo[c], rhi[c]);
                const OfxsGPUFF rL = ofxsGPUClampToPass(ofxsGPUExactSumLimit(&row[c]), rlo[c], rhi[c]);
                ofxsGPUExactSumAdd(&acc[c], ky[j], r);
                ofxsGPUExactSumAdd(&accL[c], ky[j], rL);
                ofxsGPURangeAdd(&lo[c], &hi[c], r);
                ofxsGPURangeAdd(&loL[c], &hiL[c], rL);
            } else {
                ofxsGPUExactSumAdd( &acc[c], ky[j], ofxsGPUExactSumDouble(&row[c]) );
            }
        }
    }
    for (int c = 0; c < n; ++c) {
        nan = nan || isnan(ofxsGPUExactSumDouble(&acc[c]).hi);
    }
    if (perPass) {
        for (int c = 0; c < n; ++c) {
            const OfxsGPUFF I = nan ? ofxsGPUClampToPass(ofxsGPUExactSumLimit(&accL[c]), loL[c], hiL[c]) :
                                ofxsGPUClampToPass(ofxsGPUExactSumDouble(&acc[c]), lo[c], hi[c]);
            v[c] = any ? ofxsGPUExtToFloat(I, 8.f) : 0.f;
        }

        return;
    }
    if (nan && any) {
        // the limits, column by column, each column's sum its limit (ofxsFilterPassLimit)
        for (int c = 0; c < n; ++c) {
            acc[c] = ofxsGPUExactSumInit();
        }
        for (int i = 0; i < tx->n; ++i) {
            OFXS_GPU_INT64 xs = 0;
            if ( !ofxsGPUPrefilterTapPixel(tx->first + i, p->blackOutside, p->bounds.x1, p->bounds.x2, p->rod.x1, p->rod.x2, &xs) ) {
                continue;
            }
            OfxsGPUExactSum col[4];
            for (int c = 0; c < n; ++c) {
                col[c] = ofxsGPUExactSumInit();
            }
            for (int j = 0; j < ty->n; ++j) {
                OFXS_GPU_INT64 ys = 0;
                if ( !ofxsGPUPrefilterTapPixel(ty->first + j, p->blackOutside, p->bounds.y1, p->bounds.y2, p->rod.y1, p->rod.y2, &ys) ) {
                    continue;
                }
                for (int c = 0; c < n; ++c) {
                    ofxsGPUExactSumAdd( &col[c], ky[j], ofxsGPUExtOfTap(ofxsGPUFetchSample(&p->srcDesc, src, xs, ys, c), scale) );
                }
            }
            for (int c = 0; c < n; ++c) {
                ofxsGPUExactSumAdd( &acc[c], kx[i], ofxsGPUExactSumLimit(&col[c]) );
            }
        }
    }
    for (int c = 0; c < n; ++c) {
        OfxsGPUFF I = nan ? ofxsGPUExactSumLimit(&acc[c]) : ofxsGPUExactSumDouble(&acc[c]);
        if (clamp && any) {
            // std::max(lo, std::min(I, hi)): a NaN gives lo
            I = ofxsGPUExtLess(hi[c], I) ? hi[c] : I;
            I = ofxsGPUExtLess(lo[c], I) ? I : lo[c];
        }
        v[c] = any ? ofxsGPUExtToFloat(I, 8.f) : 0.f;
    }
}

// Exact at the source position f with the derivatives J (ofxsFilterInterpolate2DPrefilter), the n channels into v:
// Supersampling for Impulse and Box (ofxsGPUSuper, for the output pixel (x, y) and the case jcase of J); the plain
// filter where J doesn't scale down or an axis has no taps; else the kernel widened by the clamped width along each
// axis, with Deringing in the clamp mode of clampRange (p->clampRange, or 1 for Feline's fallback, which takes the
// CPU's default)
OFXS_GPU_FUNC void
ofxsGPUExact(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
             OFXS_GPU_PRIVATE const OfxsGPUTransformMatrix* m,
             OFXS_GPU_GLOBAL const OFXS_GPU_UINT8* src,
             int x,
             int y,
             OfxsGPUFF fx,
             OfxsGPUFF fy,
             OFXS_GPU_PRIVATE const OfxsGPUFF* J,
             int jcase,
             int clampRange,
             int n,
             OFXS_GPU_PRIVATE float* v)
{
    const int filter = p->filter;

    if (ofxsGPUFilterRadius(filter) == 0) {
        ofxsGPUSuper(p, m, src, x, y, fx, fy, J, jcase, n, v, 0);

        return;
    }
    OfxsGPUPrefilterAxis tx = OFXS_GPU_ZERO, ty = OFXS_GPU_ZERO;
    if ( !ofxsGPUScalesDown(p, J) ||
         !ofxsGPUPrefilterAxisOf(p, fx, ofxsGPUPrefilterWidth(J[0], J[1]), p->bounds.x1, p->bounds.x2, p->rod.x1, p->rod.x2, &tx) ||
         !ofxsGPUPrefilterAxisOf(p, fy, ofxsGPUPrefilterWidth(J[2], J[3]), p->bounds.y1, p->bounds.y2, p->rod.y1, p->rod.y2, &ty) ) {
        const OfxsGPUFootprint fp = ofxsGPUFootprintOf(p, filter, fx, fy);
        for (int c = 0; c < n; ++c) {
            v[c] = ofxsGPUInterpolate(p, src, filter, &fp, c);
        }

        return;
    }
    float kx[OFXS_GPU_PREFILTER_MAX_TAPS];
    float ky[OFXS_GPU_PREFILTER_MAX_TAPS];
    for (int i = 0; i < tx.n; ++i) {
        kx[i] = ofxsGPUPrefilterNormWeight(p, &tx, i);
    }
    for (int j = 0; j < ty.n; ++j) {
        ky[j] = ofxsGPUPrefilterNormWeight(p, &ty, j);
    }
    ofxsGPUPrefilterSum(p, src, &tx, &ty, kx, ky, p->deringing && ofxsGPUFilterUsesClamp(filter), clampRange, n, v);
}

// ---- Rows per pixel (doc/gpu-filters.md, Section 5.4) ----

// kOfxsFilterRowsTableRadius * kOfxsFilterRowsTable: the table's entries run from -192 to 192
#define OFXS_GPU_ROWS_TABLE_RN 192
// ofxsFilterRowsMaxTaps of Lanczos6: 2 R 64 + 3
#define OFXS_GPU_ROWS_MAX_TAPS 387

// The taps of Rows along one axis (ofxsFilterRowsTaps): the n pixels from first within the reach of the position f,
// the tap i reading the table entry e0 + i entries, the inverse of the entries' sum (float-float), and whether one of
// the taps is black or inside the bounds
typedef struct OfxsGPURowsAxis
{
    OFXS_GPU_INT64 first;
    int n;
    int black;
    int any;
    int entries;
    int e0;
    OfxsGPUFF inv;
} OfxsGPURowsAxis;

// the table's entry e (its double as hi then lo), 0 beyond the table
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPURowsEntry(OFXS_GPU_GLOBAL const float* table,
                 int e)
{
    if ( (e < -OFXS_GPU_ROWS_TABLE_RN) || (e > OFXS_GPU_ROWS_TABLE_RN) ) {
        return ofxsGPUMakeFF(0.f, 0.f);
    }
    const int k = 2 * (e + OFXS_GPU_ROWS_TABLE_RN);

    return ofxsGPUMakeFF(table[k], table[k + 1]);
}

// the normalized weight of the tap i, rounded to float (its sign and its zeros are the table's)
OFXS_GPU_FUNC float
ofxsGPURowsWeight(OFXS_GPU_GLOBAL const float* table,
                  OFXS_GPU_PRIVATE const OfxsGPURowsAxis* a,
                  int i)
{
    return ofxsGPUFFMul( ofxsGPURowsEntry(table, a->e0 + i * a->entries), a->inv ).hi;
}

// 0 if there is no tap or the weights sum to 0. The entry of the pixel i is the nearest to its distance
// (i + 0.5 - f) entries, a tie going to the lower one: i entries + ceil(entries / 2 - 1/2 - f entries)
// (ofxsFilterRowsEntryOffset)
OFXS_GPU_FUNC int
ofxsGPURowsAxisOf(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                  OFXS_GPU_GLOBAL const float* table,
                  OfxsGPUFF f,
                  OfxsGPUFF w,
                  int b1,
                  int b2,
                  int r1,
                  int r2,
                  OFXS_GPU_PRIVATE OfxsGPURowsAxis* a)
{
    const int entries = ofxsGPURowsEntries(w);
    const OfxsGPUFF reach = ofxsGPURowsReach(p->filter, entries);
    const OfxsGPUFF g = ofxsGPUFFAdd( f, ofxsGPUMakeFF(-0.5f, 0.f) );
    const OFXS_GPU_INT64 i1 = ofxsGPUFloorToPixel( ofxsGPUFFAdd( g, ofxsGPUFFNeg(reach) ) ) + 1;
    const OFXS_GPU_INT64 n = ofxsGPUFloorToPixel( ofxsGPUFFAdd(g, reach) ) - i1 + 1;
    // e0 = ceil(i1 entries + t), t = entries / 2 - 1/2 - f entries: i1 entries and f entries cancel, so the sum is in
    // float-float and the ceil taken on it, within 2 RN of 0
    const OfxsGPUFF t = ofxsGPUFFAdd( ofxsGPUMakeFF(0.5f * (float)entries - 0.5f, 0.f), ofxsGPUFFNeg( ofxsGPUFFMulF(f, (float)entries) ) );
    const OfxsGPUFF E = ofxsGPUFFAdd( ofxsGPUFFOfInt( i1 * (OFXS_GPU_INT64)entries ), t );

    a->first = i1;
    a->n = (n > OFXS_GPU_ROWS_MAX_TAPS) ? OFXS_GPU_ROWS_MAX_TAPS : (int)n;
    a->entries = entries;
    a->black = 0;
    a->any = 0;
    a->e0 = 0;
    a->inv = ofxsGPUMakeFF(0.f, 0.f);
    if ( !(fabs(E.hi) <= 4.f * OFXS_GPU_ROWS_TABLE_RN) ) {
        return 0; // f too large or NaN: no tap
    }
    const float e0 = -ofxsGPUFFFloor( ofxsGPUFFNeg(E) );
    if ( !(fabs(e0) <= 2.f * OFXS_GPU_ROWS_TABLE_RN) || (a->n <= 0) ) {
        return 0;
    }
    a->e0 = (int)e0;
    OfxsGPUFF sum = ofxsGPUMakeFF(0.f, 0.f);
    for (int i = 0; i < a->n; ++i) {
        OFXS_GPU_INT64 xs = 0;
        const int in = ofxsGPUPrefilterTapPixel(i1 + i, p->blackOutside, b1, b2, r1, r2, &xs);
        a->black = a->black || !in;
        a->any = a->any || in;
        sum = ofxsGPUFFAdd( sum, ofxsGPURowsEntry(table, a->e0 + i * entries) );
    }
    if (sum.hi == 0.f) {
        return 0;
    }
    a->inv = ofxsGPUFFDiv(ofxsGPUMakeFF(1.f, 0.f), sum);

    return 1;
}

// the sample of channel c at the tap a along the row (the pixel xa of that axis) and the tap b across it (yb), the
// axes exchanged where the row follows the source columns
OFXS_GPU_FUNC float
ofxsGPURowsSample(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                  OFXS_GPU_GLOBAL const OFXS_GPU_UINT8* src,
                  int rows,
                  OFXS_GPU_INT64 xa,
                  OFXS_GPU_INT64 yb,
                  int c)
{
    return rows ? ofxsGPUFetchSample(&p->srcDesc, src, xa, yb, c) : ofxsGPUFetchSample(&p->srcDesc, src, yb, xa, c);
}

// v clipped at 0 (ofxsFilterClipNegative): a NaN stays
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUExtClipNegative(OfxsGPUFF v)
{
    return (v.hi < 0.f) ? ofxsGPUMakeFF(0.f, 0.f) : v;
}

// Rows at the source position f with the derivatives J (ofxsFilterInterpolate2DRows), the n channels into v, with the
// filter's table (2 * 385 floats, ofxsGPUTransformRowsTable): Impulse the nearest pixel along the row, then the
// nearest on the row's line; else the filter along the row, widened by |Jxx| (or |Jyx| where the row follows the
// source columns), and in each of its columns the filter across, widened by |Jyy| (|Jxy|), centred on the line. Without
// passes, one sum of every tap with Clamp's range of the pixels read (with 0 where a black tap has a weight); with
// Deringing (per pass) or eFilterClampNegative's Clamp (clipNegative), each column as a pass of its own, clamped and
// clipped, then the row of column results. As in Exact, the CPU's double sums with their limits (OfxsGPUExactSum): on
// the limits, each column's limit before the row's.
OFXS_GPU_FUNC void
ofxsGPURows(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
            OFXS_GPU_GLOBAL const OFXS_GPU_UINT8* src,
            OFXS_GPU_GLOBAL const float* table,
            OfxsGPUFF fx,
            OfxsGPUFF fy,
            OFXS_GPU_PRIVATE const OfxsGPUFF* J,
            int n,
            OFXS_GPU_PRIVATE float* v)
{
    const int filter = p->filter;
    const int rows = !ofxsGPUFFLess( ofxsGPUFFAbs(J[0]), ofxsGPUFFAbs(J[2]) );
    const OfxsGPUFF along = rows ? J[0] : J[2];
    OfxsGPUFF slope = ofxsGPUMakeFF(0.f, 0.f);
    if (along.hi != 0.f) {
        slope = ofxsGPUFFDiv(rows ? J[2] : J[0], along);
        if ( !isfinite(slope.hi) || !isfinite(slope.lo) ) {
            slope = ofxsGPUMakeFF(0.f, 0.f);
        }
    }
    const OfxsGPUFF fa = rows ? fx : fy;
    const OfxsGPUFF fc = rows ? fy : fx;
    const OfxsGPUFF halfPixel = ofxsGPUMakeFF(0.5f, 0.f);

    if (filter == OFXS_GPU_FILTER_IMPULSE) {
        const OFXS_GPU_INT64 ia = ofxsGPUNearestPixel(fa);
        const OfxsGPUFF d = ofxsGPUFFAdd( ofxsGPUFFAdd( ofxsGPUFFOfInt(ia), halfPixel ), ofxsGPUFFNeg(fa) );
        const OFXS_GPU_INT64 ic = ofxsGPUNearestPixel( ofxsGPUFFAdd( fc, ofxsGPUFFMul(slope, d) ) );
        for (int c = 0; c < n; ++c) {
            v[c] = ofxsGPUResampleTap(p, src, rows ? ia : ic, rows ? ic : ia, c);
        }

        return;
    }
    const OfxsGPUFF one = ofxsGPUMakeFF(1.f, 0.f);
    const OfxsGPUFF cap = ofxsGPUMakeFF(64.f, 0.f);
    const OfxsGPUFF aa = ofxsGPUFFAbs(along);
    const OfxsGPUFF ac = ofxsGPUFFAbs(rows ? J[3] : J[1]);
    const OfxsGPUFF wa = !ofxsGPUFFLess(one, aa) ? one : ofxsGPUFFLess(cap, aa) ? cap : aa;
    const OfxsGPUFF wc = !ofxsGPUFFLess(one, ac) ? one : ofxsGPUFFLess(cap, ac) ? cap : ac;
    const int ab1 = rows ? p->bounds.x1 : p->bounds.y1, ab2 = rows ? p->bounds.x2 : p->bounds.y2;
    const int ar1 = rows ? p->rod.x1 : p->rod.y1, ar2 = rows ? p->rod.x2 : p->rod.y2;
    const int cb1 = rows ? p->bounds.y1 : p->bounds.x1, cb2 = rows ? p->bounds.y2 : p->bounds.x2;
    const int cr1 = rows ? p->rod.y1 : p->rod.x1, cr2 = rows ? p->rod.y2 : p->rod.x2;
    OfxsGPURowsAxis ta;
    if ( !ofxsGPURowsAxisOf(p, table, fa, wa, ab1, ab2, ar1, ar2, &ta) ) {
        const OfxsGPUFootprint fp = ofxsGPUFootprintOf(p, filter, fx, fy);
        for (int c = 0; c < n; ++c) {
            v[c] = ofxsGPUInterpolate(p, src, filter, &fp, c);
        }

        return;
    }
    float ka[OFXS_GPU_ROWS_MAX_TAPS];
    for (int i = 0; i < ta.n; ++i) {
        ka[i] = ofxsGPURowsWeight(table, &ta, i);
    }
    const float scale = 0.125f;
    const int clamp = p->deringing && ofxsGPUFilterUsesClamp(filter);
    const int perPass = clamp && !p->clampRange;
    const int passes = perPass || p->clipNegative;
    const OfxsGPUFF zero = ofxsGPUMakeFF(0.f, 0.f);
    const OfxsGPUFF inf = ofxsGPUMakeFF(OFXS_GPU_INFINITY, 0.f);
    const OfxsGPUFF ninf = ofxsGPUMakeFF(-OFXS_GPU_INFINITY, 0.f);
    OfxsGPUExactSum acc[4]; // the CPU's double sum
    OfxsGPUExactSum accL[4]; // its limit, column by column
    OfxsGPUFF lo[4], hi[4], loL[4], hiL[4]; // Clamp's range (with passes, of the column results)
    int any = 0;
    int black = 0;
    for (int c = 0; c < n; ++c) {
        acc[c] = ofxsGPUExactSumInit();
        accL[c] = ofxsGPUExactSumInit();
        lo[c] = loL[c] = inf;
        hi[c] = hiL[c] = ninf;
    }
    for (int i = 0; i < ta.n; ++i) {
        if (ka[i] == 0.f) {
            continue;
        }
        const OFXS_GPU_INT64 ci = ta.first + i;
        // the column's taps across the row, centred on the line
        const OfxsGPUFF d = ofxsGPUFFAdd( ofxsGPUFFAdd( ofxsGPUFFOfInt(ci), halfPixel ), ofxsGPUFFNeg(fa) );
        OfxsGPURowsAxis tc;
        if ( !ofxsGPURowsAxisOf(p, table, ofxsGPUFFAdd( fc, ofxsGPUFFMul(slope, d) ), wc, cb1, cb2, cr1, cr2, &tc) ) {
            continue;
        }
        OFXS_GPU_INT64 xa;
        const int inA = ofxsGPUPrefilterTapPixel(ci, p->blackOutside, ab1, ab2, ar1, ar2, &xa);
        if (!inA && !passes) {
            black = 1; // a black column: a zero sample (its weights sum to 1, so one of them is not 0)
            continue;
        }
        OfxsGPUExactSum col[4];
        OfxsGPUFF clo[4], chi[4];
        int read = 0;
        int zeroSample = 0;
        for (int c = 0; c < n; ++c) {
            col[c] = ofxsGPUExactSumInit();
            clo[c] = inf;
            chi[c] = ninf;
        }
        for (int j = 0; j < tc.n; ++j) {
            const float kc = ofxsGPURowsWeight(table, &tc, j);
            if (kc == 0.f) {
                continue;
            }
            OFXS_GPU_INT64 yb;
            if ( !inA || !ofxsGPUPrefilterTapPixel(tc.first + j, p->blackOutside, cb1, cb2, cr1, cr2, &yb) ) {
                zeroSample = 1; // a zero sample, in the range of a pass
                continue;
            }
            read = 1;
            for (int c = 0; c < n; ++c) {
                const OfxsGPUFF s = ofxsGPUExtOfTap(ofxsGPURowsSample(p, src, rows, xa, yb, c), scale);
                ofxsGPUExactSumAdd(&col[c], kc, s);
                if (clamp) {
                    ofxsGPURangeAdd(&clo[c], &chi[c], s);
                }
            }
        }
        any = any || read;
        if (passes) {
            if (perPass && zeroSample) {
                for (int c = 0; c < n; ++c) {
                    ofxsGPURangeAdd(&clo[c], &chi[c], zero);
                }
            }
            for (int c = 0; c < n; ++c) {
                OfxsGPUFF r = ofxsGPUExactSumDouble(&col[c]);
                OfxsGPUFF rL = ofxsGPUExactSumLimit(&col[c]);
                if (perPass) {
                    r = ofxsGPUClampToPass(r, clo[c], chi[c]);
                    rL = ofxsGPUClampToPass(rL, clo[c], chi[c]);
                }
                if (p->clipNegative) {
                    r = ofxsGPUExtClipNegative(r);
                    rL = ofxsGPUExtClipNegative(rL);
                }
                ofxsGPUExactSumAdd(&acc[c], ka[i], r);
                ofxsGPUExactSumAdd(&accL[c], ka[i], rL);
                if ( clamp && (read || zeroSample) ) {
                    ofxsGPURangeAdd(&lo[c], &hi[c], r);
                    ofxsGPURangeAdd(&loL[c], &hiL[c], rL);
                }
            }
        } else {
            black = black || zeroSample;
            for (int c = 0; c < n; ++c) {
                // the double sum of the terms ka kc v: the column's class, its signs those of ka kc v
                const int cls = col[c].cls;
                acc[c].cls |= (ka[i] > 0.f) ? cls : ( (cls & 4) | ( (cls & 1) << 1 ) | ( (cls & 2) >> 1 ) );
                acc[c].f = ofxsGPUFFAdd( acc[c].f, ofxsGPUFFMulF(col[c].f, ka[i]) );
                ofxsGPUExactSumAdd( &accL[c], ka[i], ofxsGPUExactSumLimit(&col[c]) );
                if (clamp) {
                    // the range of the samples read (empty in a channel whose samples are all NaN)
                    lo[c] = ofxsGPUExtLess(clo[c], lo[c]) ? clo[c] : lo[c];
                    hi[c] = ofxsGPUExtLess(hi[c], chi[c]) ? chi[c] : hi[c];
                }
            }
        }
    }
    int nan = 0;
    for (int c = 0; c < n; ++c) {
        nan = nan || isnan(ofxsGPUExactSumDouble(&acc[c]).hi);
    }
    nan = nan && any;
    for (int c = 0; c < n; ++c) {
        OfxsGPUFF I = nan ? ofxsGPUExactSumLimit(&accL[c]) : ofxsGPUExactSumDouble(&acc[c]);
        if (clamp && any) {
            if (passes) {
                I = nan ? ofxsGPUClampToPass(I, loL[c], hiL[c]) : ofxsGPUClampToPass(I, lo[c], hi[c]);
            } else {
                OfxsGPUFF l = lo[c], h = hi[c];
                if (black) {
                    l = ofxsGPUExtLess(zero, l) ? zero : l;
                    h = ofxsGPUExtLess(h, zero) ? zero : h;
                }
                // std::max(l, std::min(I, h)): a NaN gives l
                I = ofxsGPUExtLess(h, I) ? h : I;
                I = ofxsGPUExtLess(l, I) ? I : l;
            }
        }
        v[c] = any ? ofxsGPUExtToFloat(I, 8.f) : 0.f;
    }
}

// ---- Feline per pixel (doc/gpu-filters.md, Section 5.5) ----

#define OFXS_GPU_FELINE_MAX_N 26 // OfxsFilterFelineGauss::kMaxN
#define OFXS_GPU_FELINE_LINE_MAX (OFXS_GPU_FELINE_MAX_PROBES + 1) // OfxsFilterFelineLine::kMax
#define OFXS_GPU_FELINE_PROBE_TAPS (2 * 3 + 2 * OFXS_GPU_FELINE_MAX_N) // OfxsFilterFelineProbeTaps::kMaxTaps
// The taps of an aligned axis (ofxsFilterFelineTaps): its probes are within T1 < 16.1 of the position
// (ofxsFilterFelineProbesSum's bound), so their first taps are at most 33 apart, plus 2 R + 2 N of a probe's: at most
// 91
#define OFXS_GPU_FELINE_AXIS_TAPS 96

// exp(x) of a float-float x in [-44 ln 2, 0], in float-float: x = k ln 2 + r, e^(r / 16) by its Taylor series to
// the 8th power (its remainder below 2^-60), squared four times, times 2^k exactly
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUFFExpNeg(OfxsGPUFF x)
{
    const OfxsGPUFF ln2 = ofxsGPUMakeFF(0.693147182f, -1.90465421e-09f);
    const OfxsGPUFF one = ofxsGPUMakeFF(1.f, 0.f);
    const float k = round(x.hi / 0.693147182f);
    const OfxsGPUFF s = ofxsGPUFFScale(ofxsGPUFFAdd( x, ofxsGPUFFNeg( ofxsGPUFFMulF(ln2, k) ) ), 0.0625f);
    OfxsGPUFF e = one;

    for (int i = 8; i >= 1; --i) {
        e = ofxsGPUFFAdd( one, ofxsGPUFFDiv( ofxsGPUFFMul(s, e), ofxsGPUMakeFF( (float)i, 0.f ) ) );
    }
    for (int i = 0; i < 4; ++i) {
        e = ofxsGPUFFMul(e, e);
    }
    for (int i = 0; i < (int)(-k); ++i) {
        e = ofxsGPUFFScale(e, 0.5f);
    }

    return e;
}

// log(x) of a float-float x in (0, 1], in float-float: y0 = log(x.hi), then log(x exp(-y0)) = d - d^2 / 2 for
// d = x exp(-y0) - 1, about the float logarithm's error
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUFFLogUnit(OfxsGPUFF x)
{
    const float y0 = log(x.hi);
    const OfxsGPUFF d = ofxsGPUFFAdd( ofxsGPUFFDiv( x, ofxsGPUFFExpNeg( ofxsGPUMakeFF(y0, 0.f) ) ), ofxsGPUMakeFF(-1.f, 0.f) );

    return ofxsGPUFFAdd( ofxsGPUMakeFF(y0, 0.f), ofxsGPUFFAdd( d, ofxsGPUMakeFF(-0.5f * d.hi * d.hi, 0.f) ) );
}

// The sum s0 of q^(n^2) for |n| <= N, and its moments s2 (of n^2) and s4 (of n^4), q = exp(t), the terms into g[N + n]
// and g[N - n] (ofxsFilterFelineGaussMoments), in float-float
OFXS_GPU_FUNC void
ofxsGPUFelineMoments(int N,
                     OfxsGPUFF t,
                     OFXS_GPU_PRIVATE OfxsGPUFF* s0,
                     OFXS_GPU_PRIVATE OfxsGPUFF* s2,
                     OFXS_GPU_PRIVATE OfxsGPUFF* s4,
                     OFXS_GPU_PRIVATE OfxsGPUFF* g)
{
    const OfxsGPUFF q = ofxsGPUFFExpNeg(t);
    const OfxsGPUFF q2 = ofxsGPUFFMul(q, q);
    OfxsGPUFF w = ofxsGPUMakeFF(1.f, 0.f); // q^(n^2)
    OfxsGPUFF step = q; // q^(2 n + 1)
    OfxsGPUFF a = w, b = ofxsGPUMakeFF(0.f, 0.f), c = b;

    g[N] = w;
    for (int n = 1; n <= N; ++n) {
        w = ofxsGPUFFMul(w, step);
        step = ofxsGPUFFMul(step, q2);
        const float n2 = (float)(n * n);
        const OfxsGPUFF w2 = ofxsGPUFFScale(w, 2.f);
        a = ofxsGPUFFAdd(a, w2);
        b = ofxsGPUFFAdd( b, ofxsGPUFFMulF(w2, n2) );
        c = ofxsGPUFFAdd( c, ofxsGPUFFMulF(w2, n2 * n2) );
        g[N + n] = w;
        g[N - n] = w;
    }
    *s0 = a;
    *s2 = b;
    *s4 = c;
}

// Feline's discrete Gaussian of variance v (ofxsFilterFelineGaussCompute) in float-float: its taps g[N + n], |n| <= N,
// normalized; returns N. The identity at v <= 0, the three taps (v / 2, 1 - v, v / 2) for N = 1; else the CPU's
// Newton iteration on t = log q, from its start and in its bracket, stopped within 2^-36 v of the variance (the CPU's
// 1e-14 is below the float-float moments' rounding; the weights then differ by a few 2^-34 of theirs)
OFXS_GPU_FUNC int
ofxsGPUFelineGauss(OfxsGPUFF v,
                   OFXS_GPU_PRIVATE OfxsGPUFF* g)
{
    const OfxsGPUFF one = ofxsGPUMakeFF(1.f, 0.f);

    if ( !(v.hi > 0.f) ) {
        g[0] = one;

        return 0;
    }
    const float Nf = ofxsGPUFFCeil( ofxsGPUFFScale(ofxsGPUFFSqrt(v), 4.f) );
    const int N = (Nf > (float)OFXS_GPU_FELINE_MAX_N) ? OFXS_GPU_FELINE_MAX_N : (int)Nf;
    if (N == 1) {
        g[0] = ofxsGPUFFScale(v, 0.5f);
        g[1] = ofxsGPUFFAdd( one, ofxsGPUFFNeg(v) );
        g[2] = g[0];

        return 1;
    }
    OfxsGPUFF lo = ofxsGPUFFNeg( ofxsGPUFFDiv(one, v) );
    OfxsGPUFF hi = ofxsGPUMakeFF(0.f, 0.f);
    OfxsGPUFF t = ofxsGPUFFNeg( ofxsGPUFFDiv(ofxsGPUMakeFF(0.5f, 0.f), v) );
    if (N == 2) {
        t = hi = ofxsGPUFFLogUnit( ofxsGPUFFDiv( v, ofxsGPUFFScale(ofxsGPUFFAdd( one, ofxsGPUFFNeg(v) ), 2.f) ) );
    }
    OfxsGPUFF s0 = one, s2 = hi, s4 = hi;
    for (int it = 0; it < 64; ++it) {
        ofxsGPUFelineMoments(N, t, &s0, &s2, &s4, g);
        const OfxsGPUFF m = ofxsGPUFFDiv(s2, s0);
        const OfxsGPUFF e = ofxsGPUFFAdd( m, ofxsGPUFFNeg(v) );
        if ( !(fabs(e.hi) > 1.45519152e-11f * v.hi) ) { // 2^-36
            break;
        }
        if (e.hi < 0.f) {
            lo = t;
        } else {
            hi = t;
        }
        OfxsGPUFF next = ofxsGPUFFAdd( t, ofxsGPUFFNeg( ofxsGPUFFDiv( e, ofxsGPUFFAdd( ofxsGPUFFDiv(s4, s0), ofxsGPUFFNeg( ofxsGPUFFMul(m, m) ) ) ) ) );
        if ( !( ofxsGPUFFLess(lo, next) && ofxsGPUFFLess(next, hi) ) ) {
            next = ofxsGPUFFScale(ofxsGPUFFAdd(lo, hi), 0.5f);
        }
        if ( (next.hi == t.hi) && (next.lo == t.lo) ) {
            break;
        }
        t = next;
    }
    const OfxsGPUFF inv = ofxsGPUFFDiv(one, s0);
    for (int i = 0; i <= 2 * N; ++i) {
        g[i] = ofxsGPUFFMul(g[i], inv);
    }

    return N;
}

// The probes of a footprint of prefilter radii R1 >= R2 >= 0 for the reconstruction rho (ofxsFilterFelineLine), in
// float-float: their positions t on the major axis, their weights w (normalized), the variance of each probe's Gaussian
typedef struct OfxsGPUFelineLine
{
    OfxsGPUFF variance;
    int n;
    OfxsGPUFF t[OFXS_GPU_FELINE_LINE_MAX];
    OfxsGPUFF w[OFXS_GPU_FELINE_LINE_MAX];
} OfxsGPUFelineLine;

OFXS_GPU_FUNC void
ofxsGPUFelineLineOf(OfxsGPUFF R1,
                    OfxsGPUFF R2,
                    OfxsGPUFF rho,
                    OFXS_GPU_PRIVATE OfxsGPUFelineLine* line)
{
    const OfxsGPUFF zero = ofxsGPUMakeFF(0.f, 0.f);
    const OfxsGPUFF one = ofxsGPUMakeFF(1.f, 0.f);

    if ( !(R1.hi > 0.f) ) {
        line->variance = zero;
        line->n = 1;
        line->t[0] = zero;
        line->w[0] = one;

        return;
    }
    const OfxsGPUFF T1 = ofxsGPUFFSqrt( ofxsGPUNorm2(R1, rho) );
    const OfxsGPUFF Dr = ofxsGPUFFSqrt( ofxsGPUNorm2(R2, rho) );
    const OfxsGPUFF Dc = ofxsGPUFFDiv( ofxsGPUFFScale(T1, 2.f), ofxsGPUMakeFF( (float)(OFXS_GPU_FELINE_MAX_PROBES + 1), 0.f ) );
    const int capped = ofxsGPUFFLess(Dr, Dc);
    const OfxsGPUFF D = capped ? Dc : Dr;
    const OfxsGPUFF r2a = ofxsGPUFFAdd( ofxsGPUFFMul(D, D), ofxsGPUFFNeg( ofxsGPUFFMul(rho, rho) ) );
    const OfxsGPUFF r2b = ofxsGPUFFMul(R2, R2);
    line->variance = ofxsGPUFFMul( ofxsGPUMakeFF(kOfxsGPUFelineSigma[2], kOfxsGPUFelineSigma[3]),
                                   (capped && ofxsGPUFFLess(r2b, r2a)) ? r2a : r2b );
    const OfxsGPUFF ca = ofxsGPUFFAdd( ofxsGPUFFDiv(ofxsGPUFFScale(T1, 2.f), D), ofxsGPUMakeFF(-1.f, 0.f) );
    const OfxsGPUFF count = ofxsGPUFFLess(ca, one) ? one : ca;
    // the probes k = -m..m, and the fraction f of the two at +-(m + 1)
    const int m = (int)ofxsGPUFFFloor( ofxsGPUFFScale(ofxsGPUFFAdd( count, ofxsGPUMakeFF(-1.f, 0.f) ), 0.5f) );
    const OfxsGPUFF f = ofxsGPUFFScale(ofxsGPUFFAdd( count, ofxsGPUMakeFF(-(float)(2 * m + 1), 0.f) ), 0.5f);
    const int M = (f.hi > 0.f) ? m + 1 : m;
    // exp(-2 (k D / T1)^2) = q^(k^2), by recurrence from k = 0
    const OfxsGPUFF DT = ofxsGPUFFDiv(D, T1);
    const OfxsGPUFF q = ofxsGPUFFExpNeg( ofxsGPUFFScale(ofxsGPUFFMul(DT, DT), -2.f) );
    OfxsGPUFF wk[OFXS_GPU_FELINE_MAX_PROBES / 2 + 2];
    OfxsGPUFF w = one;
    OfxsGPUFF step = q; // q^(2 k + 1)
    for (int k = 0; k <= M; ++k) {
        wk[k] = w;
        w = ofxsGPUFFMul(w, step);
        step = ofxsGPUFFMul( step, ofxsGPUFFMul(q, q) );
    }
    OfxsGPUFF sum = zero;
    line->n = 0;
    for (int k = -M; k <= M; ++k) {
        OfxsGPUFF wp = wk[(k < 0) ? -k : k];
        if ( (M > m) && ( (k == -M) || (k == M) ) ) {
            wp = ofxsGPUFFMul(wp, f);
        }
        line->t[line->n] = ofxsGPUFFMulF( D, (float)k );
        line->w[line->n] = wp;
        sum = ofxsGPUFFAdd(sum, wp);
        ++line->n;
    }
    for (int k = 0; k < line->n; ++k) {
        line->w[k] = ofxsGPUFFDiv(line->w[k], sum);
    }
}

// The prefilter radius sqrt(max(s^2 - 1, 0)) of a singular value or width s, at most Feline's cap
// (ofxsFilterFelineRadius)
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUFelineRadius(OfxsGPUFF s)
{
    const OfxsGPUFF cap = ofxsGPUMakeFF(OFXS_GPU_FELINE_MAX_WIDTH, 0.f);
    const OfxsGPUFF w = ofxsGPUFFLess(cap, s) ? cap : s;

    return ofxsGPUFFLess(ofxsGPUMakeFF(1.f, 0.f), w) ? ofxsGPUFFSqrt( ofxsGPUFFAdd( ofxsGPUFFMul(w, w), ofxsGPUMakeFF(-1.f, 0.f) ) ) :
           ofxsGPUMakeFF(0.f, 0.f);
}

// Feline's footprint for the derivatives J (ofxsFilterFelineFootprint), 0 where it doesn't scale down (both singular
// values at most 1): whether it is aligned (the rows of J orthogonal, to 1e-12 of their norms), the major axis (ux, uy)
// and the line of its probes
typedef struct OfxsGPUFelineFootprint
{
    int aligned;
    OfxsGPUFF ux, uy;
    OfxsGPUFelineLine line;
} OfxsGPUFelineFootprint;

OFXS_GPU_FUNC int
ofxsGPUFelineFootprintOf(int filter,
                         OFXS_GPU_PRIVATE const OfxsGPUFF* J,
                         OFXS_GPU_PRIVATE OfxsGPUFelineFootprint* fp)
{
    const OfxsGPUFF zero = ofxsGPUMakeFF(0.f, 0.f);
    const OfxsGPUFF one = ofxsGPUMakeFF(1.f, 0.f);
    const OfxsGPUFF a = ofxsGPUNorm2(J[0], J[1]);
    const OfxsGPUFF b = ofxsGPUFFAdd( ofxsGPUFFMul(J[0], J[2]), ofxsGPUFFMul(J[1], J[3]) );
    const OfxsGPUFF c = ofxsGPUNorm2(J[2], J[3]);
    const OfxsGPUFF m = ofxsGPUFFScale(ofxsGPUFFAdd(a, c), 0.5f);
    const OfxsGPUFF amc = ofxsGPUFFAdd( a, ofxsGPUFFNeg(c) );
    const OfxsGPUFF d = ofxsGPUFFSqrt( ofxsGPUFFAdd( ofxsGPUFFScale(ofxsGPUFFMul(amc, amc), 0.25f), ofxsGPUFFMul(b, b) ) );
    const OfxsGPUFF l = ofxsGPUFFAdd(m, d);

    if ( !ofxsGPUFFLess(one, l) ) {
        return 0;
    }
    OfxsGPUFF R1, R2;
    fp->aligned = ofxsGPUFFLessEq( ofxsGPUFFAbs(b), ofxsGPUFFMul( ofxsGPUMakeFF(9.99999996e-13f, 3.99580258e-21f), ofxsGPUFFAdd(a, c) ) );
    if (fp->aligned) {
        const OfxsGPUFF wx = ofxsGPUFFSqrt(a);
        const OfxsGPUFF wy = ofxsGPUFFSqrt(c);
        R1 = ofxsGPUFelineRadius( ofxsGPUFFLess(wx, wy) ? wy : wx );
        R2 = ofxsGPUFelineRadius( ofxsGPUFFLess(wy, wx) ? wy : wx );
        fp->ux = ofxsGPUFFLess(wy, wx) ? one : zero;
        fp->uy = ofxsGPUFFLess(wy, wx) ? zero : one;
    } else {
        const OfxsGPUFF md = ofxsGPUFFAdd( m, ofxsGPUFFNeg(d) );
        R1 = ofxsGPUFelineRadius( ofxsGPUFFSqrt(l) );
        R2 = ofxsGPUFelineRadius( ofxsGPUFFSqrt( ofxsGPUFFLess(md, zero) ? zero : md ) );
        // the eigenvector of J J^T for l: (b, l - a) or (l - c, b), whichever is longer
        const OfxsGPUFF y1 = ofxsGPUFFAdd( l, ofxsGPUFFNeg(a) );
        const OfxsGPUFF x2 = ofxsGPUFFAdd( l, ofxsGPUFFNeg(c) );
        const OfxsGPUFF n1 = ofxsGPUNorm2(b, y1);
        const OfxsGPUFF n2 = ofxsGPUNorm2(x2, b);
        const int first = !ofxsGPUFFLess(n1, n2);
        const OfxsGPUFF inv = ofxsGPUFFDiv( one, ofxsGPUFFSqrt(first ? n1 : n2) );
        fp->ux = ofxsGPUFFMul(first ? b : x2, inv);
        fp->uy = ofxsGPUFFMul(first ? y1 : b, inv);
    }
    ofxsGPUFelineLineOf(R1, R2, ofxsGPUFelineRecon(filter), &fp->line);

    return 1;
}

// A source coordinate of the probes, clamped to +-2^30 (ofxsFilterFelineCoordinate; NaN gives -2^30)
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUFelineCoordinate(OfxsGPUFF f)
{
    const OfxsGPUFF bound = ofxsGPUMakeFF(1073741824.f, 0.f);
    const OfxsGPUFF a = ofxsGPUFFLess(bound, f) ? bound : f;

    return ofxsGPUFFLess(ofxsGPUFFNeg(bound), a) ? a : ofxsGPUFFNeg(bound);
}

// The 2R weights w of the filter's interpolation at the coordinate f (ofxsFilterFelineInterpTaps), from the returned
// tap: the sinc filters' (ofxsGPUSincWeights, in float), the others' kernel at their distances
// (ofxsGPUPrefilterKernel), normalized in float-float
OFXS_GPU_FUNC OFXS_GPU_INT64
ofxsGPUFelineInterpTaps(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                        int filter,
                        OfxsGPUFF f,
                        OFXS_GPU_PRIVATE OfxsGPUFF* w)
{
    const int R = ofxsGPUFilterRadius(filter);
    const OfxsGPUFF g = ofxsGPUFFAdd( f, ofxsGPUMakeFF(-0.5f, 0.f) );
    const OFXS_GPU_INT64 c = ofxsGPUFloorToPixel(g);
    const OFXS_GPU_INT64 i1 = c - R + 1;

    if ( ofxsGPUFilterIsSinc(filter) ) {
        const OfxsGPUFF zero = ofxsGPUMakeFF(0.f, 0.f);
        const OfxsGPUFF one = ofxsGPUMakeFF(1.f, 0.f);
        OfxsGPUFF d = ofxsGPUFFAdd( g, ofxsGPUFFNeg( ofxsGPUFFOfInt(c) ) );
        d = ofxsGPUFFLess(one, d) ? one : d;
        d = ofxsGPUFFLess(zero, d) ? d : zero;
        float ws[OFXS_GPU_RESAMPLE_MAX_TAPS];
        ofxsGPUSincWeights( filter, ofxsGPUFFToFloat(d), ws );
        for (int k = 0; k < 2 * R; ++k) {
            w[k] = ofxsGPUMakeFF(ws[k], 0.f);
        }

        return i1;
    }
    OfxsGPUFF s = ofxsGPUMakeFF(0.f, 0.f);
    for (int k = 0; k < 2 * R; ++k) {
        w[k] = ofxsGPUPrefilterKernel( p, filter, ofxsGPUFFAdd( ofxsGPUFFAdd( ofxsGPUFFOfInt(i1 + k), ofxsGPUMakeFF(0.5f, 0.f) ), ofxsGPUFFNeg(f) ) );
        s = ofxsGPUFFAdd(s, w[k]);
    }
    for (int k = 0; k < 2 * R; ++k) {
        w[k] = ofxsGPUFFDiv(w[k], s);
    }

    return i1;
}

// The taps of an aligned footprint along the source axis x, or y with axisY, of p's filter (its bounds and RoD from p),
// at the coordinate f, w the prefilter width of this axis and wOther the other's (ofxsFilterFelineAxisTaps,
// ofxsFilterFelineTaps): the probes of line if this axis is the major one, else one probe at f, each the
// interpolation's taps merged with the Gaussian g of N; their float weights into k. 0 if there is no tap.
OFXS_GPU_FUNC int
ofxsGPUFelineAxisTaps(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                      int axisY,
                      OfxsGPUFF f,
                      OfxsGPUFF w,
                      OfxsGPUFF wOther,
                      OFXS_GPU_PRIVATE const OfxsGPUFelineLine* line,
                      int N,
                      OFXS_GPU_PRIVATE const OfxsGPUFF* g,
                      OFXS_GPU_PRIVATE OfxsGPUPrefilterAxis* a,
                      OFXS_GPU_PRIVATE float* k)
{
    const int filter = p->filter;
    const int b1 = axisY ? p->bounds.y1 : p->bounds.x1;
    const int b2 = axisY ? p->bounds.y2 : p->bounds.x2;
    const int r1 = axisY ? p->rod.y1 : p->rod.x1;
    const int r2 = axisY ? p->rod.y2 : p->rod.x2;
    const OfxsGPUFF zero = ofxsGPUMakeFF(0.f, 0.f);
    const OfxsGPUFF minusHalf = ofxsGPUMakeFF(-0.5f, 0.f);
    const int R = ofxsGPUFilterRadius(filter);
    const int single = !ofxsGPUFFLess(wOther, w);
    const int np = single ? 1 : line->n;
    const OfxsGPUFF fc = ofxsGPUFelineCoordinate(f);
    const OFXS_GPU_INT64 i1 = ofxsGPUFloorToPixel( ofxsGPUFFAdd( ofxsGPUFFAdd(fc, single ? zero : line->t[0]), minusHalf ) ) - R + 1 - N;
    OFXS_GPU_INT64 n = ofxsGPUFloorToPixel( ofxsGPUFFAdd( ofxsGPUFFAdd(fc, single ? zero : line->t[np - 1]), minusHalf ) ) + R + N - i1 + 1;

    n = (n > OFXS_GPU_FELINE_AXIS_TAPS) ? OFXS_GPU_FELINE_AXIS_TAPS : n;
    a->first = i1;
    a->n = (int)n;
    a->black = 0;
    a->any = 0;
    a->f = zero;
    a->w = zero;
    a->sum = zero;
    if (n <= 0) {
        return 0;
    }
    OfxsGPUFF kf[OFXS_GPU_FELINE_AXIS_TAPS];
    for (int i = 0; i < a->n; ++i) {
        kf[i] = zero;
    }
    for (int q = 0; q < np; ++q) {
        OfxsGPUFF wi[OFXS_GPU_RESAMPLE_MAX_TAPS];
        const OFXS_GPU_INT64 j1 = ofxsGPUFelineInterpTaps( p, filter, ofxsGPUFFAdd(fc, single ? zero : line->t[q]), wi );
        for (int j = 0; j < 2 * R; ++j) {
            const OfxsGPUFF wj = single ? wi[j] : ofxsGPUFFMul(line->w[q], wi[j]);
            const int o = (int)(j1 + j - N - i1); // the first tap of the Gaussian around the interpolation's tap
            for (int m = 0; m <= 2 * N; ++m) {
                if ( (o + m >= 0) && (o + m < a->n) ) {
                    kf[o + m] = ofxsGPUFFAdd( kf[o + m], ofxsGPUFFMul(wj, g[m]) );
                }
            }
        }
    }
    for (int i = 0; i < a->n; ++i) {
        OFXS_GPU_INT64 xs = 0;
        const int in = ofxsGPUPrefilterTapPixel(i1 + i, p->blackOutside, b1, b2, r1, r2, &xs);
        a->black = a->black || !in;
        a->any = a->any || in;
        k[i] = kf[i].hi;
    }

    return 1;
}

// Feline's sums on the limits of the samples (OfxsFilterLimit), in an OfxsGPUExactSum's nan, m and f (its cls unused):
// the value v of the exact evaluation as a limit; a limit's own limit (ofxsFilterPassLimit); s += w x for a limit x;
// and x < y (M first, then the finite part; false with a NaN)
OFXS_GPU_FUNC OfxsGPUExactSum
ofxsGPULimitOf(OfxsGPUFF v)
{
    OfxsGPUExactSum s = ofxsGPUExactSumInit();

    ofxsGPUExactSumAdd(&s, 1.f, v);

    return s;
}

OFXS_GPU_FUNC void
ofxsGPULimitAddScaled(OFXS_GPU_PRIVATE OfxsGPUExactSum* s,
                      float w,
                      OfxsGPUExactSum x)
{
    s->nan = s->nan || x.nan;
    s->m = ofxsGPUFFAdd( s->m, ofxsGPUFFMulF(x.m, w) );
    s->f = ofxsGPUFFAdd( s->f, ofxsGPUFFMulF(x.f, w) );
}

OFXS_GPU_FUNC int
ofxsGPULimitLess(OfxsGPUExactSum x,
                 OfxsGPUExactSum y)
{
    if (x.nan || y.nan) {
        return 0;
    }

    return ofxsGPUExtLess(x.m, y.m) || ( (x.m.hi == y.m.hi) && (x.m.lo == y.m.lo) && ofxsGPUExtLess(x.f, y.f) );
}

// std::max(std::min(f0, f1), std::min(I, std::max(f0, f1))) on limits (ofxsFilterFelineInterpolate's clamp)
OFXS_GPU_FUNC OfxsGPUExactSum
ofxsGPULimitClamp(OfxsGPUExactSum I,
                  OfxsGPUFF f0,
                  OfxsGPUFF f1)
{
    const OfxsGPUExactSum l0 = ofxsGPULimitOf(f0);
    const OfxsGPUExactSum l1 = ofxsGPULimitOf(f1);
    const OfxsGPUExactSum lo = ofxsGPULimitLess(l1, l0) ? l1 : l0;
    const OfxsGPUExactSum hi = ofxsGPULimitLess(l0, l1) ? l1 : l0;
    const OfxsGPUExactSum in = ofxsGPULimitLess(hi, I) ? hi : I;

    return ofxsGPULimitLess(lo, in) ? in : lo;
}

// The taps of a probe along one axis at the coordinate f (ofxsFilterFelineProbeTaps): the 2 R + 2 N pixels from the
// returned one, their weights the interpolation's merged with the Gaussian g (float-float sums, rounded) into k
OFXS_GPU_FUNC OFXS_GPU_INT64
ofxsGPUFelineProbeTaps(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                       int filter,
                       OfxsGPUFF f,
                       int N,
                       OFXS_GPU_PRIVATE const OfxsGPUFF* g,
                       OFXS_GPU_PRIVATE float* k)
{
    const int R = ofxsGPUFilterRadius(filter);
    OfxsGPUFF w[OFXS_GPU_RESAMPLE_MAX_TAPS];
    const OFXS_GPU_INT64 first = ofxsGPUFelineInterpTaps(p, filter, ofxsGPUFelineCoordinate(f), w) - N;

    for (int i = 0; i < 2 * R + 2 * N; ++i) {
        OfxsGPUFF s = ofxsGPUMakeFF(0.f, 0.f);
        const int j1 = (i - 2 * N > 0) ? i - 2 * N : 0;
        const int j2 = (2 * R - 1 < i) ? 2 * R - 1 : i;
        for (int j = j1; j <= j2; ++j) {
            s = ofxsGPUFFAdd( s, ofxsGPUFFMul(w[j], g[i - j]) );
        }
        k[i] = s.hi;
    }

    return first;
}

// Feline's probe at (px, py) with Clamp, channel c (ofxsFilterFelineProbeClamped, on limits): the filter's
// interpolation, clamped, of the source filtered by the Gaussian g, in two passes on the interpolation's 2R x 2R taps
// (each pass its limit), into *out; 0 if it reads no source row. keepNaN: a NaN interpolation stays NaN
// (eFilterClampNegative).
OFXS_GPU_FUNC int
ofxsGPUFelineProbeClamped(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                          OFXS_GPU_GLOBAL const OFXS_GPU_UINT8* src,
                          int filter,
                          OfxsGPUFF px,
                          OfxsGPUFF py,
                          int N,
                          OFXS_GPU_PRIVATE const OfxsGPUFF* g,
                          int keepNaN,
                          int c,
                          OFXS_GPU_PRIVATE OfxsGPUExactSum* out)
{
    const float scale = 0.125f;
    const int R = ofxsGPUFilterRadius(filter);
    const int n = 2 * R;
    OfxsGPUFF wxf[OFXS_GPU_RESAMPLE_MAX_TAPS], wyf[OFXS_GPU_RESAMPLE_MAX_TAPS];
    const OFXS_GPU_INT64 x1 = ofxsGPUFelineInterpTaps(p, filter, ofxsGPUFelineCoordinate(px), wxf);
    const OFXS_GPU_INT64 y1 = ofxsGPUFelineInterpTaps(p, filter, ofxsGPUFelineCoordinate(py), wyf);
    OFXS_GPU_INT64 xs[OFXS_GPU_FELINE_PROBE_TAPS], ys[OFXS_GPU_FELINE_PROBE_TAPS];
    int colIn[OFXS_GPU_FELINE_PROBE_TAPS], rowIn[OFXS_GPU_FELINE_PROBE_TAPS];
    int any = 0;

    for (int i = 0; i < n + 2 * N; ++i) {
        colIn[i] = ofxsGPUPrefilterTapPixel(x1 - N + i, p->blackOutside, p->bounds.x1, p->bounds.x2, p->rod.x1, p->rod.x2, &xs[i]);
        rowIn[i] = ofxsGPUPrefilterTapPixel(y1 - N + i, p->blackOutside, p->bounds.y1, p->bounds.y2, p->rod.y1, p->rod.y2, &ys[i]);
        any = any || rowIn[i];
    }
    if (!any) {
        return 0;
    }
    // H(i, j) = sum_m g(m) S(x1 + i - N + m, y1 + j - N), column by column, then F(i, j) = sum_l g(l) H(i, j + l)
    OfxsGPUFF F[OFXS_GPU_RESAMPLE_MAX_TAPS * OFXS_GPU_RESAMPLE_MAX_TAPS];
    for (int i = 0; i < n; ++i) {
        OfxsGPUFF H[OFXS_GPU_FELINE_PROBE_TAPS];
        for (int j = 0; j < n + 2 * N; ++j) {
            OfxsGPUExactSum h = ofxsGPUExactSumInit();
            if (rowIn[j]) {
                for (int m = 0; m <= 2 * N; ++m) {
                    if (colIn[i + m]) {
                        ofxsGPUExactSumAdd( &h, g[m].hi, ofxsGPUExtOfTap(ofxsGPUFetchSample(&p->srcDesc, src, xs[i + m], ys[j], c), scale) );
                    }
                }
            }
            H[j] = ofxsGPUExactSumLimit(&h);
        }
        for (int j = 0; j < n; ++j) {
            OfxsGPUExactSum s = ofxsGPUExactSumInit();
            for (int l = 0; l <= 2 * N; ++l) {
                if (rowIn[j + l]) {
                    ofxsGPUExactSumAdd(&s, g[l].hi, H[j + l]);
                }
            }
            F[j * n + i] = ofxsGPUExactSumLimit(&s);
        }
    }
    // the interpolation, clamped (ofxsFilterFelineInterpolate): each row to its two nearest values, then the column to
    // its two nearest rows
    OfxsGPUFF rows[OFXS_GPU_RESAMPLE_MAX_TAPS];
    for (int j = 0; j < n; ++j) {
        OfxsGPUExactSum I = ofxsGPUExactSumInit();
        for (int i = 0; i < n; ++i) {
            ofxsGPUExactSumAdd(&I, wxf[i].hi, F[j * n + i]);
        }
        if ( !(keepNaN && I.nan) ) {
            I = ofxsGPULimitClamp(I, F[j * n + R - 1], F[j * n + R]);
        }
        rows[j] = ofxsGPUExactSumLimit(&I);
    }
    OfxsGPUExactSum I = ofxsGPUExactSumInit();
    for (int j = 0; j < n; ++j) {
        ofxsGPUExactSumAdd(&I, wyf[j].hi, rows[j]);
    }
    if ( !(keepNaN && I.nan) ) {
        I = ofxsGPULimitClamp(I, rows[R - 1], rows[R]);
    }
    *out = I;

    return 1;
}

// Feline at the source position f with the derivatives J (ofxsFilterInterpolate2DFeline), the n channels into v:
// Exact (ofxsGPUExact, with the CPU's default clamp mode) for Impulse and Box and where J doesn't scale down; for an
// aligned footprint without Clamp or with a nonnegative kernel, the separable product of the taps along each axis
// (ofxsGPUFelineAxisTaps), summed as Exact's (ofxsGPUPrefilterSum, unclamped); else the probes of the footprint, each
// the filter's interpolation of the source filtered by the Gaussian (ofxsFilterFelineProbesSum), clamped per probe with
// Clamp and a kernel with negative weights (ofxsGPUFelineProbeClamped). The probes are summed on the limits of the
// samples, which are the CPU's double sums where those have no NaN, and its recomputation on the limits where they do.
OFXS_GPU_FUNC void
ofxsGPUFeline(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
              OFXS_GPU_PRIVATE const OfxsGPUTransformMatrix* m,
              OFXS_GPU_GLOBAL const OFXS_GPU_UINT8* src,
              int x,
              int y,
              OfxsGPUFF fx,
              OfxsGPUFF fy,
              OFXS_GPU_PRIVATE const OfxsGPUFF* J,
              int jcase,
              int n,
              OFXS_GPU_PRIVATE float* v)
{
    const float scale = 0.125f;
    const int filter = p->filter;
    OfxsGPUFelineFootprint fp = OFXS_GPU_ZERO;

    if ( (ofxsGPUFilterRadius(filter) == 0) || !ofxsGPUFelineFootprintOf(filter, J, &fp) ) {
        ofxsGPUExact(p, m, src, x, y, fx, fy, J, jcase, 1, n, v);

        return;
    }
    const int clampProbes = p->deringing && ofxsGPUFilterUsesClamp(filter);
    OfxsGPUFF g[2 * OFXS_GPU_FELINE_MAX_N + 1];
    const int N = ofxsGPUFelineGauss(fp.line.variance, g);
    if (fp.aligned && !clampProbes) {
        const OfxsGPUFF wx = ofxsGPUFFSqrt( ofxsGPUNorm2(J[0], J[1]) );
        const OfxsGPUFF wy = ofxsGPUFFSqrt( ofxsGPUNorm2(J[2], J[3]) );
        OfxsGPUPrefilterAxis tx = OFXS_GPU_ZERO, ty = OFXS_GPU_ZERO;
        float kx[OFXS_GPU_FELINE_AXIS_TAPS], ky[OFXS_GPU_FELINE_AXIS_TAPS];
        if ( !ofxsGPUFelineAxisTaps(p, 0, fx, wx, wy, &fp.line, N, g, &tx, kx) ||
             !ofxsGPUFelineAxisTaps(p, 1, fy, wy, wx, &fp.line, N, g, &ty, ky) ) {
            ofxsGPUExact(p, m, src, x, y, fx, fy, J, jcase, 1, n, v);

            return;
        }
        ofxsGPUPrefilterSum(p, src, &tx, &ty, kx, ky, 0, 1, n, v);

        return;
    }
    const int R = ofxsGPUFilterRadius(filter);
    OfxsGPUExactSum acc[4];
    for (int c = 0; c < n; ++c) {
        acc[c] = ofxsGPUExactSumInit();
    }
    for (int q = 0; q < fp.line.n; ++q) {
        const OfxsGPUFF px = ofxsGPUFFAdd( fx, ofxsGPUFFMul(fp.line.t[q], fp.ux) );
        const OfxsGPUFF py = ofxsGPUFFAdd( fy, ofxsGPUFFMul(fp.line.t[q], fp.uy) );
        const float wq = fp.line.w[q].hi;
        if (clampProbes) {
            for (int c = 0; c < n; ++c) {
                OfxsGPUExactSum pv = ofxsGPUExactSumInit();
                if ( ofxsGPUFelineProbeClamped(p, src, filter, px, py, N, g, !p->clampRange, c, &pv) ) {
                    ofxsGPULimitAddScaled(&acc[c], wq, pv);
                }
            }
            continue;
        }
        // sum_j ky[j] (sum_i kx[i] S(i, j)), each row its limit (ofxsFilterFelineProbesSum), a black tap a zero sample
        float kx[OFXS_GPU_FELINE_PROBE_TAPS], ky[OFXS_GPU_FELINE_PROBE_TAPS];
        const OFXS_GPU_INT64 x0 = ofxsGPUFelineProbeTaps(p, filter, px, N, g, kx);
        const OFXS_GPU_INT64 y0 = ofxsGPUFelineProbeTaps(p, filter, py, N, g, ky);
        OfxsGPUExactSum col[4];
        for (int c = 0; c < n; ++c) {
            col[c] = ofxsGPUExactSumInit();
        }
        for (int j = 0; j < 2 * R + 2 * N; ++j) {
            OFXS_GPU_INT64 ys = 0;
            if ( !ofxsGPUPrefilterTapPixel(y0 + j, p->blackOutside, p->bounds.y1, p->bounds.y2, p->rod.y1, p->rod.y2, &ys) ) {
                continue;
            }
            OfxsGPUExactSum row[4];
            for (int c = 0; c < n; ++c) {
                row[c] = ofxsGPUExactSumInit();
            }
            for (int i = 0; i < 2 * R + 2 * N; ++i) {
                OFXS_GPU_INT64 xs = 0;
                if ( !ofxsGPUPrefilterTapPixel(x0 + i, p->blackOutside, p->bounds.x1, p->bounds.x2, p->rod.x1, p->rod.x2, &xs) ) {
                    continue;
                }
                for (int c = 0; c < n; ++c) {
                    ofxsGPUExactSumAdd( &row[c], kx[i], ofxsGPUExtOfTap(ofxsGPUFetchSample(&p->srcDesc, src, xs, ys, c), scale) );
                }
            }
            for (int c = 0; c < n; ++c) {
                ofxsGPUExactSumAdd( &col[c], ky[j], ofxsGPUExactSumLimit(&row[c]) );
            }
        }
        for (int c = 0; c < n; ++c) {
            ofxsGPULimitAddScaled(&acc[c], wq, col[c]);
        }
    }
    for (int c = 0; c < n; ++c) {
        v[c] = ofxsGPUExtToFloat(ofxsGPUExactSumLimit(&acc[c]), 8.f);
    }
}

// The per-pixel downscale paths (p->downscale) at the output pixel (x, y) (transform3x3InterpolateRowOf): the source
// position f, the derivatives J and their case jcase (ofxsGPUKeepJacobian). With Black Outside's antialiased edge
// (edgeCut), and always with Rows, the derivatives are kept outside the source; where the edge doesn't cover the pixel,
// it is black where J scales down, else it gets the plain filter (J recomputed with the source's bounds) or, with Rows,
// its own filter with J. 0 where the pixel is black (behind the camera, or beyond the edge).
OFXS_GPU_FUNC int
ofxsGPUDownscaleSetup(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                      OFXS_GPU_PRIVATE const OfxsGPUTransformMatrix* m,
                      int x,
                      int y,
                      OFXS_GPU_PRIVATE OfxsGPUFF* fx,
                      OFXS_GPU_PRIVATE OfxsGPUFF* fy,
                      OFXS_GPU_PRIVATE OfxsGPUFF* J,
                      OFXS_GPU_PRIVATE int* jcase)
{
    OfxsGPUFF t[3];

    if ( !ofxsGPUSourcePosition(m, x - p->origin[0], y - p->origin[1], fx, fy, t) ) {
        return 0;
    }
    ofxsGPUJacobian(m, t, *fx, *fy, J);
    const int rows = (p->downscale == OFXS_GPU_DOWNSCALE_ROWS);
    const OFXS_GPU_INT64 lo = -2147483647 - 1, hi = 2147483647; // kOfxsFilterAnywhere
    *jcase = (m->edgeCut || rows) ? ofxsGPUKeepJacobian(*fx, *fy, lo, lo, hi, hi, 0, J) :
             ofxsGPUKeepJacobian(*fx, *fy, p->bounds.x1, p->bounds.y1, p->bounds.x2, p->bounds.y2, p->blackOutside, J);
    if ( m->edgeCut && !ofxsGPUEdgeCovers(p, m, x, y, *fx, *fy, J) ) {
        if ( p->edgeGrows && ofxsGPUScalesDown(p, J) ) {
            return 0;
        }
        if (!rows) {
            ofxsGPUJacobian(m, t, *fx, *fy, J);
            *jcase = ofxsGPUKeepJacobian(*fx, *fy, p->bounds.x1, p->bounds.y1, p->bounds.x2, p->bounds.y2, p->blackOutside, J);
        }
    }

    return 1;
}

// the n channels v of the output pixel (x, y), after clipNegative
OFXS_GPU_FUNC void
ofxsGPUDownscaleStore(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                      OFXS_GPU_GLOBAL OFXS_GPU_UINT8* dst,
                      int x,
                      int y,
                      OFXS_GPU_PRIVATE const float* v)
{
    const float dstMax = ofxsGPUMaxValue(p->dstDesc.depth);

    for (int c = 0; c < p->dstDesc.nComponents; ++c) {
        float w = v[c];
        if ( p->clipNegative && (w < 0.f) ) {
            w = 0.f;
        }
        ofxsGPUStore(&p->dstDesc, dst, x, y, c, w * dstMax);
    }
}

// The kernels of the per-pixel downscale paths (ofxsGPUDownscaleSetup, then the path, then clipNegative), as
// transform3x3InterpolateRow renders them. buffers: 1 src, 2 dst (with src's components), and for Rows 3 the filter's
// table. ofxsGPUTransformSuper: Downscale Filtering Supersampling (ofxsFilterInterpolate2DSuper with Box's corners);
// ofxsGPUTransformExact: Exact (ofxsFilterInterpolate2DPrefilter); ofxsGPUTransformFeline: Feline per pixel
// (ofxsFilterInterpolate2DFeline); ofxsGPUTransformRows: Rows per pixel (ofxsFilterInterpolate2DRows), Box
// supersampled. p->downscale says which, for the edge.
OFXS_GPU_KERNEL(ofxsGPUTransformSuper)(OFXS_GPU_ARG_PARAMS(OfxsGPUTransformParams, p),
                                       OFXS_GPU_ARG_BUFFER(const OFXS_GPU_UINT8, src, 1),
                                       OFXS_GPU_ARG_BUFFER(OFXS_GPU_UINT8, dst, 2) OFXS_GPU_KERNEL_IDS)
{
    const int x = p->win.x1 + OFXS_GPU_ID_X;
    const int y = p->win.y1 + OFXS_GPU_ID_Y;

    if ( (x >= p->win.x2) || (y >= p->win.y2) ) {
        return;
    }
    const OfxsGPUTransformMatrix mat = p->m; // the transform, in private memory for the device functions
    OFXS_GPU_PRIVATE const OfxsGPUTransformMatrix* m = &mat;
    float v[4] = { 0.f, 0.f, 0.f, 0.f };
    OfxsGPUFF fx = OFXS_GPU_ZERO, fy = OFXS_GPU_ZERO, J[4] = OFXS_GPU_ZERO;
    int jcase = 0;
    if ( ofxsGPUDownscaleSetup(p, m, x, y, &fx, &fy, J, &jcase) ) {
        ofxsGPUSuper(p, m, src, x, y, fx, fy, J, jcase, p->dstDesc.nComponents, v, 0);
    }
    ofxsGPUDownscaleStore(p, dst, x, y, v);
}

OFXS_GPU_KERNEL(ofxsGPUTransformExact)(OFXS_GPU_ARG_PARAMS(OfxsGPUTransformParams, p),
                                       OFXS_GPU_ARG_BUFFER(const OFXS_GPU_UINT8, src, 1),
                                       OFXS_GPU_ARG_BUFFER(OFXS_GPU_UINT8, dst, 2) OFXS_GPU_KERNEL_IDS)
{
    const int x = p->win.x1 + OFXS_GPU_ID_X;
    const int y = p->win.y1 + OFXS_GPU_ID_Y;

    if ( (x >= p->win.x2) || (y >= p->win.y2) ) {
        return;
    }
    const OfxsGPUTransformMatrix mat = p->m; // the transform, in private memory for the device functions
    OFXS_GPU_PRIVATE const OfxsGPUTransformMatrix* m = &mat;
    float v[4] = { 0.f, 0.f, 0.f, 0.f };
    OfxsGPUFF fx = OFXS_GPU_ZERO, fy = OFXS_GPU_ZERO, J[4] = OFXS_GPU_ZERO;
    int jcase = 0;
    if ( ofxsGPUDownscaleSetup(p, m, x, y, &fx, &fy, J, &jcase) ) {
        ofxsGPUExact(p, m, src, x, y, fx, fy, J, jcase, p->clampRange, p->dstDesc.nComponents, v);
    }
    ofxsGPUDownscaleStore(p, dst, x, y, v);
}

OFXS_GPU_KERNEL(ofxsGPUTransformFeline)(OFXS_GPU_ARG_PARAMS(OfxsGPUTransformParams, p),
                                        OFXS_GPU_ARG_BUFFER(const OFXS_GPU_UINT8, src, 1),
                                        OFXS_GPU_ARG_BUFFER(OFXS_GPU_UINT8, dst, 2) OFXS_GPU_KERNEL_IDS)
{
    const int x = p->win.x1 + OFXS_GPU_ID_X;
    const int y = p->win.y1 + OFXS_GPU_ID_Y;

    if ( (x >= p->win.x2) || (y >= p->win.y2) ) {
        return;
    }
    const OfxsGPUTransformMatrix mat = p->m; // the transform, in private memory for the device functions
    OFXS_GPU_PRIVATE const OfxsGPUTransformMatrix* m = &mat;
    float v[4] = { 0.f, 0.f, 0.f, 0.f };
    OfxsGPUFF fx = OFXS_GPU_ZERO, fy = OFXS_GPU_ZERO, J[4] = OFXS_GPU_ZERO;
    int jcase = 0;
    if ( ofxsGPUDownscaleSetup(p, m, x, y, &fx, &fy, J, &jcase) ) {
        ofxsGPUFeline(p, m, src, x, y, fx, fy, J, jcase, p->dstDesc.nComponents, v);
    }
    ofxsGPUDownscaleStore(p, dst, x, y, v);
}

OFXS_GPU_KERNEL(ofxsGPUTransformRows)(OFXS_GPU_ARG_PARAMS(OfxsGPUTransformParams, p),
                                      OFXS_GPU_ARG_BUFFER(const OFXS_GPU_UINT8, src, 1),
                                      OFXS_GPU_ARG_BUFFER(OFXS_GPU_UINT8, dst, 2),
                                      OFXS_GPU_ARG_BUFFER(const float, table, 3) OFXS_GPU_KERNEL_IDS)
{
    const int x = p->win.x1 + OFXS_GPU_ID_X;
    const int y = p->win.y1 + OFXS_GPU_ID_Y;

    if ( (x >= p->win.x2) || (y >= p->win.y2) ) {
        return;
    }
    const OfxsGPUTransformMatrix mat = p->m; // the transform, in private memory for the device functions
    OFXS_GPU_PRIVATE const OfxsGPUTransformMatrix* m = &mat;
    float v[4] = { 0.f, 0.f, 0.f, 0.f };
    OfxsGPUFF fx = OFXS_GPU_ZERO, fy = OFXS_GPU_ZERO, J[4] = OFXS_GPU_ZERO;
    int jcase = 0;
    if ( ofxsGPUDownscaleSetup(p, m, x, y, &fx, &fy, J, &jcase) ) {
        if (p->filter == OFXS_GPU_FILTER_BOX) {
            ofxsGPUSuper(p, m, src, x, y, fx, fy, J, jcase, p->dstDesc.nComponents, v, 0);
        } else {
            ofxsGPURows(p, src, table, fx, fy, J, p->dstDesc.nComponents, v);
        }
    }
    ofxsGPUDownscaleStore(p, dst, x, y, v);
}

#endif // openfx_supportext_gpu_ofxsGPUResample_h
