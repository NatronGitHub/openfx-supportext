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
 * The parameter blocks, image descriptors, windows and tables of the GPU kernels (doc/gpu-layer.md, Section 4),
 * shared by the kernels and the host code. It includes nothing and uses no dialect macro, so that host C++ and
 * every device language read it as it is, with the same layout: 4-byte members only (int, unsigned int, float,
 * and fixed-size arrays and nested structs of them), no bool, pointer, double, 8-byte integer or vector, no
 * padding. The host checks the sizes and offsets (ofxsGPU.h). Every block begins with its launch window win, and
 * has at most kGPUParamsMaxBytes (3856) bytes.
 */

#ifndef openfx_supportext_gpu_ofxsGPUParams_h
#define openfx_supportext_gpu_ofxsGPUParams_h

// OfxsGPUImageDesc::depth
#define OFXS_GPU_DEPTH_UBYTE 8
#define OFXS_GPU_DEPTH_USHORT 16
#define OFXS_GPU_DEPTH_FLOAT 32

// the edge modes of the fetch (Section 9.1)
#define OFXS_GPU_EDGE_BLACK 0 // outside the edge rectangle, every sample is 0
#define OFXS_GPU_EDGE_NEAREST 1 // outside it, the coordinates are clamped to it, in x and y independently

// OfxsGPUMaskMixParams codes, the values of the CPU enums of ofxsMaskMix.h (checked in ofxsGPU.h)
#define OFXS_GPU_PREMULT_RULE_LEGACY 0 // PremultRuleEnum::ePremultRuleLegacy
#define OFXS_GPU_PREMULT_RULE_REFERENCE 1 // PremultRuleEnum::ePremultRuleReference
#define OFXS_GPU_MASK_CLAMP_NONE 0 // MaskClampEnum::eMaskClampNone
#define OFXS_GPU_MASK_CLAMP_WEIGHT 1 // MaskClampEnum::eMaskClampWeight
#define OFXS_GPU_MASK_CLAMP_MASK 2 // MaskClampEnum::eMaskClampMask
#define OFXS_GPU_MIX_CLAMP 0 // MixClampEnum::eMixClamp
#define OFXS_GPU_MIX_CLAMP_WEIGHT 1 // MixClampEnum::eMixClampWeight
#define OFXS_GPU_MIX_CLAMP_NONE 2 // MixClampEnum::eMixClampNone

// OfxsGPUFilter1DParams::reduction
#define OFXS_GPU_REDUCE_SUM 0
#define OFXS_GPU_REDUCE_MIN 1
#define OFXS_GPU_REDUCE_MAX 2

// OfxsGPUTransformParams::filter, the values of FilterEnum (ofxsFilter.h, checked in ofxsGPUTransform.h)
#define OFXS_GPU_FILTER_IMPULSE 0
#define OFXS_GPU_FILTER_BOX 1
#define OFXS_GPU_FILTER_BILINEAR 2
#define OFXS_GPU_FILTER_CUBIC 3
#define OFXS_GPU_FILTER_KEYS 4
#define OFXS_GPU_FILTER_SIMON 5
#define OFXS_GPU_FILTER_RIFMAN 6
#define OFXS_GPU_FILTER_MITCHELL 7
#define OFXS_GPU_FILTER_PARZEN 8
#define OFXS_GPU_FILTER_NOTCH 9
#define OFXS_GPU_FILTER_LANCZOS4 10
#define OFXS_GPU_FILTER_LANCZOS6 11
#define OFXS_GPU_FILTER_SINC4 12

// OfxsGPUTransformParams::downscale, the values of FilterDownscaleEnum (ofxsFilter.h, checked in ofxsGPUTransform.h)
#define OFXS_GPU_DOWNSCALE_EXACT 0
#define OFXS_GPU_DOWNSCALE_ROWS 1
#define OFXS_GPU_DOWNSCALE_ROWS_COMPAT 2
#define OFXS_GPU_DOWNSCALE_FELINE 3
#define OFXS_GPU_DOWNSCALE_SUPERSAMPLING 4
#define OFXS_GPU_DOWNSCALE_NONE 5

