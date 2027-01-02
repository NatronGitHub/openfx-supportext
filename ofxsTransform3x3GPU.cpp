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

// transform3x3ProcessGPU (ofxsTransform3x3GPU.h, doc/gpu-filters.md, Section 8)

#include "ofxsTransform3x3GPU.h"
#include "ofxsTransform3x3.h" // Transform3x3Detail::gGPU

#include <algorithm>

#include <cmath>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

// the render's programs (the component TRANSFORM3X3_GPU of cmake/SupportExt.cmake, transform3x3Kernels())
OFXS_GPU_DECLARE_KERNELS(ofxsTransform3x3Kernels)
OFXS_GPU_DECLARE_KERNELS(ofxsTransform3x3KernelsSuper)
OFXS_GPU_DECLARE_KERNELS(ofxsTransform3x3KernelsExact)
OFXS_GPU_DECLARE_KERNELS(ofxsTransform3x3KernelsFeline)
OFXS_GPU_DECLARE_KERNELS(ofxsTransform3x3KernelsMotionBlurNone)
OFXS_GPU_DECLARE_KERNELS(ofxsTransform3x3KernelsMotionBlurSuper)
OFXS_GPU_DECLARE_KERNELS(ofxsTransform3x3KernelsMotionBlurExact)
OFXS_GPU_DECLARE_KERNELS(ofxsTransform3x3KernelsMotionBlurFeline)

