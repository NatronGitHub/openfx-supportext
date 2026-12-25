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
 * The host side of SupportExt's GPU layer (doc/gpu-layer.md, Section 6), plain C++, in namespace OFX. This first
 * part holds what the host code and the C++ reference tests share with the kernels:
 * - the checks of the parameter blocks' layout (gpu/ofxsGPUParams.h, Section 4.1), and of the codes of their enums
 *   against ofxsMaskMix.h's;
 * - the weight and tap tables of the sums (Sections 4.1 and 8.2): weights computed in double, scaled by 2^-s so that
 *   their magnitudes sum to at most 1, and split into float pairs hi + lo; the kernel multiplies the sum back by the
 *   exact float scaleUp = 2^s;
 * - the first pass of a two-pass separable filter (Section 9.4).
 * The device layer (API choice, render object, buffers, program cache, errors) comes with the backends.
 */

#ifndef openfx_supportext_ofxsGPU_h
#define openfx_supportext_ofxsGPU_h

#include <algorithm>
#include <cmath>
#include <cstddef> // offsetof
#include <cstdint>
#include <optional>
#include <vector>

#include "ofxCore.h" // OfxRectI
#include "ofxsMaskMix.h" // the enums whose codes the blocks carry

#include "gpu/ofxsGPUParams.h"

// the layout of the blocks, identical on the host and in every device language: 4-byte members, no padding
static_assert(sizeof(OfxsGPUWindow) == 16 && offsetof(OfxsGPUWindow, x1) == 0 && offsetof(OfxsGPUWindow, y1) == 4 &&
              offsetof(OfxsGPUWindow, x2) == 8 && offsetof(OfxsGPUWindow, y2) == 12, "OfxsGPUWindow layout");
static_assert(sizeof(OfxsGPUImageDesc) == 32 && offsetof(OfxsGPUImageDesc, x1) == 0 &&
              offsetof(OfxsGPUImageDesc, y1) == 4 && offsetof(OfxsGPUImageDesc, x2) == 8 &&
              offsetof(OfxsGPUImageDesc, y2) == 12 && offsetof(OfxsGPUImageDesc, rowStride) == 16 &&
              offsetof(OfxsGPUImageDesc, nComponents) == 20 && offsetof(OfxsGPUImageDesc, depth) == 24 &&
              offsetof(OfxsGPUImageDesc, present) == 28, "OfxsGPUImageDesc layout");
static_assert(sizeof(OfxsGPUMaskMixParams) == 40 && offsetof(OfxsGPUMaskMixParams, premult) == 0 &&
              offsetof(OfxsGPUMaskMixParams, premultChannel) == 4 && offsetof(OfxsGPUMaskMixParams, premultInvert) == 8 &&
              offsetof(OfxsGPUMaskMixParams, premultRule) == 12 && offsetof(OfxsGPUMaskMixParams, domask) == 16 &&
              offsetof(OfxsGPUMaskMixParams, maskInvert) == 20 && offsetof(OfxsGPUMaskMixParams, maskFringe) == 24 &&
              offsetof(OfxsGPUMaskMixParams, maskClamp) == 28 && offsetof(OfxsGPUMaskMixParams, mixClamp) == 32 &&
              offsetof(OfxsGPUMaskMixParams, mix) == 36, "OfxsGPUMaskMixParams layout");
static_assert(sizeof(OfxsGPUCopyParams) == 188 && offsetof(OfxsGPUCopyParams, win) == 0 &&
              offsetof(OfxsGPUCopyParams, srcDesc) == 16 && offsetof(OfxsGPUCopyParams, origDesc) == 48 &&
              offsetof(OfxsGPUCopyParams, maskDesc) == 80 && offsetof(OfxsGPUCopyParams, dstDesc) == 112 &&
              offsetof(OfxsGPUCopyParams, srcBoundary) == 144 && offsetof(OfxsGPUCopyParams, mm) == 148,
              "OfxsGPUCopyParams layout");
static_assert(sizeof(OfxsGPUWeight) == 8 && offsetof(OfxsGPUWeight, hi) == 0 && offsetof(OfxsGPUWeight, lo) == 4,
              "OfxsGPUWeight layout");
static_assert(sizeof(OfxsGPUTap) == 16 && offsetof(OfxsGPUTap, dx) == 0 && offsetof(OfxsGPUTap, dy) == 4 &&
              offsetof(OfxsGPUTap, hi) == 8 && offsetof(OfxsGPUTap, lo) == 12, "OfxsGPUTap layout");
