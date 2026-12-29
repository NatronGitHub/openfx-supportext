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
 * The kernels of Transform3x3's GPU render (doc/gpu-filters.md, Section 8), in the kernel dialect, besides the
 * per-pixel paths of ofxsGPUResample.h:
 * - ofxsGPUTransformMotionBlur, the motion blur's adaptive sampling of the shutter (renderRowsMotionBlur, Section
 *   8.2), in batches of samples across launches (Section 7.3);
 * - ofxsGPUTransformPixelMap, the copy of a pixel map (renderPixelCopy): integer translations, quarter turns and
 *   flips, and the pass-through.
 */

#ifndef openfx_supportext_gpu_ofxsGPUTransform3x3_h
#define openfx_supportext_gpu_ofxsGPUTransform3x3_h

#include "ofxsGPUResample.h"

// the classes of a channel's samples, bits of the state (5 per channel)
#define OFXS_GPU_MB_PLAIN_NAN 1 // a plain sample was NaN
#define OFXS_GPU_MB_PLAIN_POS 2 // a plain sample was +inf
#define OFXS_GPU_MB_PLAIN_NEG 4 // a plain sample was -inf
#define OFXS_GPU_MB_LIMIT_NAN 8 // a sample's limit was NaN (OfxsGPUSum::nanFlag of the limits' sum)
#define OFXS_GPU_MB_INF_SQUARE 16 // a finite sample's square, rounded to float, was infinite
#define OFXS_GPU_MB_SCALE 0.000244140625f // 2^-12: the sums' scale, so that 4096 samples of FLT_MAX don't overflow

// Transform3x3Processor::hash
OFXS_GPU_FUNC unsigned int
ofxsGPUMotionBlurHash(unsigned int a)
{
    a = (a ^ 61u) ^ (a >> 16);
    a = a + (a << 3);
    a = a ^ (a >> 4);
    a = a * 0x27d4eb2du;
    a = a ^ (a >> 15);

    return a;
}

// the bits of seed reversed: the base-2 van der Corput value of seed times 2^32 (ofxsTransform3x3VanDerCorput2)
OFXS_GPU_FUNC unsigned int
ofxsGPUMotionBlurReverse(unsigned int s)
{
    s = ( (s >> 1) & 0x55555555u ) | ( (s & 0x55555555u) << 1 );
    s = ( (s >> 2) & 0x33333333u ) | ( (s & 0x33333333u) << 2 );
    s = ( (s >> 4) & 0x0F0F0F0Fu ) | ( (s & 0x0F0F0F0Fu) << 4 );
    s = ( (s >> 8) & 0x00FF00FFu ) | ( (s & 0x00FF00FFu) << 8 );

    return (s >> 16) | (s << 16);
}

// The transform of sample k of seed s among N, as the CPU computes it in double, exactly (Section 8.2): for the first
// N_min samples floor((k + r 2^-32) N / N_min), then floor(r 2^-32 N), for the reversed seed r
OFXS_GPU_FUNC int
ofxsGPUMotionBlurIndex(int k,
                       unsigned int s,
                       int N,
                       int minIt)
{
    const OFXS_GPU_INT64 r = (OFXS_GPU_INT64)ofxsGPUMotionBlurReverse(s);

    if (k < minIt) {
        const OFXS_GPU_INT64 num = ( ( (OFXS_GPU_INT64)k << 32 ) + r ) * (OFXS_GPU_INT64)N;

        return (int)( num / ( (OFXS_GPU_INT64)minIt << 32 ) );
    }

    return (int)( (r * (OFXS_GPU_INT64)N) >> 32 );
}

