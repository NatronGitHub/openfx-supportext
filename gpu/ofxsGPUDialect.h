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
 * The GPU kernel dialect (doc/gpu-layer.md, Section 3): one kernel source compiles as OpenCL C 1.2, as MSL 3.0 and
 * as C++17 to C++23, with the macros of the compatibility header that the backend macro selects (exactly one of
 * OFXS_GPU_BACKEND_OPENCL, OFXS_GPU_BACKEND_METAL, OFXS_GPU_BACKEND_CPP, OFXS_GPU_BACKEND_CUDA, OFXS_GPU_BACKEND_HIP
 * and OFXS_GPU_BACKEND_SYCL), and the helpers below, which are the same on every backend (Section 3.3):
 * - comparison-based min, max and clamps, which give the results of std::min, std::max and ofxsNonFinite.h's clamps,
 *   NaN included (the built-in min, max, fmin, fmax and clamp differ on NaN, and are not used);
 * - float-float arithmetic: a value h + l of two floats, from error-free products (fma) and sums;
 * - the summation accumulator OfxsGPUSum of the filters (Section 8.2).
 * The float-float helpers are independent of contraction: every product that feeds a sum is an explicit fma, which
 * no compiler contracts further, and the other steps are sums, which contraction leaves alone.
 * The language subset (Section 3.1): C99 statements, typedef'd structs, int, unsigned int, float and the dialect's
 * integer types, decimal float literals with the f suffix only; no templates, references, overloading, double, bool
 * in arguments or blocks, vector types, atomics, barriers, local memory or sub-group operations; and, for SYCL, no
 * function-local static variables and no program-scope variables but the read-only tables of OFXS_GPU_TABLE.
 * Section 3.5 says how later kernels will use local memory, barriers and sub-groups.
 */

#ifndef openfx_supportext_gpu_ofxsGPUDialect_h
#define openfx_supportext_gpu_ofxsGPUDialect_h

#if (defined(OFXS_GPU_BACKEND_OPENCL) + defined(OFXS_GPU_BACKEND_METAL) + defined(OFXS_GPU_BACKEND_CPP) + \
     defined(OFXS_GPU_BACKEND_CUDA) + defined(OFXS_GPU_BACKEND_HIP) + defined(OFXS_GPU_BACKEND_SYCL)) != 1
#error "ofxsGPUDialect.h: define exactly one of OFXS_GPU_BACKEND_OPENCL, OFXS_GPU_BACKEND_METAL, OFXS_GPU_BACKEND_CPP, OFXS_GPU_BACKEND_CUDA, OFXS_GPU_BACKEND_HIP and OFXS_GPU_BACKEND_SYCL"
#endif

#if defined(OFXS_GPU_BACKEND_OPENCL)
#include "ofxsGPUCompatOpenCL.h"
#elif defined(OFXS_GPU_BACKEND_METAL)
#include "ofxsGPUCompatMetal.h"
#elif defined(OFXS_GPU_BACKEND_CPP)
#include "ofxsGPUCompatCPP.h"
#elif defined(OFXS_GPU_BACKEND_CUDA)
#include "ofxsGPUCompatCUDA.h"
#elif defined(OFXS_GPU_BACKEND_HIP)
#include "ofxsGPUCompatHIP.h"
#elif defined(OFXS_GPU_BACKEND_SYCL)
#include "ofxsGPUCompatSYCL.h"
#endif

// A loop over the n components of a pixel (n <= 4), OFXS_GPU_FOR_COMPONENTS(c, n) { ... }, to the constant 4 with a test:
// the compiler can unroll it, and keep the private arrays that c indexes in registers instead of the stack's memory.
// Use it where a small loop indexes a private array by c. In a larger loop, measure it first: it can cost time.
#define OFXS_GPU_FOR_COMPONENTS(c, n) for (int c = 0; c < 4; ++c) if ( c < (n) )

// std::min(a, b), NaN included: std::min(NaN, 1) is NaN, std::min(1, NaN) is 1
OFXS_GPU_FUNC float
ofxsGPUMinF(float a,
            float b)
{
    return (b < a) ? b : a;
}

