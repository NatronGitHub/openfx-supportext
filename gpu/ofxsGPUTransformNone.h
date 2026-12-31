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
 * The kernel ofxsGPUTransformNone: Downscale Filtering None: one sample per output pixel (ofxsGPUInterpolate).
 * buffers: 1 src, 2 dst (with src's components).
 *
 * Every kernel header of gpu/ but ofxsGPUBasics.h defines one kernel and nothing else, so that a program builds only
 * the kernels whose headers its sources list (doc/gpu-layer.md, Section 5).
 */

#ifndef openfx_supportext_gpu_ofxsGPUTransformNone_h
#define openfx_supportext_gpu_ofxsGPUTransformNone_h

#include "ofxsGPUResample.h"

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

#endif // openfx_supportext_gpu_ofxsGPUTransformNone_h