// One sample of the output pixel (x, y) with the transform m, the n channels into v (normalized), by the motion blur's
// path (transform3x3InterpolateRow per pixel, without the clip of the negative values, which the output takes)
OFXS_GPU_FUNC void
ofxsGPUMotionBlurSample(OFXS_GPU_CONSTANT const OfxsGPUTransformParams* p,
                        OFXS_GPU_PRIVATE const OfxsGPUTransformMatrix* m,
                        OFXS_GPU_GLOBAL const OFXS_GPU_UINT8* src,
                        int path,
                        int plain,
                        int x,
                        int y,
                        int n,
                        OFXS_GPU_PRIVATE float* v)
{
    for (int c = 0; c < 4; ++c) {
        v[c] = 0.f;
    }
    if (path == OFXS_GPU_DOWNSCALE_NONE) {
        OfxsGPUFF fx;
        OfxsGPUFF fy;
        OfxsGPUFF t[3];
        if ( ofxsGPUSourcePosition(m, x - p->origin[0], y - p->origin[1], &fx, &fy, t) ) {
            const OfxsGPUFootprint fp = ofxsGPUFootprintOf(p, p->filter, fx, fy);
            for (int c = 0; c < n; ++c) {
                v[c] = ofxsGPUInterpolateAs(p, src, p->filter, &fp, c, plain);
            }
        }

        return;
    }
    OfxsGPUFF fx = OFXS_GPU_ZERO, fy = OFXS_GPU_ZERO, J[4] = OFXS_GPU_ZERO;
    int jcase = 0;
    if ( !ofxsGPUDownscaleSetup(p, m, x, y, &fx, &fy, J, &jcase) ) {
        return;
    }
    if (path == OFXS_GPU_DOWNSCALE_EXACT) {
        ofxsGPUExact(p, m, src, x, y, fx, fy, J, jcase, p->clampRange, n, v);
    } else if (path == OFXS_GPU_DOWNSCALE_FELINE) {
        ofxsGPUFeline(p, m, src, x, y, fx, fy, J, jcase, n, v);
    } else {
        ofxsGPUSuper(p, m, src, x, y, fx, fy, J, jcase, n, v, plain);
    }
}

