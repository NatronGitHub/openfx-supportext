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
 * The kernel ofxsGPUTransformPixelMap of Transform3x3's GPU render (doc/gpu-filters.md, Section 8).
 * The copy of the pixel map of an inverse transform (renderPixelCopy): output pixel (x, y) is source pixel (xx x + xy y
 * + x0, yx x + yy y + y0), clamped to the source's bounds without Black Outside, black outside them, as stored (NaN and
 * -0 included), then the clip of the negative values. buffers: 1 src, 2 dst (with src's depth and components).
 *
 * Every kernel header of gpu/ but ofxsGPUBasics.h defines one kernel and nothing else, so that a program builds only
 * the kernels whose headers its sources list (doc/gpu-layer.md, Section 5).
 */

#ifndef openfx_supportext_gpu_ofxsGPUTransformPixelMap_h
#define openfx_supportext_gpu_ofxsGPUTransformPixelMap_h

#include "ofxsGPUPixel.h"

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

#endif // openfx_supportext_gpu_ofxsGPUTransformPixelMap_h
