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
 * The GPU render of Transform3x3 (doc/gpu-filters.md, Section 8): transform3x3ProcessGPU renders what a
 * Transform3x3Processor was set up with, on the GPU API of the render's arguments, with the kernels of
 * gpu/ofxsGPUTransformNone.h, ofxsGPUTransformSuper.h, ofxsGPUTransformExact.h, ofxsGPUTransformFeline.h,
 * ofxsGPUTransformMotionBlurNone.h (and Super, Exact, Feline), ofxsGPUTransformPixelMap.h and gpu/ofxsGPUBasics.h, in
 * the programs of transform3x3Kernels() (the component TRANSFORM3X3_GPU of cmake/SupportExt.cmake embeds them).
 */

#ifndef openfx_supportext_ofxsTransform3x3GPU_h
#define openfx_supportext_ofxsTransform3x3GPU_h

#include <vector>

#include "ofxsGPU.h"
#include "ofxsGPUTransform.h"
#include "ofxsTransform3x3Processor.h"

namespace OFX {
/// The render of processor's settings on the GPU API that args enable (Transform3x3Plugin::setupAndProcess calls it
/// instead of processor.process()), each launch reading at most budget taps (the tests give smaller ones), of which one
/// pixel at most kOfxsGPULaunchSerialTaps: the pixel map's copy, the per-pixel paths, or the motion blur, then the mask
/// and Mix. Throws kOfxStatGPURenderFailed, before any GPU work, for what the GPU doesn't render: the directional
/// blur's weights, Rows and Rows (compat), a channel selector that leaves channels out, an image that isn't float RGBA,
/// RGB or Alpha, and the cost cap (doc/gpu-filters.md, Section 7.3); the GPUInstanceDecision of Transform3x3Plugin
/// sends the frames of all but the last to the CPU before any GPU render (Section 9).
void transform3x3ProcessGPU(const Transform3x3ProcessorBase& processor, const RenderArguments& args,
                            double budget = kOfxsGPULaunchTapBudget);

/// The program of the render's kernel (gpu/ofxsGPUTransform<name>.h for the kernel ofxsGPUTransform<name>): each
/// kernel that builds slowly has a program of its own, so that a render builds no slow kernel that it doesn't launch,
/// and ofxsGPUTransformNone, ofxsGPUTransformPixelMap and the basic kernels (gpu/ofxsGPUBasics.h) share
/// ofxsTransform3x3Kernels. Throws a GPUError for a name that no program has.
const GPUKernelSource& transform3x3Kernels(const char* kernel);

/// The motion blur's launches (the kernel of the samples' path mb.path, ofxsGPUTransformMotionBlurNone and the
/// others) of mb, its fields but the launch's and the state's set (ofxsGPUTransformMotionBlurSet, its batch from
/// ofxsGPUTransformMotionBlurBands): over each of bands in turn, batch after batch up to samples, each launch followed
/// by GPURender::endGroup(), from src into out (whose descriptor mb.t.dstDesc is), with the transforms' table matrices
/// (ofxsGPUTransformMotionBlurTable) and, where a pixel takes more than one launch, its state in a scratch buffer of
/// the largest band
void transform3x3MotionBlurLaunches(GPURender& render, OfxsGPUMotionBlurParams mb, const GPUImage& src, const GPUImage& out,
                                    const GPUBuffer& matrices, const std::vector<OfxRectI>& bands, int samples);
/// the same into a buffer (the mask and Mix's scratch)
void transform3x3MotionBlurLaunches(GPURender& render, OfxsGPUMotionBlurParams mb, const GPUImage& src, const GPUBuffer& out,
                                    const GPUBuffer& matrices, const std::vector<OfxRectI>& bands, int samples);
} // namespace OFX

#endif // openfx_supportext_ofxsTransform3x3GPU_h