namespace OFX {
namespace {
// the per-pixel kernel of path
const char*
kernelOf(FilterDownscaleEnum path)
{
    switch (path) {
    case eFilterDownscaleExact:
        return "ofxsGPUTransformExact";
    case eFilterDownscaleFeline:
        return "ofxsGPUTransformFeline";
    case eFilterDownscaleSupersampling:
        return "ofxsGPUTransformSuper";
    default:
        return "ofxsGPUTransformNone";
    }
}

// the motion blur's kernel of the samples' path (OfxsGPUMotionBlurParams::path)
const char*
motionBlurKernelOf(int path)
{
    switch (path) {
    case OFXS_GPU_DOWNSCALE_EXACT:
        return "ofxsGPUTransformMotionBlurExact";
    case OFXS_GPU_DOWNSCALE_FELINE:
        return "ofxsGPUTransformMotionBlurFeline";
    case OFXS_GPU_DOWNSCALE_SUPERSAMPLING:
        return "ofxsGPUTransformMotionBlurSuper";
    default:
        return "ofxsGPUTransformMotionBlurNone";
    }
}

template <class Out>
void
motionBlurLaunches(GPURender& render,
                   OfxsGPUMotionBlurParams mb,
                   const GPUImage& src,
                   const Out& out,
                   const GPUBuffer& matrices,
                   const std::vector<OfxRectI>& bands,
                   int samples)
{
    const char* const kernel = motionBlurKernelOf(mb.path);
    const int launches = (samples + mb.batch - 1) / mb.batch;
    int width = 1, height = 1;
    if (launches > 1) {
        for (const OfxRectI& band : bands) {
            width = (std::max)(width, band.x2 - band.x1);
            height = (std::max)(height, band.y2 - band.y1);
        }
    }
    const OfxRectI stateBounds = { 0, 0, width, height * OFXS_GPU_MB_PLANES };
    const GPUBuffer state = render.scratch(stateBounds, 4);
    mb.stateStride = state.desc().rowStride / 4;
    mb.statePlane = state.desc().rowStride * height;
    for (const OfxRectI& band : bands) {
        mb.stateX = band.x1;
        mb.stateY = band.y1;
        for (int l = 0; l < launches; ++l) {
            mb.first = (l == 0) ? 1 : 0;
            mb.last = (l == launches - 1) ? 1 : 0;
            render.launch(transform3x3Kernels(kernel), kernel, mb, { src, ofxsGPUOutput(out), matrices, state }, band);
            render.endGroup();
        }
    }
}
} // namespace

const GPUKernelSource&
transform3x3Kernels(const char* kernel)
{
    struct Program
    {
        const char* kernel;
        const GPUKernelSource* source;
    };
    static const Program kPrograms[] = {
        { "ofxsGPUTransformNone", &GPUKernels::ofxsTransform3x3Kernels },
        { "ofxsGPUTransformPixelMap", &GPUKernels::ofxsTransform3x3Kernels },
        { "ofxsGPUCopyMaskMix", &GPUKernels::ofxsTransform3x3Kernels },
        { "ofxsGPUFilter1D", &GPUKernels::ofxsTransform3x3Kernels },
        { "ofxsGPUGather2D", &GPUKernels::ofxsTransform3x3Kernels },
        { "ofxsGPUProbeSubnormals", &GPUKernels::ofxsTransform3x3Kernels },
        { "ofxsGPUTransformSuper", &GPUKernels::ofxsTransform3x3KernelsSuper },
        { "ofxsGPUTransformExact", &GPUKernels::ofxsTransform3x3KernelsExact },
        { "ofxsGPUTransformFeline", &GPUKernels::ofxsTransform3x3KernelsFeline },
        { "ofxsGPUTransformMotionBlurNone", &GPUKernels::ofxsTransform3x3KernelsMotionBlurNone },
        { "ofxsGPUTransformMotionBlurSuper", &GPUKernels::ofxsTransform3x3KernelsMotionBlurSuper },
        { "ofxsGPUTransformMotionBlurExact", &GPUKernels::ofxsTransform3x3KernelsMotionBlurExact },
        { "ofxsGPUTransformMotionBlurFeline", &GPUKernels::ofxsTransform3x3KernelsMotionBlurFeline },
    };

    for (const Program& p : kPrograms) {
        if (std::strcmp(p.kernel, kernel) == 0) {
            return *p.source;
        }
    }
    throw GPUError(kOfxStatGPURenderFailed, std::string("no Transform3x3 program has the kernel ") + kernel);
}

void
transform3x3MotionBlurLaunches(GPURender& render,
                               OfxsGPUMotionBlurParams mb,
                               const GPUImage& src,
                               const GPUImage& out,
                               const GPUBuffer& matrices,
                               const std::vector<OfxRectI>& bands,
                               int samples)
{
    motionBlurLaunches(render, mb, src, out, matrices, bands, samples);
}

void
transform3x3MotionBlurLaunches(GPURender& render,
                               OfxsGPUMotionBlurParams mb,
                               const GPUImage& src,
                               const GPUBuffer& out,
                               const GPUBuffer& matrices,
                               const std::vector<OfxRectI>& bands,
                               int samples)
{
    motionBlurLaunches(render, mb, src, out, matrices, bands, samples);
}

void
transform3x3ProcessGPU(const Transform3x3ProcessorBase& t,
                       const RenderArguments& args,
                       double budget)
{
    const GPUApiEnum api = ofxsGPUApiFromArgs(args);
    Image* const dst = t._dstImg;
    const Image* const src = ( t._srcImg && t._srcImg->getPixelData() ) ? t._srcImg : nullptr;
    const OfxRectI window = t._renderWindow;
    const int nComponents = dst ? dst->getPixelComponentCount() : 0;
    const bool mixes = t._domask || ( (float)t._mix != 1.f );
    // what the GPU doesn't render (Transform3x3Plugin's GPUInstanceDecision keeps it on the CPU)
    if ( !dst || t._invtransformalpha || ofxsFilterDownscaleIsRows(t._downscale) ||
         !ofxsProcessChannelsAll(t._process, nComponents) || (dst->getPixelDepth() != eBitDepthFloat) || (nComponents == 2) ) {
        throwSuiteStatusException(kOfxStatGPURenderFailed);
    }
    const Matrix3x3* const H = t._invtransform;
    const bool blur = (t._motionblur != 0.) && !t._passThrough;
    // (no source: every pixel is 0, by the path None)
    const FilterDownscaleEnum path = src ? t.renderedPath() : eFilterDownscaleNone;
    // the pixel map's copy: the pass-through, and without blur, an integer translation, a quarter turn or a flip with a
    // filter that copies pixels (renderPixelCopy)
    Transform3x3PixelMap map = { 1, 0, 0, 1, 0, 0 };
    const bool copies = src && ( t._passThrough ||
                                 ( !blur && transform3x3FilterCopiesPixels(t._filter) && transform3x3PixelMapOf(H[0], &map) ) );
    // the plans, before any GPU work: the cost cap fails the render there
    std::vector<OfxRectI> bands;
    int batch = 0;
    GPUImage s(src), d(dst), mask(t._domask ? t._maskImg : nullptr);
    OfxsGPUTransformParams p = ofxsGPUTransformParamsOf(src, s.desc(), d.desc(), H[0], window, t._filter, t._blackOutside, t._clamp,
                                                        t._clipNegative, path, t._clampMode, t._edgeGrows);
    OfxsGPUMotionBlurParams mb;
    const int samples = blur ? ofxsGPUTransformMotionBlurSet(mb, p, t._invtransformsize, t._motionblur, path) : 0;
    if (t._prefilter) {
        mb.plain = 0; // also with None's kernel: Exact's and Feline's samples take their limit, as the CPU's do
    }
    if (!copies) {
        const bool fits = blur ? ofxsGPUTransformMotionBlurBands(p, path, H, t._invtransformsize, window, samples,
                                                                 budget, &batch, &bands) :
                          ofxsGPUTransformBands(p, path, H[0], window, budget, &bands);
        if (!fits) {
            throwSuiteStatusException(kOfxStatGPURenderFailed);
        }
    }

    GPURender render(api, args);
    // the transform's output: dst, or with the mask and Mix a float scratch buffer of the window, which the copy then
    // mixes with the source into dst
    std::optional<GPUBuffer> out;
    if (mixes) {
        out.emplace( render.scratch(window, nComponents) );
    }
    const OfxsGPUImageDesc& outDesc = out ? out->desc() : d.desc();
    const auto output = [&]() { return out ? ofxsGPUOutput(*out) : ofxsGPUOutput(d); };
    if (copies) {
        OfxsGPUPixelMapParams c;
        std::memset( &c, 0, sizeof(c) );
        c.srcDesc = s.desc();
        c.dstDesc = outDesc;
        c.xx = map.xx;
        c.xy = map.xy;
        c.yx = map.yx;
        c.yy = map.yy;
        c.x0 = (int)map.x0;
        c.y0 = (int)map.y0;
        c.blackOutside = t._blackOutside ? 1 : 0;
        c.clipNegative = t._clipNegative ? 1 : 0;
        render.launch(transform3x3Kernels("ofxsGPUTransformPixelMap"), "ofxsGPUTransformPixelMap", c, { s, output() }, window);
        render.endGroup();
    } else if (!blur) {
        p.dstDesc = outDesc;
        for (const OfxRectI& band : bands) {
            render.launch(transform3x3Kernels(kernelOf(path)), kernelOf(path), p, { s, output() }, band);
            render.endGroup();
        }
    } else {
        // the transforms' table, with each one's edge, as renderRowsMotionBlur computes them
        const std::vector<OfxsGPUTransformMatrix> table =
            ofxsGPUTransformMotionBlurTable(H, t._invtransformsize, window.x1, window.y1, src ? src->getRegionOfDefinition() : window,
                                            t._filter, path, t._edgeGrows, t._blackOutside);
        const GPUBuffer matrices = render.upload( table.data(), table.size() );
        mb.t.dstDesc = outDesc;
        mb.batch = batch;
        if (out) {
            transform3x3MotionBlurLaunches(render, mb, s, *out, matrices, bands, samples);
        } else {
            transform3x3MotionBlurLaunches(render, mb, s, d, matrices, bands, samples);
        }
    }
    if (!mixes) {
        return;
    }
    // the mask and Mix (maskMixRows), from the transform's output and the source
    OfxsGPUCopyParams c;
    std::memset( &c, 0, sizeof(c) );
    c.srcDesc = out->desc();
    c.origDesc = s.desc();
    c.maskDesc = mask.desc();
    c.dstDesc = d.desc();
    c.srcBoundary = 0;
    c.mm.premultRule = OFXS_GPU_PREMULT_RULE_LEGACY;
    c.mm.domask = t._domask ? 1 : 0;
    c.mm.maskInvert = t._maskInvert ? 1 : 0;
    c.mm.maskFringe = t._maskFringe ? 1 : 0;
    c.mm.maskClamp = (int)t._maskClamp;
    c.mm.mixClamp = (int)t._mixClamp;
    c.mm.mix = (float)t._mix;
    render.launch(transform3x3Kernels("ofxsGPUCopyMaskMix"), "ofxsGPUCopyMaskMix", c, { *out, s, mask, ofxsGPUOutput(d) }, window);
} // transform3x3ProcessGPU

GPUApiSet
Transform3x3GPUApis()
{
    // (the component GPU_CUDA defines OFXS_GPU_HAVE_CUDA, which ofxsGPUAvailable() sees, and embeds the kernels' CUDA
    // binaries, on the same target: supportext_add_sources() refuses it after the kernels are embedded)
    return ofxsGPUAvailable( GPUApiSet{ GPUApiEnum::eGPUApiOpenCL, GPUApiEnum::eGPUApiMetal, GPUApiEnum::eGPUApiCUDA } );
}

namespace {
// Transform3x3Plugin's GPU functions, set when the binary is loaded (Transform3x3Detail::gGPU, which is
// constant-initialized before): this source is compiled into each target with TRANSFORM3X3_GPU, never shared, so that
// a target that links a shared compilation of TRANSFORM3X3 still renders on the GPU
[[maybe_unused]] const bool kTransform3x3GPURegistered = [] {
    Transform3x3Detail::gGPU.render = [](const Transform3x3ProcessorBase& processor,
                                         const RenderArguments& args) { transform3x3ProcessGPU(processor, args); };
    Transform3x3Detail::gGPU.purge = &ofxsGPUPurge;

    return true;
}();
} // namespace
} // namespace OFX