// std::max(a, b), NaN included: std::max(0, NaN) is 0, std::max(NaN, 0) is NaN
OFXS_GPU_FUNC float
ofxsGPUMaxF(float a,
            float b)
{
    return (a < b) ? b : a;
}

// clampToUnit (ofxsNonFinite.h): [0, 1], NaN gives 0
OFXS_GPU_FUNC float
ofxsGPUClampToUnit(float v)
{
    return (v >= 0.f) ? ( (v < 1.f) ? v : 1.f ) : 0.f;
}

// clampToFloatRange (ofxsNonFinite.h): +-inf gives +-FLT_MAX, NaN gives 0
OFXS_GPU_FUNC float
ofxsGPUClampToFloatRange(float v)
{
    return (v > -OFXS_GPU_FLT_MAX) ? ( (v < OFXS_GPU_FLT_MAX) ? v : OFXS_GPU_FLT_MAX )
                                   : ( (v < 0.f) ? -OFXS_GPU_FLT_MAX : 0.f );
}

OFXS_GPU_FUNC int
ofxsGPUMinI(int a,
            int b)
{
    return (b < a) ? b : a;
}

OFXS_GPU_FUNC int
ofxsGPUMaxI(int a,
            int b)
{
    return (a < b) ? b : a;
}

OFXS_GPU_FUNC int
ofxsGPUClampI(int v,
              int lo,
              int hi)
{
    return ofxsGPUMaxI( lo, ofxsGPUMinI(v, hi) );
}

OFXS_GPU_FUNC OFXS_GPU_INT64
ofxsGPUMinI64(OFXS_GPU_INT64 a,
              OFXS_GPU_INT64 b)
{
    return (b < a) ? b : a;
}

OFXS_GPU_FUNC OFXS_GPU_INT64
ofxsGPUMaxI64(OFXS_GPU_INT64 a,
              OFXS_GPU_INT64 b)
{
    return (a < b) ? b : a;
}

OFXS_GPU_FUNC OFXS_GPU_INT64
ofxsGPUClampI64(OFXS_GPU_INT64 v,
                OFXS_GPU_INT64 lo,
                OFXS_GPU_INT64 hi)
{
    return ofxsGPUMaxI64( lo, ofxsGPUMinI64(v, hi) );
}

// A float-float value: the exact sum hi + lo, with |lo| at most half an ulp of hi (about 48 significant bits)
typedef struct OfxsGPUFF
{
    float hi;
    float lo;
} OfxsGPUFF;

OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUMakeFF(float hi,
              float lo)
{
    OfxsGPUFF r;

    r.hi = hi;
    r.lo = lo;

    return r;
}

// a * b as hi + lo, exactly where nothing overflows or underflows (Muller et al. 2018, 4.4: the product with an FMA).
// The rounded product is an fma with a zero addend, not a * b: a compiler that contracts across statements (GCC's
// default -ffp-contract=fast, nvcc's --fmad=true) would fuse a * b into the addition that the caller makes of h,
// and h would no longer be the rounded product of which l is the error. An fma is never contracted, and without
// fast math a compiler can't turn fma(a, b, +0) back into a * b, since they differ for a product of -0 (which gives
// +0 here, and which no caller distinguishes: the sums start from +0)
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUTwoProd(float a,
               float b)
{
    const float h = fma(a, b, 0.f);
    const float l = fma(a, b, -h);

    return ofxsGPUMakeFF(h, l);
}

// a + b as s + e, exactly (Knuth's 2Sum, Muller et al. 2018, 4.3: six operations, no ordering of a and b)
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUTwoSum(float a,
              float b)
{
    const float s = a + b;
    const float bb = s - a;
    const float ab = s - bb;
    const float db = b - bb;
    const float da = a - ab;
    const float e = da + db;

    return ofxsGPUMakeFF(s, e);
}

// a + b as s + e where a is 0 or |a| >= |b| (Fast2Sum, Muller et al. 2018, 4.3)
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUFastTwoSum(float a,
                  float b)
{
    const float s = a + b;
    const float z = s - a;
    const float e = b - z;

    return ofxsGPUMakeFF(s, e);
}