// A rectangle in pixels, x1 <= x < x2 and y1 <= y < y2: the launch window of a kernel, or an edge rectangle
typedef struct OfxsGPUWindow
{
    int x1;
    int y1;
    int x2;
    int y2;
} OfxsGPUWindow;

// An image (Section 4.2): sample c of pixel (x, y) is at (y - y1) * rowStride + (x - x1) * nComponents + c, in
// samples of the depth, from the start of the buffer (row 0 is the bottom row, at y1). Empty bounds (x1 = x2), or
// present 0, read black.
typedef struct OfxsGPUImageDesc
{
    int x1; // kOfxImagePropBounds
    int y1;
    int x2;
    int y2;
    int rowStride; // the row bytes divided by the size of a sample: > 0
    int nComponents; // 1 (Alpha), 2 (XY), 3 (RGB) or 4 (RGBA)
    int depth; // OFXS_GPU_DEPTH_*
    int present; // 1 if the image exists
} OfxsGPUImageDesc;

// The (un)premult, mask and mix parameters of ofxsMaskMix.h (Section 9.3), as int codes and the Mix
typedef struct OfxsGPUMaskMixParams
{
    int premult;
    int premultChannel; // the channel of the alpha under the legacy rule (3), not used, as on the CPU
    int premultInvert;
    int premultRule; // OFXS_GPU_PREMULT_RULE_*
    int domask;
    int maskInvert;
    int maskFringe;
    int maskClamp; // OFXS_GPU_MASK_CLAMP_*
    int mixClamp; // OFXS_GPU_MIX_CLAMP*
    float mix;
} OfxsGPUMaskMixParams;

// ofxsGPUCopyMaskMix (Section 9.3), the GPU twin of PixelCopierPremultMaskMix
typedef struct OfxsGPUCopyParams
{
    OfxsGPUWindow win;
    OfxsGPUImageDesc srcDesc; // the processed image, unpremultiplied
    OfxsGPUImageDesc origDesc; // the original image: the mix's source, and the input alpha of the reference rule
    OfxsGPUImageDesc maskDesc;
    OfxsGPUImageDesc dstDesc;
    int srcBoundary; // 0: black, 1: nearest
    OfxsGPUMaskMixParams mm;
} OfxsGPUCopyParams;

// An entry of a 1D weight table: the weight w, computed in double and scaled by 2^-s, as hi + lo (Section 4.1)
typedef struct OfxsGPUWeight
{
    float hi;
    float lo;
} OfxsGPUWeight;

// An entry of a 2D tap table: the offset and the scaled weight
typedef struct OfxsGPUTap
{
    int dx;
    int dy;
    float hi;
    float lo;
} OfxsGPUTap;

// ofxsGPUFilter1D (Section 9.4): the 2 radius + 1 weights w[-radius ... radius] in buffer 2 (sum only)
typedef struct OfxsGPUFilter1DParams
{
    OfxsGPUWindow win;
    OfxsGPUImageDesc srcDesc;
    OfxsGPUImageDesc dstDesc;
    OfxsGPUWindow edgeRect; // the rectangle of the edge mode: usually the source's bounds
    int edge; // OFXS_GPU_EDGE_*
    int axis; // 0: along x, 1: along y
    int radius;
    int reduction; // OFXS_GPU_REDUCE_*
    int reverseOrder; // min and max: 1 to fold as ofxsGPUMinF(v, acc), 0 as ofxsGPUMinF(acc, v)
    float scaleUp; // 2^s, exact (sum only)
} OfxsGPUFilter1DParams;

// ofxsGPUGather2D (Section 9.5): the nTaps taps in buffer 2
typedef struct OfxsGPUGather2DParams
{
    OfxsGPUWindow win;
    OfxsGPUImageDesc srcDesc;
    OfxsGPUImageDesc dstDesc;
    OfxsGPUWindow edgeRect;
    int edge;
    int nTaps;
    float scaleUp;
} OfxsGPUGather2DParams;

