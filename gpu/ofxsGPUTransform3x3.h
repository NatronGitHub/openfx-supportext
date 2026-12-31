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
 * The functions of the motion blur of Transform3x3's GPU render (doc/gpu-filters.md, Section 8.2), in the kernel
 * dialect: the samples' seeds and indices, and one sample by any of the per-pixel paths. It defines no kernel: the
 * render's kernels are those of ofxsGPUTransformMotionBlur.h, the motion blur's adaptive sampling of the shutter
 * (renderRowsMotionBlur), in batches of samples across launches (Section 7.3); ofxsGPUTransformPixelMap.h, the copy of
 * a pixel map (renderPixelCopy): integer translations, quarter turns and flips, and the pass-through; and the per-pixel
 * paths, ofxsGPUTransformNone.h, ofxsGPUTransformSuper.h, ofxsGPUTransformExact.h and ofxsGPUTransformFeline.h.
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

#endif // openfx_supportext_gpu_ofxsGPUTransform3x3_h
