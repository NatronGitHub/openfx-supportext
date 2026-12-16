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
 * The describe helpers of the Transform3x3 plug-ins (Transform3x3Describe, Transform3x3DescribeInContextBegin
 * and Transform3x3DescribeInContextEnd), in the TRANSFORM3X3 component of cmake/SupportExt.cmake with
 * ofxsTransform3x3.cpp (Transform3x3Plugin and its render).
 */

// as in ofxsTransform3x3.cpp
#define ENABLE_HOST_TRANSFORM

#include "ofxsTransform3x3.h"
#include "ofxsFilter.h"
#include "ofxsMaskMix.h"
#include "ofxsShutter.h"

// the parameter ranges and default coordinate systems left to Support (DaVinci Resolve clamps params without a range)
#ifndef OFXS_SUPPORT_HAS_SPEC_PARAM_DEFAULTS
#error "SupportExt needs NatronGitHub openfx a5d55f0a (2026-12-09) or later; this one predates 96a53ac4, whose Support library sets the spec param defaults"
#endif

#ifndef ENABLE_HOST_TRANSFORM
#undef OFX_EXTENSIONS_NUKE // host transform is the only nuke extension used
#endif

#ifdef OFX_EXTENSIONS_NUKE
#include "nuke/fnOfxExtensions.h"
#endif

#define kSupportsTiles 1
#define kSupportsMultiResolution 1
#define kRenderThreadSafety eRenderFullySafe

using namespace OFX;