// x + y, the accurate double-word addition (Joldes, Muller and Popescu 2017, Algorithm 6 and Theorem 3.1): relative
// error at most 3u^2 / (1 - 4u) < 3u^2 + 13u^3, u = 2^-24, whatever the signs (proven formally by Muller and Rideau
// 2022, who also show that the bound is asymptotically optimal, Property 2.2)
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUFFAdd(OfxsGPUFF x,
             OfxsGPUFF y)
{
    const OfxsGPUFF s = ofxsGPUTwoSum(x.hi, y.hi);
    const OfxsGPUFF t = ofxsGPUTwoSum(x.lo, y.lo);
    const float c = s.lo + t.hi;
    const OfxsGPUFF v = ofxsGPUFastTwoSum(s.hi, c);
    const float w = t.lo + v.lo;

    return ofxsGPUFastTwoSum(v.hi, w);
}

// x + a * b, the product error-free
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUFFAddProd(OfxsGPUFF x,
                 float a,
                 float b)
{
    return ofxsGPUFFAdd( x, ofxsGPUTwoProd(a, b) );
}

// hi + lo rounded once to float
OFXS_GPU_FUNC float
ofxsGPUFFToFloat(OfxsGPUFF x)
{
    return x.hi + x.lo;
}

OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUFFNeg(OfxsGPUFF x)
{
    return ofxsGPUMakeFF(-x.hi, -x.lo);
}

// k h, for a float k and a float-float h: k h.hi exactly (ofxsGPUTwoProd), plus k h.lo and the product's error
// rounded once, renormalized (DWTimesFP3, Joldes, Muller and Popescu 2017, Algorithm 9 and Theorem 4.3); its error
// is at most u |k h.lo + e| <= 2u^2 |k h| (h normalized, e the product's error)
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUFFMulF(OfxsGPUFF h,
              float k)
{
    const OfxsGPUFF p = ofxsGPUTwoProd(k, h.hi);
    const float t = fma(k, h.lo, p.lo);

    return ofxsGPUFastTwoSum(p.hi, t);
}

// x + k h, for a float k and a float-float h: ofxsGPUFFMulF, then the accurate double-word addition
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUFFAddScaled(OfxsGPUFF x,
                   float k,
                   OfxsGPUFF h)
{
    return ofxsGPUFFAdd( x, ofxsGPUFFMulF(h, k) );
}

// x y for float-float x and y: the exact product of the high parts plus the cross terms, renormalized (the
// double-word product DWTimesDW3 of Joldes, Muller and Popescu 2017, Algorithm 12 and Theorem 5.4: relative error
// below 5u^2; Muller and Rideau 2022, Theorem 2.9, correct that proof and lower the bound to
// (4u^2 + u^3/2)/(1 + u)^2 < 4u^2 for p >= 5)
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUFFMul(OfxsGPUFF x,
             OfxsGPUFF y)
{
    const OfxsGPUFF c = ofxsGPUTwoProd(x.hi, y.hi);
    const float tl0 = x.lo * y.lo;
    const float tl1 = fma(x.hi, y.lo, tl0);
    const float cl2 = fma(x.lo, y.hi, tl1);
    const float cl3 = c.lo + cl2;

    return ofxsGPUFastTwoSum(c.hi, cl3);
}

