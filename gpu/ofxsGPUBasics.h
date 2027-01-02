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
 * The basic GPU kernels (doc/gpu-layer.md, Section 9), in the dialect of ofxsGPUDialect.h:
 * - ofxsGPUCopyMaskMix, the twin of PixelCopierPremultMaskMix (ofxsCopier.h, Section 9.3);
 * - ofxsGPUFilter1D, the separable 1D pass, a weighted sum, minimum or maximum along x or y (Section 9.4);
 * - ofxsGPUGather2D, the weighted sum of the samples at a table of offsets (Section 9.5);
 * - ofxsGPUProbeSubnormals, which tells a device that flushes float subnormals to zero (Section 8.4).
 * Argument 0 is the parameter block (gpu/ofxsGPUParams.h), whose window win the host fills for each launch; the
 * buffers follow at 1, 2, ..., in order. A work item computes the pixel (win.x1 + its x index, win.y1 + its y
 * index), and returns at once beyond the window, which OpenCL and CUDA may round up. Every output sample is written
 * by one work item, in a fixed order of operations (R10).
 */

#ifndef openfx_supportext_gpu_ofxsGPUBasics_h
#define openfx_supportext_gpu_ofxsGPUBasics_h

#include "ofxsGPUDialect.h"
#include "ofxsGPUParams.h"
#include "ofxsGPUPixel.h"
#include "ofxsGPUMaskMix.h"

// buffers: 1 src (the processed image, unpremultiplied), 2 orig, 3 mask, 4 dst; src, orig and dst have the same
// depth and components (1, 3 or 4)
OFXS_GPU_KERNEL(ofxsGPUCopyMaskMix)(OFXS_GPU_ARG_PARAMS(OfxsGPUCopyParams, p),
                                    OFXS_GPU_ARG_BUFFER(const OFXS_GPU_UINT8, src, 1),
                                    OFXS_GPU_ARG_BUFFER(const OFXS_GPU_UINT8, orig, 2),
                                    OFXS_GPU_ARG_BUFFER(const OFXS_GPU_UINT8, mask, 3),
                                    OFXS_GPU_ARG_BUFFER(OFXS_GPU_UINT8, dst, 4) OFXS_GPU_KERNEL_IDS)
{
    const int x = p->win.x1 + OFXS_GPU_ID_X;
    const int y = p->win.y1 + OFXS_GPU_ID_Y;

    if ( (x >= p->win.x2) || (y >= p->win.y2) ) {
        return;
    }
    const int n = p->dstDesc.nComponents;
    const float maxValue = ofxsGPUMaxValue(p->dstDesc.depth);
    const int edge = (p->srcBoundary == 1) ? OFXS_GPU_EDGE_NEAREST : OFXS_GPU_EDGE_BLACK;
    float unp[4];
    if ( !ofxsGPUFetchPixel(&p->srcDesc, src, x, y, edge, ofxsGPUImageRect(&p->srcDesc), unp) ) {
        // no source pixel: black and transparent, with no mask or mix
        OFXS_GPU_FOR_COMPONENTS(c, n) {
            ofxsGPUStore(&p->dstDesc, dst, x, y, c, 0.f);
        }

        return;
    }
    // the input alpha of the reference rule: the orig pixel's for an RGBA output with an orig image (0 where it has
    // none), else the source's for an RGBA source, else none
    float origPix[4];
    const int hasOrig = ofxsGPUFetchPixelRaw(&p->origDesc, orig, x, y, origPix);
    const int alphaFromOrig = (n == 4) && p->origDesc.present;
    const int hasInputAlpha = (n == 4);
    const float inputAlpha = alphaFromOrig ? ofxsGPUSampleToFloat(origPix[3], maxValue) : unp[3];
    float tmp[4] = { 0.f, 0.f, 0.f, 0.f };
    ofxsGPUPremult(unp, tmp, n, maxValue, p->mm.premult, p->mm.premultInvert, p->mm.premultRule, hasInputAlpha,
                   inputAlpha);
    const float maskValue = p->mm.domask ? ofxsGPUMaskSample(&p->maskDesc, mask, x, y) : 0.f;
    float res[4] = { 0.f, 0.f, 0.f, 0.f };
    ofxsGPUMaskMixPix(&p->mm, tmp, n, hasOrig, origPix, maskValue, res);
    if ( hasInputAlpha && p->mm.premult && (p->mm.premultRule == OFXS_GPU_PREMULT_RULE_REFERENCE) ) {
        // the input alpha as stored, after the mask and the mix
        if (alphaFromOrig) {
            res[3] = hasOrig ? origPix[3] : 0.f;
        } else {
            res[3] = (maxValue == 1.f) ? inputAlpha : inputAlpha * maxValue;
        }
    }
    OFXS_GPU_FOR_COMPONENTS(c, n) {
        ofxsGPUStore(&p->dstDesc, dst, x, y, c, res[c]);
    }
}