namespace OFX {
void
Transform3x3Describe(ImageEffectDescriptor &desc,
                     bool masked)
{
    desc.addSupportedContext(eContextFilter);
    desc.addSupportedContext(eContextGeneral);
    if (masked) {
        desc.addSupportedContext(eContextPaint);
    }
    desc.addSupportedBitDepth(eBitDepthUByte);
    desc.addSupportedBitDepth(eBitDepthUShort);
    desc.addSupportedBitDepth(eBitDepthFloat);

    desc.setSingleInstance(false);
    desc.setHostFrameThreading(false);
    desc.setTemporalClipAccess(false);
    // each field has to be transformed separately, or you will get combing effect
    // this should be true for all geometric transforms
    desc.setRenderTwiceAlways(true);
    desc.setSupportsMultipleClipPARs(false);
    desc.setRenderThreadSafety(kRenderThreadSafety);
    desc.setSupportsRenderQuality(true);

    // Transform3x3-GENERIC

    // in order to support tiles, the transform plugin must implement the getRegionOfInterest function
    desc.setSupportsTiles(kSupportsTiles);

    // in order to support multiresolution, render() must take into account the pixelaspectratio and the renderscale
    // and scale the transform appropriately.
    // All other functions are usually in canonical coordinates.
    desc.setSupportsMultiResolution(kSupportsMultiResolution);

#ifdef OFX_EXTENSIONS_NUKE
    if (!masked) {
        // Enable transform by the host.
        // It is only possible for transforms which can be represented as a 3x3 matrix.
        desc.setCanTransform(true);
        if (getImageEffectHostDescription()->canTransform) {
            //std::cout << "kFnOfxImageEffectCanTransform (describe) =" << desc.getPropertySet().propGetInt(kFnOfxImageEffectCanTransform) << std::endl;
        }
    }
    // ask the host to render all planes
    desc.setPassThroughForNotProcessedPlanes(ePassThroughLevelRenderAllRequestedPlanes);
#endif
#ifdef OFX_EXTENSIONS_NATRON
    desc.setChannelSelector(ePixelComponentNone);
#endif
}

PageParamDescriptor *
Transform3x3DescribeInContextBegin(ImageEffectDescriptor &desc,
                                   ContextEnum context,
                                   bool masked)
{
    // GENERIC

    // Source clip only in the filter context
    // create the mandated source clip
    // always declare the source clip first, because some hosts may consider
    // it as the default input clip (e.g. Nuke)
    ClipDescriptor *srcClip = desc.defineClip(kOfxImageEffectSimpleSourceClipName);

    srcClip->addSupportedComponent(ePixelComponentRGBA);
    srcClip->addSupportedComponent(ePixelComponentRGB);
#ifdef OFX_EXTENSIONS_NATRON
    srcClip->addSupportedComponent(ePixelComponentXY);
#endif
    srcClip->addSupportedComponent(ePixelComponentAlpha);
    srcClip->setTemporalClipAccess(false);
    srcClip->setSupportsTiles(kSupportsTiles);
    srcClip->setIsMask(false);
#ifdef OFX_EXTENSIONS_NUKE
    srcClip->setCanTransform(true); // source images can have a transform attached
#endif

    if (masked) {
        // GENERIC (MASKED)
        //
        // if general or paint context, define the mask clip
        // if paint context, it is a mandated input called 'brush'
        ClipDescriptor *maskClip = (context == eContextPaint) ? desc.defineClip("Brush") : desc.defineClip("Mask");
        maskClip->addSupportedComponent(ePixelComponentAlpha);
        maskClip->setTemporalClipAccess(false);
        if (context == eContextGeneral) {
            maskClip->setOptional(true);
        }
        maskClip->setSupportsTiles(kSupportsTiles);
        maskClip->setIsMask(true); // we are a mask input
    }

    // create the mandated output clip
    ClipDescriptor *dstClip = desc.defineClip(kOfxImageEffectOutputClipName);
    dstClip->addSupportedComponent(ePixelComponentRGBA);
    dstClip->addSupportedComponent(ePixelComponentRGB);
#ifdef OFX_EXTENSIONS_NATRON
    dstClip->addSupportedComponent(ePixelComponentXY);
#endif
    dstClip->addSupportedComponent(ePixelComponentAlpha);
    dstClip->setSupportsTiles(kSupportsTiles);


    // make some pages and to things in
    PageParamDescriptor *page = desc.definePageParam("Controls");

    return page;
} // Transform3x3DescribeInContextBegin

void
Transform3x3DescribeInContextEnd(ImageEffectDescriptor &desc,
                                 ContextEnum context,
                                 PageParamDescriptor* page,
                                 bool masked,
                                 Transform3x3Plugin::Transform3x3ParamsTypeEnum paramsType,
                                 Transform3x3FilteringEnum filtering,
                                 FilterDownscaleEnum downscaleDefault,
                                 bool maskFringe,
                                 bool extendEdges)
{
    Transform3x3DescribeOptions options;
    options.filtering = filtering;
    options.downscaleDefault = downscaleDefault;
    options.maskFringe = maskFringe;
    options.extendEdges = extendEdges;
    Transform3x3DescribeInContextEnd(desc, context, page, masked, paramsType, options);
}

void
Transform3x3DescribeInContextEnd(ImageEffectDescriptor &desc,
                                 ContextEnum context,
                                 PageParamDescriptor* page,
                                 bool masked,
                                 Transform3x3Plugin::Transform3x3ParamsTypeEnum paramsType,
                                 const Transform3x3DescribeOptions& options)
{
    const Transform3x3FilteringEnum filtering = options.filtering;
    const FilterDownscaleEnum downscaleDefault = options.downscaleDefault;
    const bool maskFringe = options.maskFringe;
    const bool extendEdges = options.extendEdges;
    // invert
    {
        BooleanParamDescriptor* param = desc.defineBooleanParam(kParamTransform3x3Invert);
        param->setLabel(kParamTransform3x3InvertLabel);
        param->setHint(kParamTransform3x3InvertHint);
        param->setDefault(false);
        param->setAnimates(true);
        if (page) {
            page->addChild(*param);
        }
    }
    // GENERIC PARAMETERS
    //

    ofxsFilterDescribeParamsInterpolate2D(desc, page, paramsType == Transform3x3Plugin::eTransform3x3ParamsTypeMotionBlur,
                                          (filtering == eTransform3x3FilteringSincPrefilter) ? eFilterSetSinc : eFilterSetCubic,
                                          options.filterClamp);
    if (filtering == eTransform3x3FilteringSincPrefilter) {
        // with the filtering parameters, after Black Outside: the other parameters keep Nuke's order
        // (Nuke has no such knob)
        ofxsFilterDescribeParamDownscale(desc, page, downscaleDefault);
    }
    if (extendEdges) {
        // after the filtering parameters, with Black Outside, which disables it
        BooleanParamDescriptor* param = desc.defineBooleanParam(kParamTransform3x3ExtendEdges);
        param->setLabel(kParamTransform3x3ExtendEdgesLabel);
        param->setHint(kParamTransform3x3ExtendEdgesHint);
        param->setDefault(false);
        param->setAnimates(true);
        if (page) {
            page->addChild(*param);
        }
    }

    // motionBlur
    {
        DoubleParamDescriptor* param = desc.defineDoubleParam(kParamTransform3x3MotionBlur);
        param->setLabel(kParamTransform3x3MotionBlurLabel);
        param->setHint(kParamTransform3x3MotionBlurHint);
        param->setDefault(paramsType == Transform3x3Plugin::eTransform3x3ParamsTypeDirBlur ? 1. : 0.);
        param->setIncrement(0.01);
        param->setRange(0., 100.);
        param->setDisplayRange(0., 4.);
        if (page) {
            page->addChild(*param);
        }
    }

    if (paramsType == Transform3x3Plugin::eTransform3x3ParamsTypeDirBlur) {
        {
            DoubleParamDescriptor *param = desc.defineDoubleParam(kParamTransform3x3DirBlurAmount);
            param->setLabel(kParamTransform3x3DirBlurAmountLabel);
            param->setHint(kParamTransform3x3DirBlurAmountHint);
            param->setDisplayRange(-1, 2.);
            param->setDefault(1);
            param->setAnimates(true); // can animate
            if (page) {
                page->addChild(*param);
            }
        }

        {
            BooleanParamDescriptor *param = desc.defineBooleanParam(kParamTransform3x3DirBlurCentered);
            param->setLabel(kParamTransform3x3DirBlurCenteredLabel);
            param->setHint(kParamTransform3x3DirBlurCenteredHint);
            param->setAnimates(true); // can animate
            if (page) {
                page->addChild(*param);
            }
        }

        {
            DoubleParamDescriptor *param = desc.defineDoubleParam(kParamTransform3x3DirBlurFading);
            param->setLabel(kParamTransform3x3DirBlurFadingLabel);
            param->setHint(kParamTransform3x3DirBlurFadingHint);
            param->setRange(0., 4.);
            param->setDisplayRange(0., 4.);
            param->setDefault(0.);
            param->setAnimates(true); // can animate
            if (page) {
                page->addChild(*param);
            }
        }
    } else if (paramsType == Transform3x3Plugin::eTransform3x3ParamsTypeMotionBlur) {
        // directionalBlur
        {
            BooleanParamDescriptor* param = desc.defineBooleanParam(kParamTransform3x3DirectionalBlur);
            param->setLabel(kParamTransform3x3DirectionalBlurLabel);
            param->setHint(kParamTransform3x3DirectionalBlurHint);
            param->setDefault(false);
            param->setAnimates(true);
            if (page) {
                page->addChild(*param);
            }
        }

        shutterDescribeInContext(desc, context, page);
    }

    if (masked) {
        // GENERIC (MASKED)
        //
        ofxsMaskMixDescribeParams(desc, page, maskFringe, options.mixClamp);
    }
} // Transform3x3DescribeInContextEnd
} // namespace OFX
