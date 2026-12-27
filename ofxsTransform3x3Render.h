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
 * The render of Transform3x3Plugin (renderInternal, one instantiation per number of components), for
 * ofxsTransform3x3.cpp and the translation units that instantiate it, ofxsTransform3x3Render1.cpp to
 * ofxsTransform3x3Render4.cpp (the TRANSFORM3X3 component of cmake/SupportExt.cmake). The render is instantiated
 * for every depth, filter, Clamp and variant of Rows: one translation unit per number of components, so that a
 * parallel build compiles the four at once, where one file took several minutes with GCC.
 */

#ifndef openfx_supportext_ofxsTransform3x3Render_h
#define openfx_supportext_ofxsTransform3x3Render_h

#include <optional>

#include "ofxsTransform3x3.h"
#include "ofxsTransform3x3Processor.h"
#include "ofxsParamHelpers.h"

namespace OFX {
// The Shutter Offset at time, or eShutterOffsetStart (the param's default) if its value is not one of its options (a
// corrupt project, a buggy host or a script): casting an int outside ShutterOffsetEnum is undefined (#327). *known
// (if not null) says which. The render fails on an unknown value where it is used, with motion blur
// (renderInternalForBitDepth); the RoD and RoI actions, which can't fail, use the default.
inline ShutterOffsetEnum
ofxsTransform3x3ShutterOffset(ChoiceParam* shutteroffset,
                              double time,
                              bool* known = nullptr)
{
    const std::optional<ShutterOffsetEnum> offset =
        ofxsChoiceToEnum(shutteroffset->getValueAtTime(time), eShutterOffsetCustom);
    if (known) {
        *known = offset.has_value();
    }

    return offset.value_or(eShutterOffsetStart);
}

template <class PIX, int nComponents, int maxValue>
void
Transform3x3Plugin::renderInternalForBitDepth(const RenderArguments &args)
{
    const double time = args.time;
    FilterEnum filter = args.renderQualityDraft ? eFilterImpulse : eFilterCubic;
    bool knownFilter = true;

    if (!args.renderQualityDraft && _filter) {
        const std::optional<FilterEnum> f = ofxsChoiceToEnum(_filter->getValueAtTime(time), eFilterSinc4);
        knownFilter = f.has_value();
        filter = f.value_or(filter);
    }
    bool clamp = false;
    if (_clamp) {
        clamp = _clamp->getValueAtTime(time);
    }
    // the Deringing param's presence gives the mode (FilterClampEnum)
    const FilterClampEnum clampMode = _deringing ? FilterClampEnum::eFilterClampNegative : FilterClampEnum::eFilterClampSourceRange;
    const bool deringing = _deringing && _deringing->getValueAtTime(time);

    // the kernel of the filter, among every filter: the plug-ins built on Transform3x3 list the sinc-based
    // ones or not (Transform3x3FilteringEnum), and this render serves both. Only the filter is dispatched
    // (Clamp false): the processor takes the plug-in's Clamp, and each of its stages folds it as
    // ofxsFilterUsesClamp says
    typedef Transform3x3Processor<PIX, nComponents, maxValue> Processor;
    typename Processor::InterpolateRow interpolateRow = nullptr;
    typename Processor::InterpolateRow sampleRow = nullptr;
    typename Processor::TwoPassRows twoPassRows = transform3x3TwoPassRowsOf<PIX, nComponents, eFilterImpulse>();
    const bool known = knownFilter && ofxsFilterDispatch<eFilterSetSinc>(filter, /*clamp=*/ false, [&](auto f, auto /*c*/) {
        constexpr FilterEnum F = decltype(f)::value;
        filter = F;
        interpolateRow = &transform3x3InterpolateRow<PIX, nComponents, F>;
        if constexpr ( (F == eFilterBilinear) || (F == eFilterCubic) ) {
            sampleRow = &transform3x3InterpolateRow<PIX, nComponents, F, true>;
        }
        twoPassRows = transform3x3TwoPassRowsOf<PIX, nComponents, F>();
    });
    // a Filter value outside FilterEnum (a corrupt project, a buggy host) fails the render, rather than leave the
    // output unwritten (#306), and so do the Downscale Filtering and Shutter Offset values below: one
    // ofxsRenderFailsUnless call at the end, so that a render clears the persistent message once
    // the same for a Downscale Filtering value that is not one of its options (draft renders are Supersampling)
    bool knownDownscale = true;
    if (!args.renderQualityDraft) {
        getDownscale(time, &knownDownscale);
    }
    // the Shutter Offset is read only with a shutter and motion blur, without directional blur (the condition of
    // getRenderInverseTransforms()): an unknown value fails the render only then, so that a value that isn't
    // used doesn't stop a render that was well defined (#327)
    bool knownShutterOffset = true;
    if (_shutteroffset && _shutter) {
        double motionblur = 0.;
        if (_motionblur) {
            _motionblur->getValueAtTime(time, motionblur);
        }
        bool directionalBlur = (_paramsType != eTransform3x3ParamsTypeNone);
        if (_directionalBlur) {
            _directionalBlur->getValueAtTime(time, directionalBlur);
        }
        const double shutter = directionalBlur ? 0. : _shutter->getValueAtTime(time);
        if ( (shutter != 0.) && (motionblur != 0.) ) {
            ofxsTransform3x3ShutterOffset(_shutteroffset, time, &knownShutterOffset);
        }
    }
    // a Shutter Offset value outside ShutterOffsetEnum: fail, as for the filter (#327); the first unknown value
    // gives the message
    const char* unknown = !known ? "Unknown filter" :
                          !knownDownscale ? "Unknown downscale filtering" :
                          !knownShutterOffset ? "Unknown shutter offset" : nullptr;
    ofxsRenderFailsUnless(*this, unknown == nullptr, unknown);
    Processor fred(*this, filter, interpolateRow, twoPassRows, _masked, ofxsFilterClampsRange(clamp, deringing, clampMode), sampleRow);
    fred.setFilterClamp( clampMode, ofxsFilterClipsNegative(clamp, clampMode) );
    setupAndProcess(fred, args);
} // renderInternalForBitDepth

// the internal render function
template <int nComponents>
void
Transform3x3Plugin::renderInternal(const RenderArguments &args,
                                   BitDepthEnum dstBitDepth)
{
    switch (dstBitDepth) {
    case eBitDepthUByte:
        renderInternalForBitDepth<unsigned char, nComponents, 255>(args);
        break;
    case eBitDepthUShort:
        renderInternalForBitDepth<unsigned short, nComponents, 65535>(args);
        break;
    case eBitDepthFloat:
        renderInternalForBitDepth<float, nComponents, 1>(args);
        break;
    default:
        throwSuiteStatusException(kOfxStatErrUnsupported);
    }
}

// Instantiated in ofxsTransform3x3Render<nComponents>.cpp, not where render() calls them
extern template void Transform3x3Plugin::renderInternal<1>(const RenderArguments &args, BitDepthEnum dstBitDepth);
extern template void Transform3x3Plugin::renderInternal<2>(const RenderArguments &args, BitDepthEnum dstBitDepth);
extern template void Transform3x3Plugin::renderInternal<3>(const RenderArguments &args, BitDepthEnum dstBitDepth);
extern template void Transform3x3Plugin::renderInternal<4>(const RenderArguments &args, BitDepthEnum dstBitDepth);
} // namespace OFX

#endif // openfx_supportext_ofxsTransform3x3Render_h
