// The test kernels of the GPU layer's tests (doc/gpu-layer.md, Section 11), in the kernel dialect, for every backend
// (functional_gpu_reference runs them as C++, functional_gpu_dialect compiles them as OpenCL C and MSL):
// - sxGPUTestPixel: the pixel functions that ofxsGPUCopyMaskMix doesn't reach through the copier, ofxsGPUUnPremult,
//   ofxsGPUPremultMaskMixPix and ofxsGPUMaskMixPix, with every Mix clamp, against loops over ofxsUnPremult,
//   ofxsPremultMaskMixPix and ofxsMaskMixPix;
// - sxGPUTestIEEE: isnan, isinf, isfinite, comparisons with NaN, copysign on zeros, fma and division by zero, which
//   behave as IEEE 754 says only without fast math;
// - sxGPUTestRounding: the products and sums of pairs through ofxsGPUTwoProd and ofxsGPUTwoSum, which give the exact
//   rounding errors only when the device rounds to nearest (gpu_rounding_cases.h);
// - sxGPUTestLayout: reads every field of the parameter blocks back, so that a block laid out differently on a
//   device than on the host fails;
// - sxGPUTestTable: reads two program-scope tables, one in each spelling of OFXS_GPU_TABLE, directly and through
//   an OFXS_GPU_CONSTANT pointer, so that a table that a backend stores or reads wrongly fails;
// - sxGPUTestMath: the math functions of the dialect that aren't exact (exp, exp2, log, log2, pow, sin, cos, atan2,
//   fmod, sinpi, cospi) and sqrt, on an array of inputs, against the CPU's (gpu_runtime.cpp);
// - sxGPUTestPow: ofxsGPUFFPow (gpu/ofxsGPUPow.h) and the plain pow, on an array of inputs (gpu_pow_cases.h);
// - sxGPUTestBusy: a loop of a given length per pixel, for the time of a render's return against its kernel's.
#ifndef SX_TEST_GPU_TEST_KERNELS_H
#define SX_TEST_GPU_TEST_KERNELS_H

#include "ofxsGPUBasics.h"
#include "ofxsGPUPow.h"

typedef struct SxGPUPixelParams
{
    OfxsGPUWindow win;
    OfxsGPUImageDesc srcDesc; // the input pixel (ofxsUnPremult's srcPix, and the mix's source)
    OfxsGPUImageDesc maskDesc;
    OfxsGPUImageDesc unpDesc; // float RGBA: ofxsGPUUnPremult
    OfxsGPUImageDesc dstDesc; // ofxsGPUPremultMaskMixPix, with src's depth and components
    OfxsGPUImageDesc dst2Desc; // ofxsGPUMaskMixPix of the unpremultiplied pixel times maxValue
    OfxsGPUMaskMixParams mm;
} SxGPUPixelParams;

// buffers: 1 src, 2 mask, 3 unp, 4 dst, 5 dst2
OFXS_GPU_KERNEL(sxGPUTestPixel)(OFXS_GPU_ARG_PARAMS(SxGPUPixelParams, p),
                                OFXS_GPU_ARG_BUFFER(const OFXS_GPU_UINT8, src, 1),
                                OFXS_GPU_ARG_BUFFER(const OFXS_GPU_UINT8, mask, 2),
                                OFXS_GPU_ARG_BUFFER(OFXS_GPU_UINT8, unpBuf, 3),
                                OFXS_GPU_ARG_BUFFER(OFXS_GPU_UINT8, dst, 4),
                                OFXS_GPU_ARG_BUFFER(OFXS_GPU_UINT8, dst2, 5) OFXS_GPU_KERNEL_IDS)
{
    const int x = p->win.x1 + OFXS_GPU_ID_X;
    const int y = p->win.y1 + OFXS_GPU_ID_Y;

    if ( (x >= p->win.x2) || (y >= p->win.y2) ) {
        return;
    }
    const int n = p->srcDesc.nComponents;
    const float maxValue = ofxsGPUMaxValue(p->srcDesc.depth);
    float raw[4];
    const int has = ofxsGPUFetchPixelRaw(&p->srcDesc, src, x, y, raw);
    float unp[4];
    ofxsGPUUnPremult(raw, has, n, maxValue, p->mm.premult, p->mm.premultInvert, p->mm.premultRule, unp);
    for (int c = 0; c < 4; ++c) {
        ofxsGPUStore(&p->unpDesc, unpBuf, x, y, c, unp[c]);
    }
    const float maskValue = p->mm.domask ? ofxsGPUMaskSample(&p->maskDesc, mask, x, y) : 0.f;
    float res[4];
    ofxsGPUPremultMaskMixPix(&p->mm, unp, n, maxValue, has, raw, maskValue, res);
    float tmp[4];
    for (int c = 0; c < 4; ++c) {
        tmp[c] = unp[c] * maxValue;
    }
    float res2[4];
    ofxsGPUMaskMixPix(&p->mm, tmp, n, has, raw, maskValue, res2);
    for (int c = 0; c < n; ++c) {
        ofxsGPUStore(&p->dstDesc, dst, x, y, c, res[c]);
        ofxsGPUStore(&p->dst2Desc, dst2, x, y, c, res2[c]);
    }
}