// The motion blur of the output pixels (renderRowsMotionBlur without weights), one batch of at most p->batch samples
// per pixel. buffers: 1 src, 2 dst (t.dstDesc, written by the last launch), 3 the N transforms, 4 the state: plane k
// (OFXS_GPU_MB_*) of the pixel (x, y) at k statePlane + ((y - stateY) stateStride + x - stateX) 4. A pixel is done when
// its count reaches the target and the check of the variance doesn't raise it; the later launches skip it.
OFXS_GPU_KERNEL(ofxsGPUTransformMotionBlur)(OFXS_GPU_ARG_PARAMS(OfxsGPUMotionBlurParams, p),
                                            OFXS_GPU_ARG_BUFFER(const OFXS_GPU_UINT8, src, 1),
                                            OFXS_GPU_ARG_BUFFER(OFXS_GPU_UINT8, dst, 2),
                                            OFXS_GPU_ARG_BUFFER(const OfxsGPUTransformMatrix, table, 3),
                                            OFXS_GPU_ARG_BUFFER(float, st, 4) OFXS_GPU_KERNEL_IDS)
{
    const int x = p->win.x1 + OFXS_GPU_ID_X;
    const int y = p->win.y1 + OFXS_GPU_ID_Y;

    if ( (x >= p->win.x2) || (y >= p->win.y2) ) {
        return;
    }
    OFXS_GPU_CONSTANT const OfxsGPUTransformParams* t = &p->t;
    const int n = t->dstDesc.nComponents;
    const OFXS_GPU_INT64 i = ( (OFXS_GPU_INT64)(y - p->stateY) * p->stateStride + (x - p->stateX) ) * 4;
    const OFXS_GPU_INT64 plane = p->statePlane;
    int k = 0;
    int target = p->minIt;
    int classes = 0;
    // each channel's sum of its samples' limits, weighted 2^-12 (the CPU's replay with OfxsFilterLimit), and of the
    // float squares of its finite plain samples, times 2^-12
    OfxsGPUSum lim[4];
    OfxsGPUFF q[4];
    for (int c = 0; c < 4; ++c) {
        lim[c] = ofxsGPUSumInit();
        q[c] = ofxsGPUMakeFF(0.f, 0.f);
    }
    if (!p->first) {
        k = (int)st[i];
        target = (int)st[i + 1];
        classes = (int)st[i + 2];
        for (int c = 0; c < n; ++c) {
            lim[c].nanFlag = ( (classes >> (5 * c)) & OFXS_GPU_MB_LIMIT_NAN ) ? 1 : 0;
            lim[c].m = ofxsGPUMakeFF(st[OFXS_GPU_MB_INF * plane + i + c], 0.f); // a multiple of 2^-12 below 1: exact
            lim[c].f = ofxsGPUMakeFF(st[OFXS_GPU_MB_F_HI * plane + i + c], st[OFXS_GPU_MB_F_LO * plane + i + c]);
            q[c] = ofxsGPUMakeFF(st[OFXS_GPU_MB_Q_HI * plane + i + c], st[OFXS_GPU_MB_Q_LO * plane + i + c]);
        }
    }
    const OfxsGPUFF scale = ofxsGPUMakeFF(OFXS_GPU_MB_SCALE, 0.f);
    const unsigned int seed0 = ofxsGPUMotionBlurHash( ofxsGPUMotionBlurHash( (unsigned int)x + (unsigned int)p->seed ) +
                                                      (unsigned int)y );
    const OfxsGPUFF maxErr2 = ofxsGPUMakeFF(p->maxErr2[0], p->maxErr2[1]);
    for (int b = 0; (b < p->batch) && (k < target); ++b) {
        const int ti = ofxsGPUMotionBlurIndex(k, seed0 + (unsigned int)k, p->matrices, p->minIt);
        const OfxsGPUTransformMatrix mat = table[ti];
        float v[4];
        ofxsGPUMotionBlurSample(t, &mat, src, p->path, p->plain, x, y, n, v);
        // the limits of a NaN plain sample: the limit-aware sample (the CPU's replay)
        int nan = 0;
        for (int c = 0; c < n; ++c) {
            nan = nan || isnan(v[c]);
        }
        float l[4] = { v[0], v[1], v[2], v[3] };
        if (nan && p->plain) {
            ofxsGPUMotionBlurSample(t, &mat, src, p->path, 0, x, y, n, l);
        }
        for (int c = 0; c < n; ++c) {
            const float s = v[c];
            const float lc = isnan(s) ? l[c] : s;
            int cls = 0;
            if ( isnan(s) ) {
                cls |= OFXS_GPU_MB_PLAIN_NAN;
            } else if ( isinf(s) ) {
                cls |= (s > 0.f) ? OFXS_GPU_MB_PLAIN_POS : OFXS_GPU_MB_PLAIN_NEG;
            } else {
                // the square rounded to float, as the CPU's float product, safe from contraction
                const float s2 = ofxsGPUTwoProd(s, s).hi;
                if ( isinf(s2) ) {
                    cls |= OFXS_GPU_MB_INF_SQUARE;
                } else {
                    q[c] = ofxsGPUFFAdd( q[c], ofxsGPUMakeFF(s2 * OFXS_GPU_MB_SCALE, 0.f) );
                }
            }
            ofxsGPUSumAdd(&lim[c], scale, lc);
            if (lim[c].nanFlag) {
                cls |= OFXS_GPU_MB_LIMIT_NAN;
            }
            classes |= cls << (5 * c);
        }
        ++k;
        if ( (k == target) && (target < p->maxIt) ) {
            // the CPU's check of the variance, channel by channel: the target var / e^2, compared before its
            // truncation, and raised only while the count is below N_max
            const OfxsGPUFF fk = ofxsGPUMakeFF( (float)k, 0.f );
            const OfxsGPUFF fk1 = ofxsGPUMakeFF( (float)(k - 1), 0.f );
            for (int c = 0; c < n; ++c) {
                const int cls = (classes >> (5 * c)) & 31;
                if ( (target >= p->maxIt) ||
                     ( cls & (OFXS_GPU_MB_PLAIN_NAN | OFXS_GPU_MB_PLAIN_POS | OFXS_GPU_MB_PLAIN_NEG) ) ) {
                    continue; // a mean that isn't finite: a NaN variance, which keeps the count
                }
                if (cls & OFXS_GPU_MB_INF_SQUARE) {
                    target = p->maxIt; // an infinite variance

                    continue;
                }
                // var 2^-12 = (q - mean f) / (k - 1), with mean = f 2^12 / k
                const OfxsGPUFF mean = ofxsGPUFFScale(ofxsGPUFFDiv(lim[c].f, fk), 4096.f);
                const OfxsGPUFF var = ofxsGPUFFDiv( ofxsGPUFFAdd( q[c], ofxsGPUFFNeg( ofxsGPUFFMul(mean, lim[c].f) ) ), fk1 );
                const OfxsGPUFF nt = ofxsGPUFFDiv(var, maxErr2);
                if ( isinf(nt.hi) ) {
                    if (nt.hi > 0.f) {
                        target = p->maxIt;
                    }
                } else if ( ofxsGPUFFLessEq(ofxsGPUFFOfInt(p->maxIt), nt) ) {
                    target = p->maxIt;
                } else if ( ofxsGPUFFLess(ofxsGPUFFOfInt(target), nt) ) {
                    target = (int)ofxsGPUFFFloor(nt); // exact: nt < maxIt
                }
            }
        }
    }
    if (!p->last) {
        st[i] = (float)k;
        st[i + 1] = (float)target;
        st[i + 2] = (float)classes;
        for (int c = 0; c < n; ++c) {
            st[OFXS_GPU_MB_F_HI * plane + i + c] = lim[c].f.hi;
            st[OFXS_GPU_MB_F_LO * plane + i + c] = lim[c].f.lo;
            st[OFXS_GPU_MB_Q_HI * plane + i + c] = q[c].hi;
            st[OFXS_GPU_MB_Q_LO * plane + i + c] = q[c].lo;
            st[OFXS_GPU_MB_INF * plane + i + c] = lim[c].m.hi;
        }

        return;
    }
    // the mean of each channel: the plain samples' where it is finite or infinite, else their limits' (the CPU's
    // replay), then the clip of the negative values (row())
    const float dstMax = ofxsGPUMaxValue(t->dstDesc.depth);
    const OfxsGPUFF fk = ofxsGPUMakeFF( (float)k, 0.f );
    for (int c = 0; c < n; ++c) {
        const int cls = (classes >> (5 * c)) & 31;
        const int pos = (cls & OFXS_GPU_MB_PLAIN_POS) != 0;
        const int neg = (cls & OFXS_GPU_MB_PLAIN_NEG) != 0;
        const float mean = ofxsGPUFFToFloat( ofxsGPUFFDiv(lim[c].f, fk) ) * 4096.f;
        float w;
        if ( (cls & OFXS_GPU_MB_PLAIN_NAN) || (pos && neg) ) {
            w = lim[c].nanFlag ? OFXS_GPU_NAN :
                (lim[c].m.hi > 0.f) ? OFXS_GPU_INFINITY :
                (lim[c].m.hi < 0.f) ? -OFXS_GPU_INFINITY : mean;
        } else {
            w = pos ? OFXS_GPU_INFINITY : neg ? -OFXS_GPU_INFINITY : mean;
        }
        if ( t->clipNegative && (w < 0.f) ) {
            w = 0.f;
        }
        ofxsGPUStore(&t->dstDesc, dst, x, y, c, w * dstMax);
    }
}

