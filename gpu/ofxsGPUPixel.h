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
 * Pixel fetch and store of the GPU kernels (doc/gpu-layer.md, Section 9.1), and the mask sample (Section 9.2).
 * Images are byte buffers whose depth is in their descriptor (OfxsGPUImageDesc); samples are read and written as
 * scalars, at the index of Section 4.2, computed in 64 bits (ES.103). The pointer casts of these helpers are the
 * dialect's only C-style casts (Section 3.1).
 */

#ifndef openfx_supportext_gpu_ofxsGPUPixel_h
#define openfx_supportext_gpu_ofxsGPUPixel_h

#include "ofxsGPUDialect.h"
#include "ofxsGPUParams.h"

// the maximum value of a sample of the depth: 255, 65535, or 1 for float
OFXS_GPU_FUNC float
ofxsGPUMaxValue(int depth)
{
    return (depth == OFXS_GPU_DEPTH_UBYTE) ? 255.f : ( (depth == OFXS_GPU_DEPTH_USHORT) ? 65535.f : 1.f );
}

// the bounds of an image, as a rectangle
OFXS_GPU_FUNC OfxsGPUWindow
ofxsGPUImageRect(OFXS_GPU_CONSTANT const OfxsGPUImageDesc* img)
{
    OfxsGPUWindow r;

    r.x1 = img->x1;
    r.y1 = img->y1;
    r.x2 = img->x2;
    r.y2 = img->y2;

    return r;
}

// 1 if the image has the pixel (x, y): it is present and the pixel is inside its bounds (getPixelAddress)
OFXS_GPU_FUNC int
ofxsGPUHasPixel(OFXS_GPU_CONSTANT const OfxsGPUImageDesc* img,
                OFXS_GPU_INT64 x,
                OFXS_GPU_INT64 y)
{
    return (img->present && (x >= img->x1) && (x < img->x2) && (y >= img->y1) && (y < img->y2)) ? 1 : 0;
}

// the index of sample c of pixel (x, y), which the image has, from the start of its buffer, in samples
OFXS_GPU_FUNC OFXS_GPU_INT64
ofxsGPUSampleIndex(OFXS_GPU_CONSTANT const OfxsGPUImageDesc* img,
                   OFXS_GPU_INT64 x,
                   OFXS_GPU_INT64 y,
                   int c)
{
    return (y - img->y1) * img->rowStride + (x - img->x1) * img->nComponents + c;
}

// sample c of pixel (x, y) as stored, converted to float (not normalized), or 0 where the image has no pixel
OFXS_GPU_FUNC float
ofxsGPUFetchSample(OFXS_GPU_CONSTANT const OfxsGPUImageDesc* img,
                   OFXS_GPU_GLOBAL const OFXS_GPU_UINT8* buf,
                   OFXS_GPU_INT64 x,
                   OFXS_GPU_INT64 y,
                   int c)
{
    if ( !ofxsGPUHasPixel(img, x, y) ) {
        return 0.f;
    }
    const OFXS_GPU_INT64 i = ofxsGPUSampleIndex(img, x, y, c);
    if (img->depth == OFXS_GPU_DEPTH_FLOAT) {
        return ( (OFXS_GPU_GLOBAL const float*)buf )[i];
    }
    if (img->depth == OFXS_GPU_DEPTH_USHORT) {
        return ( (OFXS_GPU_GLOBAL const OFXS_GPU_UINT16*)buf )[i];
    }

    return buf[i];
}

// sample c of pixel (x, y), normalized as sampleToFloat (ofxsNonFinite.h) does: an integer sample divided by its
// maximum, a float one as stored (NaN and infinities included); 0 where the image has no pixel
OFXS_GPU_FUNC float
ofxsGPUFetchNormalized(OFXS_GPU_CONSTANT const OfxsGPUImageDesc* img,
                       OFXS_GPU_GLOBAL const OFXS_GPU_UINT8* buf,
                       OFXS_GPU_INT64 x,
                       OFXS_GPU_INT64 y,
                       int c)
{
    const float v = ofxsGPUFetchSample(img, buf, x, y, c);

    return (img->depth == OFXS_GPU_DEPTH_FLOAT) ? v : v / ofxsGPUMaxValue(img->depth);
}

// applies the edge mode to (x, y): 0 if the pixel is black (outside the rectangle with OFXS_GPU_EDGE_BLACK, or an
// empty rectangle), 1 otherwise, with (x, y) clamped to the rectangle for OFXS_GPU_EDGE_NEAREST
OFXS_GPU_FUNC int
ofxsGPUEdgeCoords(int edge,
                  OfxsGPUWindow r,
                  OFXS_GPU_PRIVATE OFXS_GPU_INT64* x,
                  OFXS_GPU_PRIVATE OFXS_GPU_INT64* y)
{
    if ( (r.x1 >= r.x2) || (r.y1 >= r.y2) ) {
        return 0;
    }
    if (edge == OFXS_GPU_EDGE_NEAREST) {
        *x = ofxsGPUClampI64(*x, r.x1, r.x2 - 1);
        *y = ofxsGPUClampI64(*y, r.y1, r.y2 - 1);

        return 1;
    }

    return ( (*x >= r.x1) && (*x < r.x2) && (*y >= r.y1) && (*y < r.y2) ) ? 1 : 0;
}