static_assert(sizeof(OfxsGPUFilter1DParams) == 120 && offsetof(OfxsGPUFilter1DParams, win) == 0 &&
              offsetof(OfxsGPUFilter1DParams, srcDesc) == 16 && offsetof(OfxsGPUFilter1DParams, dstDesc) == 48 &&
              offsetof(OfxsGPUFilter1DParams, edgeRect) == 80 && offsetof(OfxsGPUFilter1DParams, edge) == 96 &&
              offsetof(OfxsGPUFilter1DParams, axis) == 100 && offsetof(OfxsGPUFilter1DParams, radius) == 104 &&
              offsetof(OfxsGPUFilter1DParams, reduction) == 108 && offsetof(OfxsGPUFilter1DParams, reverseOrder) == 112 &&
              offsetof(OfxsGPUFilter1DParams, scaleUp) == 116, "OfxsGPUFilter1DParams layout");
static_assert(sizeof(OfxsGPUGather2DParams) == 108 && offsetof(OfxsGPUGather2DParams, win) == 0 &&
              offsetof(OfxsGPUGather2DParams, srcDesc) == 16 && offsetof(OfxsGPUGather2DParams, dstDesc) == 48 &&
              offsetof(OfxsGPUGather2DParams, edgeRect) == 80 && offsetof(OfxsGPUGather2DParams, edge) == 96 &&
              offsetof(OfxsGPUGather2DParams, nTaps) == 100 && offsetof(OfxsGPUGather2DParams, scaleUp) == 104,
              "OfxsGPUGather2DParams layout");
static_assert(sizeof(OfxsGPUProbeParams) == 16 && offsetof(OfxsGPUProbeParams, win) == 0, "OfxsGPUProbeParams layout");
// Apple's guidance for setBytes, and far within OpenCL's minimum constant buffer size (64 KB)
static_assert(sizeof(OfxsGPUCopyParams) < 4096 && sizeof(OfxsGPUFilter1DParams) < 4096 &&
              sizeof(OfxsGPUGather2DParams) < 4096, "parameter blocks under 4 KB");

// the codes of OfxsGPUMaskMixParams are the values of the CPU enums
static_assert(static_cast<int>(OFX::PremultRuleEnum::ePremultRuleLegacy) == OFXS_GPU_PREMULT_RULE_LEGACY &&
              static_cast<int>(OFX::PremultRuleEnum::ePremultRuleReference) == OFXS_GPU_PREMULT_RULE_REFERENCE,
              "PremultRuleEnum codes");
static_assert(static_cast<int>(OFX::MaskClampEnum::eMaskClampNone) == OFXS_GPU_MASK_CLAMP_NONE &&
              static_cast<int>(OFX::MaskClampEnum::eMaskClampWeight) == OFXS_GPU_MASK_CLAMP_WEIGHT &&
              static_cast<int>(OFX::MaskClampEnum::eMaskClampMask) == OFXS_GPU_MASK_CLAMP_MASK, "MaskClampEnum codes");
static_assert(static_cast<int>(OFX::MixClampEnum::eMixClamp) == OFXS_GPU_MIX_CLAMP &&
              static_cast<int>(OFX::MixClampEnum::eMixClampWeight) == OFXS_GPU_MIX_CLAMP_WEIGHT &&
              static_cast<int>(OFX::MixClampEnum::eMixClampNone) == OFXS_GPU_MIX_CLAMP_NONE, "MixClampEnum codes");