// ofxsGPUTransformNone (doc/gpu-filters.md, Sections 3 to 5.1): one interpolated sample per output pixel, at the source
// position of its centre. The inverse transform H (output to source pixel coordinates) is given by the homogeneous
// image p0 of the centre of the pixel origin (the window's first) and H's first two columns hx and hy, each component a
// float-float pair (hi, lo) that the host computes in double (Section 3.1).
// The inverse transform of a launch (output to source, pixel coordinates) and what depends on it alone: the fields
// that the motion blur's samples change (doc/gpu-filters.md, Section 8.1), one table entry per transform
typedef struct OfxsGPUTransformMatrix
{
    float p0[6]; // the homogeneous image of the centre of the pixel OfxsGPUTransformParams::origin: x, y, z, each hi then lo
    float hx[6]; // H's first column, hi then lo
    float hy[6]; // H's second column
    float h2[6]; // H's third column, for the images of the pixels' corners (Box under a perspective)
    float J[8]; // an affine transform's derivatives (Jxx, Jxy, Jyx, Jyy) (ofxsFilterHomographyJacobian), each hi then lo
    int levels[8]; // an affine transform's supersampling levels (isx, isy) for the derivatives that
                   // ofxsFilterTransformPixel keeps, at 2 (xin + 2 yin): along x if xin, along y if yin
    int affine; // 1: the last row of the transform is (0, 0, z): J and the levels are the host's
    int edgeCut; // 1: Black Outside's antialiased edge (transform3x3EdgeCutOf), with edgeBox and the RoD
    OfxsGPUWindow edgeBox; // the output pixels that may get the filter at the edge (OfxsFilterEdge::box)
#if defined(OFXS_GPU_BACKEND_CUDA) || defined(OFXS_GPU_BACKEND_HIP)
    // A kernel copies the matrix to private memory: member by member here, since clang compiles the default copy of a
    // struct of 128 bytes or more for CUDA into a loop over single bytes, and copies a whole parameter block to the
    // stack for it (doc/gpu-layer.md, Section 3.1). A new member is copied here too. In device code only: the host's
    // struct stays trivially copyable
    OfxsGPUTransformMatrix() = default;
    __device__ __attribute__( (always_inline) ) OfxsGPUTransformMatrix(const OfxsGPUTransformMatrix& o) { *this = o; }
    __device__ __attribute__( (always_inline) ) OfxsGPUTransformMatrix& operator=(const OfxsGPUTransformMatrix& o)
    {
        for (int i = 0; i < 6; ++i) {
            p0[i] = o.p0[i];
            hx[i] = o.hx[i];
            hy[i] = o.hy[i];
            h2[i] = o.h2[i];
        }
        for (int i = 0; i < 8; ++i) {
            J[i] = o.J[i];
            levels[i] = o.levels[i];
        }
        affine = o.affine;
        edgeCut = o.edgeCut;
        edgeBox.x1 = o.edgeBox.x1;
        edgeBox.y1 = o.edgeBox.y1;
        edgeBox.x2 = o.edgeBox.x2;
        edgeBox.y2 = o.edgeBox.y2;

        return *this;
    }
#endif
} OfxsGPUTransformMatrix;

typedef struct OfxsGPUTransformParams
{
    OfxsGPUWindow win;
    OfxsGPUImageDesc srcDesc;
    OfxsGPUImageDesc dstDesc;
    OfxsGPUWindow bounds; // the source's bounds, the rectangle of the edge mode of the taps
    float bc[32]; // the (B, C) filters' weight polynomials (ofxsFilterBCPolynomialsOf), [t][k] as hi then lo
    int filter; // OFXS_GPU_FILTER_*
    int blackOutside; // 1: taps outside the bounds are black; 0: they repeat the edge pixels
    int deringing; // 1: each 1D interpolation of the filters with negative lobes (and Cubic) is clamped to its two
                   // nearest taps (eFilterClampNegative's Deringing)
    int clipNegative; // 1: negative results are 0 (eFilterClampNegative's Clamp)
    // the downscale paths (doc/gpu-filters.md, Sections 3.2, 4.3 and 5)
    float margin[2]; // the edge's margin, kOfxsFilterEdgeMargin, hi then lo
    float scalesDown2[2]; // the square of the width that scales down, (1 + kOfxsFilterScalesDownTolerance)^2, hi then lo
    OfxsGPUWindow rod; // the source's region of definition, which the edge reaches (OfxsFilterEdge::rod), and beyond
                       // which Exact's taps are black with Black Outside (ofxsFilterPrefilterTapIndex)
    int edgeGrows; // OfxsFilterEdge::grows
    float reach; // how far Supersampling's filter reaches beyond the footprint (ofxsFilterEdgeReach): 0 for Impulse and Box
    int downscale; // OFXS_GPU_DOWNSCALE_*: the path whose edge (edgeBox, the reach) and kernel these are
    int clampRange; // Exact with deringing: 1, the range of every tap (eFilterClampSourceRange's Clamp); 0, each pass
                    // to its taps' range (eFilterClampNegative's Deringing)
    int origin[2]; // the output pixel (x, y) whose centre's image is m.p0: the kernels' offsets are from it, so that a
                   // launch over a band of the window computes the positions of the whole window's launch (Section 7.3)
    OfxsGPUTransformMatrix m; // the transform, which the kernels copy to private memory for the device functions
} OfxsGPUTransformParams;