// ofxsGPUFetch (Section 9.1): sample c of pixel (x, y), normalized, after the edge mode with the edge rectangle
// edgeRect; black (0) outside the image's bounds, in an absent image or one with empty bounds
OFXS_GPU_FUNC float
ofxsGPUFetch(OFXS_GPU_CONSTANT const OfxsGPUImageDesc* img,
             OFXS_GPU_GLOBAL const OFXS_GPU_UINT8* buf,
             OFXS_GPU_INT64 x,
             OFXS_GPU_INT64 y,
             int c,
             int edge,
             OfxsGPUWindow edgeRect)
{
    if ( !ofxsGPUEdgeCoords(edge, edgeRect, &x, &y) ) {
        return 0.f;
    }

    return ofxsGPUFetchNormalized(img, buf, x, y, c);
}

// ofxsGPUFetchPixel: the pixel (x, y) after the edge mode, normalized and expanded to four floats as ofxsToRGBA
// (ofxsMaskMix.h) does: Alpha (0, 0, 0, a), XY (x, y, 0, 1), RGB (r, g, b, 1); returns 0, with (0, 0, 0, 0), where
// there is no pixel, and 1 otherwise
OFXS_GPU_FUNC int
ofxsGPUFetchPixel(OFXS_GPU_CONSTANT const OfxsGPUImageDesc* img,
                  OFXS_GPU_GLOBAL const OFXS_GPU_UINT8* buf,
                  OFXS_GPU_INT64 x,
                  OFXS_GPU_INT64 y,
                  int edge,
                  OfxsGPUWindow edgeRect,
                  OFXS_GPU_PRIVATE float* out)
{
    for (int c = 0; c < 4; ++c) {
        out[c] = 0.f;
    }
    if ( !ofxsGPUEdgeCoords(edge, edgeRect, &x, &y) || !ofxsGPUHasPixel(img, x, y) ) {
        return 0;
    }
    const int n = img->nComponents;
    if (n == 1) {
        out[3] = ofxsGPUFetchNormalized(img, buf, x, y, 0);

        return 1;
    }
    out[0] = ofxsGPUFetchNormalized(img, buf, x, y, 0);
    out[1] = ofxsGPUFetchNormalized(img, buf, x, y, 1);
    out[2] = (n > 2) ? ofxsGPUFetchNormalized(img, buf, x, y, 2) : 0.f;
    out[3] = (n == 4) ? ofxsGPUFetchNormalized(img, buf, x, y, 3) : 1.f;

    return 1;
}

// the samples of pixel (x, y) as stored, converted to float, in out[0 ... nComponents - 1] (0 after them); returns
// 0, with zeros, where the image has no pixel
OFXS_GPU_FUNC int
ofxsGPUFetchPixelRaw(OFXS_GPU_CONSTANT const OfxsGPUImageDesc* img,
                     OFXS_GPU_GLOBAL const OFXS_GPU_UINT8* buf,
                     OFXS_GPU_INT64 x,
                     OFXS_GPU_INT64 y,
                     OFXS_GPU_PRIVATE float* out)
{
    const int has = ofxsGPUHasPixel(img, x, y);

    for (int c = 0; c < 4; ++c) {
        out[c] = (has && (c < img->nComponents)) ? ofxsGPUFetchSample(img, buf, x, y, c) : 0.f;
    }

    return has;
}

// ofxsGPUStore: writes v to sample c of pixel (x, y), which must be inside the image's bounds (the host checks that
// the launch window is). A float sample is stored as it is, NaN included (ofxsPix); for an integer depth, v is in
// [0, maxValue] before the clamp, and is clamped and rounded half away from zero, which gives exactly what
// ofxsClampIfInt gives by adding 0.5 in double and truncating (q + 0.5f in float would round the float just below 0.5
// up to 1), and a NaN is 0.
OFXS_GPU_FUNC void
ofxsGPUStore(OFXS_GPU_CONSTANT const OfxsGPUImageDesc* img,
             OFXS_GPU_GLOBAL OFXS_GPU_UINT8* buf,
             int x,
             int y,
             int c,
             float v)
{
    const OFXS_GPU_INT64 i = ofxsGPUSampleIndex(img, x, y, c);

    if (img->depth == OFXS_GPU_DEPTH_FLOAT) {
        ( (OFXS_GPU_GLOBAL float*)buf )[i] = v;

        return;
    }
    const float maxValue = ofxsGPUMaxValue(img->depth);
    const float q = isnan(v) ? 0.f : ( (v < 0.f) ? 0.f : ( (v > maxValue) ? maxValue : v ) );
    const float t = round(q);
    if (img->depth == OFXS_GPU_DEPTH_USHORT) {
        ( (OFXS_GPU_GLOBAL OFXS_GPU_UINT16*)buf )[i] = (OFXS_GPU_UINT16)t;
    } else {
        buf[i] = (OFXS_GPU_UINT8)t;
    }
}

// the mask sample (Section 9.2), as ofxsMaskMixWeight reads it: the first sample of the mask pixel, normalized,
// made finite (NaN gives 0, +-inf gives +-FLT_MAX), and 0 where there is no mask pixel; no edge mode
OFXS_GPU_FUNC float
ofxsGPUMaskSample(OFXS_GPU_CONSTANT const OfxsGPUImageDesc* mask,
                  OFXS_GPU_GLOBAL const OFXS_GPU_UINT8* buf,
                  int x,
                  int y)
{
    if ( !ofxsGPUHasPixel(mask, x, y) ) {
        return 0.f;
    }

    return ofxsGPUClampToFloatRange( ofxsGPUFetchSample(mask, buf, x, y, 0) / ofxsGPUMaxValue(mask->depth) );
}

#endif // openfx_supportext_gpu_ofxsGPUPixel_h