namespace OFX {
/// A tap of a 2D gather, its weight computed in double (ofxsGPUTapTable)
struct GPUTapWeight
{
    int dx;
    int dy;
    double w;
};

/// The exponent s of the weights whose magnitudes sum to sumAbs (Section 8.2): 0 for sumAbs = 0, else the smallest
/// s >= 0 with 2^s >= 2 sumAbs, one bit of headroom, so that the float-float operations of a sum of taps up to
/// FLT_MAX can't overflow. None, where the render fails with kOfxStatGPURenderFailed, if sumAbs is not finite or
/// s > 127, where 2^s is not a float (sumAbs > 2^126).
inline std::optional<int>
ofxsGPUWeightExponent(double sumAbs)
{
    if ( !std::isfinite(sumAbs) ) {
        return std::nullopt;
    }
    if (sumAbs == 0.) {
        return 0;
    }
    int e = 0;
    const double m = std::frexp(sumAbs, &e); // sumAbs = m 2^e, m in [0.5, 1): 2 sumAbs = m 2^(e + 1)
    const int k = (std::max)(0, (m == 0.5) ? e : e + 1);
    if (k > 127) {
        return std::nullopt;
    }

    return k;
}

/// The weight w scaled by 2^-s, as hi + lo: hi = float(w 2^-s), lo = float(w 2^-s - hi), about 48 bits of w
inline OfxsGPUWeight
ofxsGPUSplitWeight(double w,
                   int s)
{
    const double v = std::ldexp(w, -s);
    const float hi = static_cast<float>(v);
    OfxsGPUWeight r;

    r.hi = hi;
    r.lo = static_cast<float>(v - hi);

    return r;
}

/// The table of ofxsGPUFilter1D (weights[0] is the weight of offset -radius) and its scaleUp = 2^s
struct GPUWeightTable
{
    std::vector<OfxsGPUWeight> weights;
    float scaleUp;
};

/// The table of ofxsGPUFilter1D for the weights w, or none if they can't be scaled (ofxsGPUWeightExponent)
inline std::optional<GPUWeightTable>
ofxsGPUWeightTable(const std::vector<double>& w)
{
    double sumAbs = 0.;
    for (double v : w) {
        sumAbs += std::fabs(v);
    }
    const std::optional<int> s = ofxsGPUWeightExponent(sumAbs);
    if (!s) {
        return std::nullopt;
    }
    GPUWeightTable t;
    for (double v : w) {
        t.weights.push_back( ofxsGPUSplitWeight(v, *s) );
    }
    t.scaleUp = std::ldexp(1.f, *s);

    return t;
}

/// The table of ofxsGPUGather2D (its taps in their order) and its scaleUp = 2^s
struct GPUTapTable
{
    std::vector<OfxsGPUTap> taps;
    float scaleUp;
};

/// The table of ofxsGPUGather2D for the taps, or none if their weights can't be scaled (as ofxsGPUWeightTable)
inline std::optional<GPUTapTable>
ofxsGPUTapTable(const std::vector<GPUTapWeight>& taps)
{
    double sumAbs = 0.;
    for (const GPUTapWeight& t : taps) {
        sumAbs += std::fabs(t.w);
    }
    const std::optional<int> s = ofxsGPUWeightExponent(sumAbs);
    if (!s) {
        return std::nullopt;
    }
    GPUTapTable table;
    for (const GPUTapWeight& t : taps) {
        const OfxsGPUWeight w = ofxsGPUSplitWeight(t.w, *s);
        OfxsGPUTap tap;
        tap.dx = t.dx;
        tap.dy = t.dy;
        tap.hi = w.hi;
        tap.lo = w.lo;
        table.taps.push_back(tap);
    }
    table.scaleUp = std::ldexp(1.f, *s);

    return table;
}

/// The window of the first, horizontal, pass of a two-pass separable filter of radius radius over renderWindow
/// (Section 9.4), whose edge rectangle is edgeRect, on a source with the bounds srcBounds: the columns of
/// renderWindow, and the rows that the second pass reads. The first pass uses edgeRect, as the single pass and the
/// gather do. Its float output, whose bounds are that window, is the second pass's source, with those bounds as its
/// edge rectangle: with OFXS_GPU_EDGE_NEAREST, the window's rows are those of edgeRect that the second pass's taps
/// reach after clamping, rows outside srcBounds included (they are black), so that the second pass clamps its rows
/// to them as the single pass clamps to edgeRect; with OFXS_GPU_EDGE_BLACK, they are also limited to srcBounds,
/// since the rows outside it are black either way, and the second pass reads the rows outside the window as black.
/// The window is empty where every output sample is 0.
inline OfxRectI
ofxsGPUSeparableFirstPass(const OfxRectI& renderWindow,
                          const OfxRectI& edgeRect,
                          const OfxRectI& srcBounds,
                          int radius,
                          int edge)
{
    OfxRectI window;

    window.x1 = renderWindow.x1;
    window.x2 = renderWindow.x2;
    window.y1 = window.y2 = renderWindow.y1; // empty
    std::int64_t e1 = edgeRect.y1; // ES.103: 64 bits
    std::int64_t e2 = edgeRect.y2;
    if (edge != OFXS_GPU_EDGE_NEAREST) {
        e1 = (std::max)( e1, static_cast<std::int64_t>(srcBounds.y1) );
        e2 = (std::min)( e2, static_cast<std::int64_t>(srcBounds.y2) );
    }
    if ( (e1 >= e2) || (edgeRect.x1 >= edgeRect.x2) || (srcBounds.x1 >= srcBounds.x2) || (srcBounds.y1 >= srcBounds.y2) ||
         (renderWindow.x1 >= renderWindow.x2) || (renderWindow.y1 >= renderWindow.y2) ) {
        return window;
    }
    const std::int64_t lo = static_cast<std::int64_t>(renderWindow.y1) - radius;
    const std::int64_t hi = static_cast<std::int64_t>(renderWindow.y2) + radius;
    std::int64_t y1 = 0;
    std::int64_t y2 = 0;
    if (edge == OFXS_GPU_EDGE_NEAREST) {
        y1 = (std::max)( e1, (std::min)(lo, e2 - 1) );
        y2 = (std::max)( e1, (std::min)(hi - 1, e2 - 1) ) + 1;
    } else {
        y1 = (std::max)(e1, lo);
        y2 = (std::min)(e2, hi);
    }
    if (y1 < y2) {
        window.y1 = static_cast<int>(y1);
        window.y2 = static_cast<int>(y2);
    }

    return window;
}
} // namespace OFX

#endif // openfx_supportext_ofxsGPU_h