// buffers: 1 the inputs {0, 1, -1, 1 + 2^-12}, read at run time so that nothing is folded at compile time; 2 seven
// results, each 1 where the backend follows IEEE 754
OFXS_GPU_KERNEL(sxGPUTestIEEE)(OFXS_GPU_ARG_PARAMS(OfxsGPUProbeParams, p),
                               OFXS_GPU_ARG_BUFFER(const float, values, 1),
                               OFXS_GPU_ARG_BUFFER(int, res, 2) OFXS_GPU_KERNEL_IDS)
{
    if ( (OFXS_GPU_ID_X != 0) || (OFXS_GPU_ID_Y != 0) || (p->win.x1 >= p->win.x2) ) {
        return;
    }
    const float zero = values[0];
    const float one = values[1];
    const float minusOne = values[2];
    const float a = values[3];
    const float vNaN = zero / zero;
    const float vInf = one / zero;
    const float vMinusInf = minusOne / zero;
    const float aa = a * a;
    res[0] = isnan(vNaN) ? 1 : 0;
    res[1] = ( isinf(vInf) && (vInf > 0.f) && isinf(vMinusInf) && (vMinusInf < 0.f) ) ? 1 : 0;
    res[2] = ( !(vNaN < one) && !(vNaN > one) && !(vNaN == vNaN) && (vNaN != vNaN) && !(vNaN <= vNaN) ) ? 1 : 0;
    res[3] = ( signbit( copysign(zero, minusOne) ) && !signbit( copysign(zero, one) ) ) ? 1 : 0;
    res[4] = (fma(a, a, -aa) == 5.9604644775390625e-8f) ? 1 : 0; // 2^-24: the rounding error of a a, exactly
    res[5] = ( isfinite(one) && !isfinite(vInf) && !isfinite(vNaN) && !isinf(vNaN) ) ? 1 : 0;
    res[6] = ( (zero * vInf != zero * vInf) && (vInf - vInf != vInf - vInf) ) ? 1 : 0; // 0 vInf and vInf - vInf are NaN
}

// buffers: 1 the pairs a0 b0 a1 b1 ..., 2 for each pair the high and low parts of its product, then of its sum; the
// window's x range is the pairs' indices
OFXS_GPU_KERNEL(sxGPUTestRounding)(OFXS_GPU_ARG_PARAMS(OfxsGPUProbeParams, p),
                                   OFXS_GPU_ARG_BUFFER(const float, pairs, 1),
                                   OFXS_GPU_ARG_BUFFER(float, res, 2) OFXS_GPU_KERNEL_IDS)
{
    const int i = p->win.x1 + OFXS_GPU_ID_X;

    if ( (OFXS_GPU_ID_Y != 0) || (i >= p->win.x2) ) {
        return;
    }
    const OfxsGPUFF prod = ofxsGPUTwoProd(pairs[2 * i], pairs[2 * i + 1]);
    const OfxsGPUFF sum = ofxsGPUTwoSum(pairs[2 * i], pairs[2 * i + 1]);
    res[4 * i] = prod.hi;
    res[4 * i + 1] = prod.lo;
    res[4 * i + 2] = sum.hi;
    res[4 * i + 3] = sum.lo;
}

// buffers: 1 the int fields of the three blocks, 2 their float fields, in declaration order (a block per launch: the
// copy block, then the 1D pass's, then the gather's, at offsets 0, 64 and 128 of buffer 1 and 0, 4, 8 of buffer 2)
OFXS_GPU_FUNC int
sxGPULayoutWindow(OfxsGPUWindow w,
                  OFXS_GPU_GLOBAL int* out,
                  int i)
{
    out[i] = w.x1;
    out[i + 1] = w.y1;
    out[i + 2] = w.x2;
    out[i + 3] = w.y2;

    return i + 4;
}

OFXS_GPU_FUNC int
sxGPULayoutDesc(OFXS_GPU_CONSTANT const OfxsGPUImageDesc* d,
                OFXS_GPU_GLOBAL int* out,
                int i)
{
    out[i] = d->x1;
    out[i + 1] = d->y1;
    out[i + 2] = d->x2;
    out[i + 3] = d->y2;
    out[i + 4] = d->rowStride;
    out[i + 5] = d->nComponents;
    out[i + 6] = d->depth;
    out[i + 7] = d->present;

    return i + 8;
}