// The copy of the pixel map of an inverse transform (renderPixelCopy): output pixel (x, y) is source pixel (xx x + xy y
// + x0, yx x + yy y + y0), clamped to the source's bounds without Black Outside, black outside them, as stored (NaN and
// -0 included), then the clip of the negative values. buffers: 1 src, 2 dst (with src's depth and components).
OFXS_GPU_KERNEL(ofxsGPUTransformPixelMap)(OFXS_GPU_ARG_PARAMS(OfxsGPUPixelMapParams, p),
                                          OFXS_GPU_ARG_BUFFER(const OFXS_GPU_UINT8, src, 1),
                                          OFXS_GPU_ARG_BUFFER(OFXS_GPU_UINT8, dst, 2) OFXS_GPU_KERNEL_IDS)
{
    const int x = p->win.x1 + OFXS_GPU_ID_X;
    const int y = p->win.y1 + OFXS_GPU_ID_Y;

    if ( (x >= p->win.x2) || (y >= p->win.y2) ) {
        return;
    }
    OFXS_GPU_INT64 sx = (OFXS_GPU_INT64)p->xx * x + (OFXS_GPU_INT64)p->xy * y + p->x0;
    OFXS_GPU_INT64 sy = (OFXS_GPU_INT64)p->yx * x + (OFXS_GPU_INT64)p->yy * y + p->y0;
    if (!p->blackOutside) {
        sx = ofxsGPUClampI64(sx, p->srcDesc.x1, (OFXS_GPU_INT64)p->srcDesc.x2 - 1);
        sy = ofxsGPUClampI64(sy, p->srcDesc.y1, (OFXS_GPU_INT64)p->srcDesc.y2 - 1);
    }
    float v[4];
    ofxsGPUFetchPixelRaw(&p->srcDesc, src, sx, sy, v);
    for (int c = 0; c < p->dstDesc.nComponents; ++c) {
        float w = v[c];
        if ( p->clipNegative && (w < 0.f) ) {
            w = 0.f;
        }
        ofxsGPUStore(&p->dstDesc, dst, x, y, c, w);
    }
}

#endif // openfx_supportext_gpu_ofxsGPUTransform3x3_h