// x / y in float-float, by two correction steps (an extension of DWDivDW2, Joldes, Muller and Popescu 2017,
// Algorithm 17, with a double-word remainder and a second correction step; doc/gpu-filters.md, Section 3.1):
// q1 = x.hi / y.hi; the remainder r1 = x - q1 y (the product by ofxsGPUFFMulF, the difference accurate),
// q2 = r1.hi / y.hi; the high part of the second remainder r1 - q2 y, whose high parts cancel exactly (Sterbenz's
// lemma), q3 = r2 / y.hi; then (q1 + q2) + q3. For normalized x and y (|lo| <= u |hi|), without overflow and without
// subnormal intermediates, the relative error is at most 3u^2 + 79u^3, u = 2^-24 (the proof is in Section 3.1).
// A non-finite float quotient is returned as is
OFXS_GPU_FUNC OfxsGPUFF
ofxsGPUFFDiv(OfxsGPUFF x,
             OfxsGPUFF y)
{
    const float q1 = x.hi / y.hi;
    if ( !isfinite(q1) ) {
        return ofxsGPUMakeFF(q1, 0.f);
    }
    const OfxsGPUFF r1 = ofxsGPUFFAdd( x, ofxsGPUFFNeg( ofxsGPUFFMulF(y, q1) ) );
    const float q2 = r1.hi / y.hi;
    const OfxsGPUFF p2 = ofxsGPUFFMulF(y, q2);
    const float r2 = (r1.hi - p2.hi) + (r1.lo - p2.lo);
    const float q3 = r2 / y.hi;
    // (q1 + q2) + q3: q3 added to the low part, then renormalized
    const OfxsGPUFF s = ofxsGPUFastTwoSum(q1, q2);
    const OfxsGPUFF a = ofxsGPUTwoSum(s.hi, q3);

    return ofxsGPUFastTwoSum(a.hi, s.lo + a.lo);
}

// floor(x) of a float-float x, as a float: floor(hi), less 1 where hi is an integer and lo < 0 (x is then just below
// it); x.hi is finite
OFXS_GPU_FUNC float
ofxsGPUFFFloor(OfxsGPUFF x)
{
    const float f = floor(x.hi);

    return ( (f == x.hi) && (x.lo < 0.f) ) ? f - 1.f : f;
}

// The weighted sum of the filters (doc/gpu-layer.md, Section 8.2), in one pass over the taps: NaN if a tap is NaN;
// else +-inf by the sign of the limit coefficient m of the infinite taps (the sum of their weights times their
// signs), where it is not 0; else the finite part f. The weights are scaled by 2^-s on the host (sum |w| <= 1), so
// that no partial sum overflows; the result is multiplied back by the exact power of two scaleUp = 2^s.
typedef struct OfxsGPUSum
{
    int nanFlag; // 1 once a NaN tap was added
    OfxsGPUFF m; // the limit coefficient of the infinite taps
    OfxsGPUFF f; // the finite part
} OfxsGPUSum;

OFXS_GPU_FUNC OfxsGPUSum
ofxsGPUSumInit(void)
{
    OfxsGPUSum s;

    s.nanFlag = 0;
    s.m = ofxsGPUMakeFF(0.f, 0.f);
    s.f = ofxsGPUMakeFF(0.f, 0.f);

    return s;
}

// adds w v, for the scaled weight w (a float-float value) and the tap v
OFXS_GPU_FUNC void
ofxsGPUSumAdd(OFXS_GPU_PRIVATE OfxsGPUSum* s,
              OfxsGPUFF w,
              float v)
{
    if ( isnan(v) ) {
        s->nanFlag = 1;
    } else if ( isinf(v) ) {
        const OfxsGPUFF sw = (v > 0.f) ? w : ofxsGPUMakeFF(-w.hi, -w.lo);
        s->m = ofxsGPUFFAdd(s->m, sw);
    } else {
        // w v = hi v + lo v: hi v exactly, and lo v + the error of hi v rounded once, then renormalized
        const OfxsGPUFF p = ofxsGPUTwoProd(w.hi, v);
        const float t = fma(w.lo, v, p.lo);
        s->f = ofxsGPUFFAdd( s->f, ofxsGPUTwoSum(p.hi, t) );
    }
}

// the result of the sum, times the exact power of two scaleUp
OFXS_GPU_FUNC float
ofxsGPUSumResult(OFXS_GPU_PRIVATE const OfxsGPUSum* s,
                 float scaleUp)
{
    if (s->nanFlag) {
        return OFXS_GPU_NAN;
    }
    if (s->m.hi > 0.f) {
        return OFXS_GPU_INFINITY;
    }
    if (s->m.hi < 0.f) {
        return -OFXS_GPU_INFINITY;
    }
    const float f = ofxsGPUFFToFloat(s->f);

    return f * scaleUp;
}

#endif // openfx_supportext_gpu_ofxsGPUDialect_h