OFXS_GPU_KERNEL(sxGPUTestLayoutCopy)(OFXS_GPU_ARG_PARAMS(OfxsGPUCopyParams, p),
                                     OFXS_GPU_ARG_BUFFER(int, ints, 1),
                                     OFXS_GPU_ARG_BUFFER(float, floats, 2) OFXS_GPU_KERNEL_IDS)
{
    if ( (OFXS_GPU_ID_X != 0) || (OFXS_GPU_ID_Y != 0) ) {
        return;
    }
    int i = sxGPULayoutWindow(p->win, ints, 0);
    i = sxGPULayoutDesc(&p->srcDesc, ints, i);
    i = sxGPULayoutDesc(&p->origDesc, ints, i);
    i = sxGPULayoutDesc(&p->maskDesc, ints, i);
    i = sxGPULayoutDesc(&p->dstDesc, ints, i);
    ints[i] = p->srcBoundary;
    ints[i + 1] = p->mm.premult;
    ints[i + 2] = p->mm.premultChannel;
    ints[i + 3] = p->mm.premultInvert;
    ints[i + 4] = p->mm.premultRule;
    ints[i + 5] = p->mm.domask;
    ints[i + 6] = p->mm.maskInvert;
    ints[i + 7] = p->mm.maskFringe;
    ints[i + 8] = p->mm.maskClamp;
    ints[i + 9] = p->mm.mixClamp;
    floats[0] = p->mm.mix;
}

OFXS_GPU_KERNEL(sxGPUTestLayoutFilter1D)(OFXS_GPU_ARG_PARAMS(OfxsGPUFilter1DParams, p),
                                         OFXS_GPU_ARG_BUFFER(int, ints, 1),
                                         OFXS_GPU_ARG_BUFFER(float, floats, 2) OFXS_GPU_KERNEL_IDS)
{
    if ( (OFXS_GPU_ID_X != 0) || (OFXS_GPU_ID_Y != 0) ) {
        return;
    }
    int i = sxGPULayoutWindow(p->win, ints, 64);
    i = sxGPULayoutDesc(&p->srcDesc, ints, i);
    i = sxGPULayoutDesc(&p->dstDesc, ints, i);
    i = sxGPULayoutWindow(p->edgeRect, ints, i);
    ints[i] = p->edge;
    ints[i + 1] = p->axis;
    ints[i + 2] = p->radius;
    ints[i + 3] = p->reduction;
    ints[i + 4] = p->reverseOrder;
    floats[4] = p->scaleUp;
}

OFXS_GPU_KERNEL(sxGPUTestLayoutGather2D)(OFXS_GPU_ARG_PARAMS(OfxsGPUGather2DParams, p),
                                         OFXS_GPU_ARG_BUFFER(int, ints, 1),
                                         OFXS_GPU_ARG_BUFFER(float, floats, 2) OFXS_GPU_KERNEL_IDS)
{
    if ( (OFXS_GPU_ID_X != 0) || (OFXS_GPU_ID_Y != 0) ) {
        return;
    }
    int i = sxGPULayoutWindow(p->win, ints, 128);
    i = sxGPULayoutDesc(&p->srcDesc, ints, i);
    i = sxGPULayoutDesc(&p->dstDesc, ints, i);
    i = sxGPULayoutWindow(p->edgeRect, ints, i);
    ints[i] = p->edge;
    ints[i + 1] = p->nTaps;
    floats[8] = p->scaleUp;
}

// the two spellings of OFXS_GPU_TABLE (doc/gpu-layer.md, Section 3.2), with values whose every bit matters, compared
// bit for bit; none is +0, the value of the zero-filled output, so an unwritten result fails
OFXS_GPU_TABLE float kSxGPUTestTable[4] = { 0.1f, -0.333333343f, 3.40282347e+38f, 1.17549435e-38f };
OFXS_GPU_TABLE const float kSxGPUTestConstTable[4] = { 16777215.f, -2.5f, 1e-30f, -0.f };

OFXS_GPU_FUNC float
sxGPUTableAt(OFXS_GPU_CONSTANT const float* t,
             int i)
{
    return t[i];
}