// buffers: 1 src, 2 the 2 radius + 1 weights (read for the sum only), 3 dst (float, or 8 or 16 bits: the
// normalized result times its maximum); the sum in the order -radius ... radius with OfxsGPUSum, the minimum and
// maximum folded in that order from the first tap
OFXS_GPU_KERNEL(ofxsGPUFilter1D)(OFXS_GPU_ARG_PARAMS(OfxsGPUFilter1DParams, p),
                                 OFXS_GPU_ARG_BUFFER(const OFXS_GPU_UINT8, src, 1),
                                 OFXS_GPU_ARG_BUFFER(const OfxsGPUWeight, weights, 2),
                                 OFXS_GPU_ARG_BUFFER(OFXS_GPU_UINT8, dst, 3) OFXS_GPU_KERNEL_IDS)
{
    const int x = p->win.x1 + OFXS_GPU_ID_X;
    const int y = p->win.y1 + OFXS_GPU_ID_Y;

    if ( (x >= p->win.x2) || (y >= p->win.y2) ) {
        return;
    }
    const OFXS_GPU_INT64 x64 = x;
    const OFXS_GPU_INT64 y64 = y;
    const int r = p->radius;
    const int dx = (p->axis == 0) ? 1 : 0;
    const int dy = 1 - dx;
    const float dstMax = ofxsGPUMaxValue(p->dstDesc.depth);
    for (int c = 0; c < p->dstDesc.nComponents; ++c) {
        float v = 0.f;
        if (p->reduction == OFXS_GPU_REDUCE_SUM) {
            OfxsGPUSum s = ofxsGPUSumInit();
            for (int k = -r; k <= r; ++k) {
                const float t = ofxsGPUFetch(&p->srcDesc, src, x64 + k * dx, y64 + k * dy, c, p->edge, p->edgeRect);
                const OfxsGPUWeight w = weights[k + r];
                ofxsGPUSumAdd( &s, ofxsGPUMakeFF(w.hi, w.lo), t );
            }
            v = ofxsGPUSumResult(&s, p->scaleUp);
        } else {
            const int isMin = (p->reduction == OFXS_GPU_REDUCE_MIN);
            v = ofxsGPUFetch(&p->srcDesc, src, x64 - r * dx, y64 - r * dy, c, p->edge, p->edgeRect);
            for (int k = -r + 1; k <= r; ++k) {
                const float t = ofxsGPUFetch(&p->srcDesc, src, x64 + k * dx, y64 + k * dy, c, p->edge, p->edgeRect);
                const float a = p->reverseOrder ? t : v;
                const float b = p->reverseOrder ? v : t;
                v = isMin ? ofxsGPUMinF(a, b) : ofxsGPUMaxF(a, b);
            }
        }
        ofxsGPUStore(&p->dstDesc, dst, x, y, c, v * dstMax);
    }
}

// buffers: 1 src, 2 the nTaps taps, summed in table order, 3 dst (as ofxsGPUFilter1D's)
OFXS_GPU_KERNEL(ofxsGPUGather2D)(OFXS_GPU_ARG_PARAMS(OfxsGPUGather2DParams, p),
                                 OFXS_GPU_ARG_BUFFER(const OFXS_GPU_UINT8, src, 1),
                                 OFXS_GPU_ARG_BUFFER(const OfxsGPUTap, taps, 2),
                                 OFXS_GPU_ARG_BUFFER(OFXS_GPU_UINT8, dst, 3) OFXS_GPU_KERNEL_IDS)
{
    const int x = p->win.x1 + OFXS_GPU_ID_X;
    const int y = p->win.y1 + OFXS_GPU_ID_Y;

    if ( (x >= p->win.x2) || (y >= p->win.y2) ) {
        return;
    }
    const OFXS_GPU_INT64 x64 = x;
    const OFXS_GPU_INT64 y64 = y;
    const float dstMax = ofxsGPUMaxValue(p->dstDesc.depth);
    for (int c = 0; c < p->dstDesc.nComponents; ++c) {
        OfxsGPUSum s = ofxsGPUSumInit();
        for (int k = 0; k < p->nTaps; ++k) {
            const OfxsGPUTap tap = taps[k];
            const float t = ofxsGPUFetch(&p->srcDesc, src, x64 + tap.dx, y64 + tap.dy, c, p->edge, p->edgeRect);
            ofxsGPUSumAdd( &s, ofxsGPUMakeFF(tap.hi, tap.lo), t );
        }
        ofxsGPUStore(&p->dstDesc, dst, x, y, c, ofxsGPUSumResult(&s, p->scaleUp) * dstMax);
    }
}

// buffers: 1 the inputs {s, one, a, b}: a subnormal s, 1, and two normal floats whose product is subnormal
// (1e-40, 1, 1e-20, 1e-20), read at run time; 2 the three results, 1 where the device keeps the subnormal: s > 0,
// s times one is not 0, a times b is not 0. A device flushes subnormals if any result is 0.
OFXS_GPU_KERNEL(ofxsGPUProbeSubnormals)(OFXS_GPU_ARG_PARAMS(OfxsGPUProbeParams, p),
                                        OFXS_GPU_ARG_BUFFER(const float, probeIn, 1),
                                        OFXS_GPU_ARG_BUFFER(int, probeOut, 2) OFXS_GPU_KERNEL_IDS)
{
    if ( (OFXS_GPU_ID_X != 0) || (OFXS_GPU_ID_Y != 0) || (p->win.x1 >= p->win.x2) || (p->win.y1 >= p->win.y2) ) {
        return;
    }
    const float s = probeIn[0];
    const float one = probeIn[1];
    probeOut[0] = (s > 0.f) ? 1 : 0;
    probeOut[1] = (s * one != 0.f) ? 1 : 0;
    probeOut[2] = (probeIn[2] * probeIn[3] != 0.f) ? 1 : 0;
}

#endif // openfx_supportext_gpu_ofxsGPUBasics_h
