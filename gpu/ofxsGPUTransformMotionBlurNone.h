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
 * The kernel ofxsGPUTransformMotionBlurNone of Transform3x3's GPU render (doc/gpu-filters.md, Section 8.2): the
 * motion blur with the samples of Downscale Filtering None (one sample per transform), one batch of at most p->batch
 * samples per pixel (ofxsGPUMotionBlurPixel).
 * buffers: 1 src, 2 dst (t.dstDesc, written by the last launch), 3 the N transforms, 4 the state.
 *
 * Every kernel header of gpu/ but ofxsGPUBasics.h defines one kernel and nothing else, so that a program builds only
 * the kernels whose headers its sources list (doc/gpu-layer.md, Section 5).
 */

#ifndef openfx_supportext_gpu_ofxsGPUTransformMotionBlurNone_h
#define openfx_supportext_gpu_ofxsGPUTransformMotionBlurNone_h

#include "ofxsGPUTransform3x3.h"

OFXS_GPU_KERNEL(ofxsGPUTransformMotionBlurNone)(OFXS_GPU_ARG_PARAMS(OfxsGPUMotionBlurParams, p),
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
    ofxsGPUMotionBlurPixel(p, src, dst, table, st, OFXS_GPU_DOWNSCALE_NONE, x, y);
}

#endif // openfx_supportext_gpu_ofxsGPUTransformMotionBlurNone_h