// buffers: 1 the start index s, read at run time so that nothing is folded at compile time; 2 eight results: for k
// from 0 to 3, kSxGPUTestTable[(s + k) & 3] read directly, then kSxGPUTestConstTable[(s + k) & 3] through
// sxGPUTableAt
OFXS_GPU_KERNEL(sxGPUTestTable)(OFXS_GPU_ARG_PARAMS(OfxsGPUProbeParams, p),
                                OFXS_GPU_ARG_BUFFER(const int, start, 1),
                                OFXS_GPU_ARG_BUFFER(float, out, 2) OFXS_GPU_KERNEL_IDS)
{
    if ( (OFXS_GPU_ID_X != 0) || (OFXS_GPU_ID_Y != 0) || (p->win.x1 >= p->win.x2) ) {
        return;
    }
    for (int k = 0; k < 4; ++k) {
        const int i = (start[0] + k) & 3;
        out[k] = kSxGPUTestTable[i];
        out[4 + k] = sxGPUTableAt(kSxGPUTestConstTable, i);
    }
}

// the number of results of sxGPUTestMath per input
#define SX_GPU_TEST_MATH_RESULTS 13

// buffers: 1 and 2 the inputs x and y, one per work item of the window, row after row; 3 for input i the
// results 13 i to 13 i + 12: exp(x), exp2(x), log(x), log2(x), pow(x, y), sin(x), cos(x), atan2(x, y), fmod(x, y),
// sqrt(x), the division x / y, which the kernels' unpremultiply rules use (correctly rounded on every backend), and
// sinpi(x) and cospi(x)
OFXS_GPU_KERNEL(sxGPUTestMath)(OFXS_GPU_ARG_PARAMS(OfxsGPUProbeParams, p),
                               OFXS_GPU_ARG_BUFFER(const float, xs, 1),
                               OFXS_GPU_ARG_BUFFER(const float, ys, 2),
                               OFXS_GPU_ARG_BUFFER(float, out, 3) OFXS_GPU_KERNEL_IDS)
{
    const int w = p->win.x2 - p->win.x1;

    if ( (OFXS_GPU_ID_X >= w) || (OFXS_GPU_ID_Y >= p->win.y2 - p->win.y1) ) {
        return;
    }
    const int i = OFXS_GPU_ID_Y * w + OFXS_GPU_ID_X;
    const float x = xs[i];
    const float y = ys[i];
    OFXS_GPU_GLOBAL float* r = out + SX_GPU_TEST_MATH_RESULTS * i;
    r[0] = exp(x);
    r[1] = exp2(x);
    r[2] = log(x);
    r[3] = log2(x);
    r[4] = pow(x, y);
    r[5] = sin(x);
    r[6] = cos(x);
    r[7] = atan2(x, y);
    r[8] = fmod(x, y);
    r[9] = sqrt(x);
    r[10] = x / y;
    r[11] = sinpi(x);
    r[12] = cospi(x);
}

// buffers: 1 the inputs, 4 floats (x.hi, x.lo, y.hi, y.lo) per pixel of the window, rows of its width; 2 for each,
// ofxsGPUFFPow(x, y) and pow(x.hi, y.hi)
OFXS_GPU_KERNEL(sxGPUTestPow)(OFXS_GPU_ARG_PARAMS(OfxsGPUProbeParams, p),
                              OFXS_GPU_ARG_BUFFER(const float, xy, 1),
                              OFXS_GPU_ARG_BUFFER(float, out, 2) OFXS_GPU_KERNEL_IDS)
{
    const int w = p->win.x2 - p->win.x1;

    if ( (OFXS_GPU_ID_X >= w) || (OFXS_GPU_ID_Y >= p->win.y2 - p->win.y1) ) {
        return;
    }
    const int i = OFXS_GPU_ID_Y * w + OFXS_GPU_ID_X;
    OFXS_GPU_GLOBAL const float* a = xy + 4 * i;
    out[2 * i] = ofxsGPUFFPow( ofxsGPUMakeFF(a[0], a[1]), ofxsGPUMakeFF(a[2], a[3]) );
    out[2 * i + 1] = pow(a[0], a[2]);
}

typedef struct SxGPUBusyParams
{
    OfxsGPUWindow win;
    int iterations;
} SxGPUBusyParams;

// buffers: 1 one float per pixel of the window, rows of its width
OFXS_GPU_KERNEL(sxGPUTestBusy)(OFXS_GPU_ARG_PARAMS(SxGPUBusyParams, p),
                               OFXS_GPU_ARG_BUFFER(float, out, 1) OFXS_GPU_KERNEL_IDS)
{
    const int x = p->win.x1 + OFXS_GPU_ID_X;
    const int y = p->win.y1 + OFXS_GPU_ID_Y;

    if ( (x >= p->win.x2) || (y >= p->win.y2) ) {
        return;
    }
    float a = (float)x * 1e-3f;
    for (int i = 0; i < p->iterations; ++i) {
        a = a * 0.999f + 1e-3f * (float)i;
    }
    out[(y - p->win.y1) * (p->win.x2 - p->win.x1) + (x - p->win.x1)] = a;
}

#endif // SX_TEST_GPU_TEST_KERNELS_H