// The state planes of the motion blur (ofxsGPUMotionBlurPixel), each 4 floats per pixel
#define OFXS_GPU_MB_COUNTS 0 // the samples taken, the target count, the classes of the four channels (5 bits each)
#define OFXS_GPU_MB_F_HI 1 // each channel's sum of its samples' limits, finite part, times 2^-12: hi
#define OFXS_GPU_MB_F_LO 2 // lo
#define OFXS_GPU_MB_Q_HI 3 // each channel's sum of the float squares of its finite plain samples, times 2^-12: hi
#define OFXS_GPU_MB_Q_LO 4 // lo
#define OFXS_GPU_MB_INF 5 // each channel's limits' coefficient of infinity (OfxsGPUSum::m): the +inf limits' count
                          // minus the -inf ones', times 2^-12
#define OFXS_GPU_MB_PLANES 6

// ofxsGPUMotionBlurPixel (gpu/ofxsGPUTransform3x3.h, doc/gpu-filters.md, Section 8.2): one batch of the motion
// blur's samples over the launch window, the transforms in a table (buffer 3), each pixel's state in a scratch buffer
typedef struct OfxsGPUMotionBlurParams
{
    OfxsGPUWindow win;
    OfxsGPUTransformParams t; // the filter, the images and the path of every sample; t.m and t.win are not used
    int matrices; // the number of transforms in the table, N
    int maxIt; // N_max, floor(40 Motion Blur)
    int minIt; // N_min, max(13, floor(N_max / 3))
    int seed; // the bits of the unsigned floor(65536 Motion Blur), the constant of the pixels' seeds
    float maxErr2[2]; // the squared target error (Motion Blur / 1000)^2 times 2^-12, hi then lo (normalized samples)
    int path; // OFXS_GPU_DOWNSCALE_NONE, _SUPERSAMPLING, _EXACT or _FELINE: the samples' path, whose kernel runs
    int plain; // 1: Bilinear and Cubic without their limit (ofxsGPUInterpolateAs)
    int batch; // the samples per pixel of this launch, at most
    int first; // 1: the first launch: the state starts from no sample
    int last; // 1: the last launch: the pixels are written to dst (t.dstDesc), the state is not
    int stateX; // the pixel at index 0 of the state buffers
    int stateY;
    int stateStride; // the state's row stride, in pixels
    int statePlane; // the floats of one plane of the state (OFXS_GPU_MB_*)
} OfxsGPUMotionBlurParams;

// ofxsGPUTransformPixelMap (gpu/ofxsGPUTransformPixelMap.h): the copy of a pixel map, the source pixel (xx x + xy y
// + x0, yx x + yy y + y0) at output pixel (x, y) (Transform3x3PixelMap), clamped to the bounds without Black Outside
typedef struct OfxsGPUPixelMapParams
{
    OfxsGPUWindow win;
    OfxsGPUImageDesc srcDesc;
    OfxsGPUImageDesc dstDesc;
    int xx;
    int xy;
    int yx;
    int yy;
    int x0;
    int y0;
    int blackOutside;
    int clipNegative;
} OfxsGPUPixelMapParams;

// ofxsGPUProbeSubnormals (Section 8.4): a launch of one work item
typedef struct OfxsGPUProbeParams
{
    OfxsGPUWindow win;
} OfxsGPUProbeParams;

#endif // openfx_supportext_gpu_ofxsGPUParams_h
