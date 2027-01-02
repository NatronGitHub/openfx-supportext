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
 * Where a Transform or CornerPin is worth a GPU render (doc/gpu-filters.md, Section 9.6): on the GPU even alone, only
 * next to GPU effects, or on the CPU (GPUPlacementEnum, ofxsGPUDecision.h), by its Downscale Filtering, its transform
 * and its motion blur. The answer comes from timings, one table per platform, in ofxsTransform3x3Placement.cpp, where
 * a new timing changes one line. Transform3x3Plugin::setGPUPlacement() uses it.
 */

#ifndef openfx_supportext_ofxsTransform3x3Placement_h
#define openfx_supportext_ofxsTransform3x3Placement_h

#include "ofxsFilter.h"
#include "ofxsGPUDecision.h"
#include "ofxsMatrix2D.h"

namespace OFX {
/// The machine whose timings decide
enum class Transform3x3TimingsEnum
{
    eTransform3x3TimingsMetal = 0, // Apple M5 Pro: Metal against 18 CPU threads
    eTransform3x3TimingsNVIDIA, // Tesla T4: CUDA and OpenCL against the 4 threads of a slow CPU
};

/// This platform's: Metal's on Apple's, NVIDIA's elsewhere (AMD and Intel GPUs are not timed)
constexpr Transform3x3TimingsEnum
transform3x3PlatformTimings()
{
#ifdef __APPLE__
    return Transform3x3TimingsEnum::eTransform3x3TimingsMetal;
#else
    return Transform3x3TimingsEnum::eTransform3x3TimingsNVIDIA;
#endif
}

/// The placement of a render by the inverse transform H (canonical, from the output to the source, as
/// getInverseTransformCanonicalSnapped() gives it), with Downscale Filtering downscale (not Rows, which the GPU doesn't
/// render) and filter; motionBlur: with several transforms over the shutter. Between two timed scales, and for a rotated
/// or skewed transform with two different scales, the more cautious of their answers. eGPUPlacementOnlyInChain for a
/// transform that is not finite
GPUPlacementEnum transform3x3Placement(const Matrix3x3& H, FilterDownscaleEnum downscale, FilterEnum filter,
                                       bool motionBlur, Transform3x3TimingsEnum timings);

/// The placement of a render whose transform varies with time: the answer that holds for every timed transform scaled by
/// 1/10 or more, with those in perspective if perspective, else eGPUPlacementOnlyInChain. But eGPUPlacementCPU if
/// perspective and a perspective is on the CPU, the slowest case
GPUPlacementEnum transform3x3PlacementVarying(FilterDownscaleEnum downscale, FilterEnum filter, bool motionBlur,
                                              bool perspective, Transform3x3TimingsEnum timings);
} // namespace OFX

#endif // openfx_supportext_ofxsTransform3x3Placement_h
