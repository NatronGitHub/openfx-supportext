/* -*- mode: c++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4; -*- */
/* ***** BEGIN LICENSE BLOCK *****
 * This file is part of openfx-supportext <https://github.com/NatronGitHub/openfx-supportext>,
 * (C) 2018-2021 The Natron Developers
 * (C) 2013-2018 INRIA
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
 * OFX Transform3x3 plugin: a base plugin for 2D homographic transform,
 * represented by a 3x3 matrix.
 */

/*
   Although the indications from nuke/fnOfxExtensions.h were followed, and the
   kFnOfxImageEffectActionGetTransform action was implemented in the Support
   library, that action is never called by the Nuke host.

   The extension was implemented as specified in Natron and in the Support library.

   @see gHostDescription.canTransform, ImageEffectDescriptor::setCanTransform(),
   and ImageEffect::getTransform().

   There is also an open question about how the last plugin in a transform chain
   may get the concatenated transform from upstream, the untransformed source image,
   concatenate its own transform and apply the resulting transform in its render
   action.

   Our solution is to have kFnOfxImageEffectCanTransform set on source clips for which
   a transform can be attached to fetched images.
   @see ClipDescriptor::setCanTransform().

   In this case, images fetched from the host may have a kFnOfxPropMatrix2D attached,
   which must be combined with the transformation applied by the effect (which
   may be any deformation function, not only a homography).
   @see ImageBase::getTransform() and ImageBase::getTransformIsIdentity

   With the Natron extension of the edge handling of folded transforms (kNatronOfxImageEffectPropTransformEdges,
   OFXS_SUPPORT_HAS_TRANSFORM_EDGES), getTransform() also reports the effect's Black Outside or Extend Edges, and
   the host attaches the folded value to the image, next to kFnOfxPropMatrix2D, which the render applies.
   @see TransformArguments::transformEdges and ImageBase::getTransformEdges()
 */
// Uncomment the following to enable the experimental host transform code.
#define ENABLE_HOST_TRANSFORM

#include <cfloat> // DBL_MAX
#include <cmath> // isfinite
#include <memory>
#include <optional>
#include <algorithm>

#include "ofxsTransform3x3.h"
#include "ofxsTransform3x3Placement.h"
#include "ofxsTransform3x3Processor.h"
#include "ofxsTransform3x3Render.h"
#include "ofxsParamHelpers.h"
#include "ofxsCoords.h"
#include "ofxsTime.h"
#include "ofxsRGBAProcessing.h" // ofxsMaskRoDExcludesRenderWindow
#include "ofxGPURender.h" // kOfxStatGPURenderFailed

// the parameter ranges and default coordinate systems left to Support (DaVinci Resolve clamps params without a range)
#ifndef OFXS_SUPPORT_HAS_SPEC_PARAM_DEFAULTS
#error "SupportExt needs NatronGitHub openfx 74a419e9 (2026-12-26) or later; this one predates 96a53ac4, whose Support library sets the spec param defaults"
#endif


#ifndef ENABLE_HOST_TRANSFORM
#undef OFX_EXTENSIONS_NUKE // host transform is the only nuke extension used
#endif

#ifdef OFX_EXTENSIONS_NUKE
#include "nuke/fnOfxExtensions.h"
#endif

using namespace OFX;

using std::string;

// It would be nice to be able to cache the set of transforms (with motion blur) used to compute the
// current frame between two renders.
// Unfortunately, we cannot rely on the host sending changedParam() when the animation changes
// (Nuke doesn't call the action when a linked animation is changed),
// nor on dst->getUniqueIdentifier (which is "ffffffffffffffff" on Nuke)

#define kTransform3x3MotionBlurCount 1000 // number of transforms used in the motion

namespace OFX {
namespace Transform3x3Detail {
GPUFunctions gGPU = { nullptr, nullptr }; // (constant-initialized, before any dynamic initialization)
} // namespace Transform3x3Detail

// The amount of the single transform, when the blur is not sampled (Motion Blur 0, or a draft render folded by the host):
// with directional blur, the Amount (amountTo, not the 0.999 of it that sampling the blur would give), else 1. The
// render, the RoI and getTransform use it.
static double
singleTransformAmount(bool directionalBlur,
                      double amountTo)
{
    return directionalBlur ? amountTo : 1.;
}

Transform3x3Plugin::Transform3x3Plugin(OfxImageEffectHandle handle,
                                       bool masked,
                                       Transform3x3ParamsTypeEnum paramsType,
                                       const GPUApiSet& gpuApis)
    : ImageEffect(handle)
    , _dstClip(NULL)
    , _srcClip(NULL)
    , _maskClip(NULL)
    , _paramsType(paramsType)
    , _invert(NULL)
    , _filter(NULL)
    , _clamp(NULL)
    , _deringing(NULL)
    , _blackOutside(NULL)
    , _extendEdges(NULL)
    , _downscale(NULL)
    , _downscaleOptions(eFilterDownscaleSetAll)
    , _motionblur(NULL)
    , _dirBlurAmount(NULL)
    , _dirBlurCentered(NULL)
    , _dirBlurFading(NULL)
    , _directionalBlur(NULL)
    , _shutter(NULL)
    , _shutteroffset(NULL)
    , _shuttercustomoffset(NULL)
    , _masked(masked)
    , _mix(NULL)
    , _maskApply(NULL)
    , _maskInvert(NULL)
    , _maskFringe(NULL)
    , _process()
    , _gpu(*this, gpuApis)
    , _exactRoDMargins(false)
    , _maskClamp(MaskClampEnum::eMaskClampNone)
    , _mixClamp(MixClampEnum::eMixClamp)
    , _placedByTimings(false)
{
    // an unconnected clip has the components kOfxImageComponentNone (ofxImageEffect.h), and at
    // createInstance even the mandatory clips are unconnected (and in Natron, an Output with no
    // node downstream)
    _dstClip = fetchClip(kOfxImageEffectOutputClipName);
    assert( !_dstClip->isConnected() || (1 <= _dstClip->getPixelComponentCount() && _dstClip->getPixelComponentCount() <= 4) );
    _srcClip = getContext() == eContextGenerator ? NULL : fetchClip(kOfxImageEffectSimpleSourceClipName);
    assert( !_srcClip || !_srcClip->isConnected() || (1 <= _srcClip->getPixelComponentCount() && _srcClip->getPixelComponentCount() <= 4) );
    // name of mask clip depends on the context
    if (masked) {
        _maskClip = fetchClip(getContext() == eContextPaint ? "Brush" : "Mask");
        assert(!_maskClip || !_maskClip->isConnected() || _maskClip->getPixelComponents() == ePixelComponentAlpha);
    }

    // Downscale Filtering and Deringing: also in Reformat, which describes its own filter parameters
    if ( paramExists(kParamFilterDownscale) ) {
        _downscale = fetchChoiceParam(kParamFilterDownscale);
        // Reformat's options (ofxsFilterDescribeParamDownscale): Exact and Supersampling, told apart by their number,
        // which every host reports on the instance (kOfxParamPropChoiceOption)
        _downscaleOptions = (_downscale->getNOptions() == ofxsFilterDownscaleNOptions(eFilterDownscaleSetExactSupersampling))
                            ? eFilterDownscaleSetExactSupersampling : eFilterDownscaleSetAll;
    }
    if ( paramExists(kParamFilterDeringing) ) {
        // the new versions (eFilterClampNegative, FilterClampEnum)
        _deringing = fetchBooleanParam(kParamFilterDeringing);
    }
    if ( paramExists(kParamTransform3x3Invert) ) {
        // Transform3x3-GENERIC
        _invert = fetchBooleanParam(kParamTransform3x3Invert);
        // GENERIC
        _filter = fetchChoiceParam(kParamFilterType);
        _clamp = fetchBooleanParam(kParamFilterClamp);
        _blackOutside = fetchBooleanParam(kParamFilterBlackOutside);
        assert(_invert && _filter && _clamp && _blackOutside);
        if ( paramExists(kParamTransform3x3ExtendEdges) ) {
            // opt-in (extendEdges of Transform3x3DescribeInContextEnd)
            _extendEdges = fetchBooleanParam(kParamTransform3x3ExtendEdges);
            _extendEdges->setEnabled( !_blackOutside->getValueAtTime( timeLineGetTime() ) );
        }
        if ( paramExists(kParamTransform3x3MotionBlur) ) {
            _motionblur = fetchDoubleParam(kParamTransform3x3MotionBlur); // GodRays may not have have _motionblur
            assert(_motionblur);
        }
        if (paramsType == eTransform3x3ParamsTypeMotionBlur) {
            _directionalBlur = fetchBooleanParam(kParamTransform3x3DirectionalBlur);
            _shutter = fetchDoubleParam(kParamShutter);
            _shutteroffset = fetchChoiceParam(kParamShutterOffset);
            _shuttercustomoffset = fetchDoubleParam(kParamShutterCustomOffset);
            assert(_directionalBlur && _shutter && _shutteroffset && _shuttercustomoffset);
        }
        if (masked) {
            _mix = fetchDoubleParam(kParamMix);
            // the "Mask" checkbox, on hosts where a mask clip always looks connected (e.g. Resolve)
            _maskApply = ( ofxsMaskIsAlwaysConnected( OFX::getImageEffectHostDescription() ) && paramExists(kParamMaskApply) ) ? fetchBooleanParam(kParamMaskApply) : 0;
            _maskInvert = fetchBooleanParam(kParamMaskInvert);
            assert(_mix && _maskInvert);
            _maskFringe = paramExists(kParamMaskFringe) ? fetchBooleanParam(kParamMaskFringe) : NULL; // opt-in (maskFringe of Transform3x3DescribeInContextEnd)
            _process = ofxsProcessFetchParams(*this);
        }

        if (paramsType == eTransform3x3ParamsTypeMotionBlur) {
            bool directionalBlur;
            _directionalBlur->getValue(directionalBlur);
            _shutter->setEnabled(!directionalBlur);
            _shutteroffset->setEnabled(!directionalBlur);
            _shuttercustomoffset->setEnabled(!directionalBlur);
        }
    }
    // What the GPU doesn't render (transform3x3ProcessGPU, doc/gpu-filters.md, Section 8.1). Rows: its row buffer has no
    // GPU path yet, and the per-pixel Rows differs from it beyond rounding (Section 5.4); Rows (compat), a compat option,
    // has none. Their indices in the set of all the options are their enum values.
    if ( _downscale && (_downscaleOptions == eFilterDownscaleSetAll) ) {
        _gpu.cpuWhen( *_downscale, { static_cast<int>(eFilterDownscaleRows), static_cast<int>(eFilterDownscaleRowsCompat) } );
    }
    // the directional blur, whose samples have weights
    if (_directionalBlur) {
        BooleanParam* const directionalBlur = _directionalBlur;
        _gpu.cpuWhen( { directionalBlur }, [directionalBlur](double time) { return directionalBlur->getValueAtTime(time); } );
    } else if (_paramsType == eTransform3x3ParamsTypeDirBlur) {
        _gpu.cpuWhen( {}, [](double) { return true; } );
    }
    // a channel selector that leaves channels out: the GPU's mask and Mix copy no channel back
    if (_process.r || _process.g || _process.b || _process.a) {
        const OfxsProcessParams process = _process;
        _gpu.cpuWhen( { process.r, process.g, process.b, process.a }, [process](double time) {
            const OfxsProcessChannels c = process.atTime(time);

            return !(c.r && c.g && c.b && c.a);
        } );
    }
    // an integer depth or two components (XY): the kernels are tested on float RGBA, RGB and Alpha only (an unconnected
    // output has no depth yet); changedClip follows them
    {
        Clip* const dst = _dstClip;
        _gpu.cpuWhen( {}, [dst](double) {
            const BitDepthEnum depth = dst->getPixelDepth();

            return ( (depth != eBitDepthFloat) && (depth != eBitDepthNone) ) || (dst->getPixelComponentCount() == 2);
        } );
    }
    _gpu.update(0.); // while it turns the GPU off, the parameters are constant, so any time gives the same
}

Transform3x3Plugin::~Transform3x3Plugin()
{
}

void
Transform3x3Plugin::setGPUPlacement(const std::vector<ValueParam*>& position,
                                    const std::vector<ValueParam*>& shape,
                                    bool perspective)
{
    std::vector<ValueParam*> params = { _filter, _downscale, _motionblur, _shutter, _invert };
    params.insert( params.end(), position.begin(), position.end() );
    params.insert( params.end(), shape.begin(), shape.end() );
    _gpu.placeWith(params, [this, position, shape, perspective](double time) {
        return getGPUPlacement(time, position, shape, perspective);
    });
    _placedByTimings = true;
    _gpu.update(0.); // (one placement for all the frames)
}

GPUPlacementEnum
Transform3x3Plugin::getGPUPlacement(double time,
                                    const std::vector<ValueParam*>& position,
                                    const std::vector<ValueParam*>& shape,
                                    bool perspective) const
{
    if ( GPUInstanceDecision::varies({ _filter, _downscale, _motionblur, _shutter }) ) {
        return GPUPlacementEnum::eGPUPlacementOnlyInChain;
    }
    const Transform3x3TimingsEnum timings = transform3x3PlatformTimings();
    const FilterDownscaleEnum downscale = getDownscale(time);
    const FilterEnum filter = getRegionFilter(time);
    const bool shapeVaries = GPUInstanceDecision::varies(shape) || GPUInstanceDecision::varies({ _invert });
    // a transform that never moves renders once, whatever the shutter; one that moves counts as blurred for the whole shot,
    // though its frames where nothing moves render once too
    const bool motionBlur = _shutter && (_shutter->getValueAtTime(time) != 0.) &&
                            _motionblur && (_motionblur->getValueAtTime(time) != 0.) &&
                            ( shapeVaries || GPUInstanceDecision::varies(position) );
    if (shapeVaries) {
        return transform3x3PlacementVarying(downscale, filter, motionBlur, perspective, timings);
    }
    Matrix3x3 H;
    if ( !getInverseTransformCanonicalSnapped(time, 0, 1., _invert && _invert->getValueAtTime(time), &H) ) {
        return GPUPlacementEnum::eGPUPlacementOnlyInChain; // nothing to transform: a black image
    }

    return transform3x3Placement(H, downscale, filter, motionBlur, timings);
}

bool
Transform3x3Plugin::getInverseTransformCanonicalSnapped(double time,
                                                        int view,
                                                        double amount,
                                                        bool invert,
                                                        Matrix3x3* invtransform) const
{
    if ( !getInverseTransformCanonical(time, view, amount, invert, invtransform) ) { // virtual function
        return false;
    }
    ofxsMatSnapNegligible(invtransform);

    return true;
}

////////////////////////////////////////////////////////////////////////////////
/** @brief render for the filter */

////////////////////////////////////////////////////////////////////////////////
// basic plugin render function, just a skelington to instantiate templates from

// The inverse transforms of the render, in pixel coordinates (from the output to the source) at this
// render scale and field, with their weights (empty: uniform), and the motion blur quality (0 for a
// single transform). setupAndProcess() renders with them, and getPrefilterRoIExpansion() bounds the
// prefilter widths with them.
Transform3x3Plugin::RenderInverseTransforms
Transform3x3Plugin::getRenderInverseTransforms(double time,
                                               int view,
                                               const OfxPointD& renderScale,
                                               bool fielded,
                                               double srcpixelAspectRatio,
                                               double dstpixelAspectRatio) const
{
    RenderInverseTransforms ret;
    ret.transformTime = time;
    std::vector<Matrix3x3>& invtransform = ret.invtransform;
    std::vector<double>& invtransformalpha = ret.invtransformalpha;
    size_t invtransformsizealloc = 0;
    size_t invtransformsize = 0;
    double motionblur = 0.;
    bool directionalBlur = (_paramsType != eTransform3x3ParamsTypeNone);
    double amountFrom = 0.;
    double amountTo = 1.;
    if (_dirBlurAmount) {
        _dirBlurAmount->getValueAtTime(time, amountTo);
    }
    if (_dirBlurCentered) {
        bool centered;
        _dirBlurCentered->getValueAtTime(time, centered);
        if (centered) {
            amountFrom = -amountTo;
        }
    }
    bool invert = false;
    if (_invert) {
        _invert->getValueAtTime(time, invert);
    }

    if (_motionblur) {
        _motionblur->getValueAtTime(time, motionblur);
    }
    if (_directionalBlur) {
        _directionalBlur->getValueAtTime(time, directionalBlur);
    }
    double shutter = 0.;
    if (!directionalBlur) {
        if (_shutter) {
            _shutter->getValueAtTime(time, shutter);
        }
    }
    if ( (shutter != 0.) && (motionblur != 0.) ) {
        invtransformsizealloc = kTransform3x3MotionBlurCount;
        invtransform.resize(invtransformsizealloc);
        assert(_shutteroffset);
        ShutterOffsetEnum shutteroffset = ofxsTransform3x3ShutterOffset(_shutteroffset, time); // the render refused an unknown value
        double shuttercustomoffset;
        assert(_shuttercustomoffset);
        _shuttercustomoffset->getValueAtTime(time, shuttercustomoffset);

        invtransformsize = getInverseTransforms(time, view, renderScale, fielded, srcpixelAspectRatio, dstpixelAspectRatio, invert, shutter, shutteroffset, shuttercustomoffset, &invtransform.front(), invtransformsizealloc);
        if (invtransformsize == 1) {
            // the one transform kept is the one at the shutter's start (range.min), which need not be time (#419)
            OfxRangeD range;
            shutterRange(time, shutter, shutteroffset, shuttercustomoffset, &range);
            ret.transformTime = range.min;
        }
    } else if (directionalBlur && (motionblur != 0.)) {
        invtransformsizealloc = kTransform3x3MotionBlurCount;
        invtransform.resize(invtransformsizealloc);
        invtransformalpha.resize(invtransformsizealloc);
        invtransformsize = getInverseTransformsBlur(time, view, renderScale, fielded, srcpixelAspectRatio, dstpixelAspectRatio, invert, amountFrom, amountTo, &invtransform.front(), &invtransformalpha.front(), invtransformsizealloc);
        // normalize alpha, and apply gamma
        double fading = 0.;
        if (_dirBlurFading) {
            _dirBlurFading->getValueAtTime(time, fading);
        }
        // amountTo == 0: every sample has amount 0, and the fading formula
        // would give 0/0 = NaN weights (isIdentity normally avoids rendering)
        if ( (fading <= 0.) || (amountTo == 0.) ) {
            std::fill(invtransformalpha.begin(), invtransformalpha.end(), 1.);
        } else {
            for (size_t i = 0; i < invtransformalpha.size(); ++i) {
                invtransformalpha[i] = std::pow(1. - std::abs(invtransformalpha[i]) / amountTo, fading);
            }
        }
    } else {
        invtransformsizealloc = 1;
        invtransform.resize(invtransformsizealloc);
        invtransformsize = 1;
        // with directional blur and no blur (Motion Blur = 0), the Amount, as the RoD (sampling the blur would also
        // compute kTransform3x3MotionBlurCount transforms)
        const double amount = singleTransformAmount(directionalBlur, amountTo);
        bool success = getInverseTransformCanonicalSnapped(time, view, amount, invert, &invtransform[0]);
        if (!success) {
            invtransform[0].setNullTransform();
        } else {
            Matrix3x3 canonicalToPixel = ofxsMatCanonicalToPixel(srcpixelAspectRatio, renderScale.x,
                                                                 renderScale.y, fielded);
            Matrix3x3 pixelToCanonical = ofxsMatPixelToCanonical(dstpixelAspectRatio,  renderScale.x,
                                                                 renderScale.y, fielded);
            invtransform[0] = canonicalToPixel * invtransform[0] * pixelToCanonical;
        }
    }
    if (invtransformsize == 0) {
        // getInverseTransformsBlur() found no valid transform: render one null transform (black), as
        // the single-transform case does when the transform can't be computed
        invtransform.resize(1);
        invtransform[0].setNullTransform();
        invtransformalpha.clear();
        invtransformsize = 1;
    }
    if (invtransformsize == 1) {
        motionblur  = 0.;
    }
    invtransform.resize(invtransformsize);
    if ( !invtransformalpha.empty() ) {
        invtransformalpha.resize(invtransformsize);
    }
    ret.motionblur = motionblur;

    return ret;
} // getRenderInverseTransforms

/* set up and run a processor */
void
Transform3x3Plugin::setupAndProcess(Transform3x3ProcessorBase &processor,
                                    const RenderArguments &args)
{
    assert(!_invert || _motionblur); // this method should be overridden in GodRays
    const double time = args.time;
    auto_ptr<Image> dst( _dstClip->fetchImage(time) );

    if ( !dst.get() ) {
        throwSuiteStatusException(kOfxStatFailed);

        return;
    }
    // checked in release builds too: the processors read the images with the depth and
    // components of the dst clip, so a mismatched image would be read or written out of bounds
    BitDepthEnum dstBitDepth    = dst->getPixelDepth();
    PixelComponentEnum dstComponents  = dst->getPixelComponents();
    if ( ( dstBitDepth != _dstClip->getPixelDepth() ) ||
         ( dstComponents != _dstClip->getPixelComponents() ) ) {
        setPersistentMessage(Message::eMessageError, "", "OFX Host gave image with wrong depth or components");
        throwSuiteStatusException(kOfxStatFailed);

        return;
    }
# ifndef NDEBUG
    checkBadRenderScaleOrField(dst, args);
# endif
    auto_ptr<const Image> src( ( _srcClip && _srcClip->isConnected() ) ?
                                    _srcClip->fetchImage(args.time) : 0 );
    size_t invtransformsize = 0;
    std::vector<Matrix3x3> invtransform;
    std::vector<double> invtransformalpha;
    double motionblur = 0.;
    bool blackOutside = false;
    double mix = 1.;
    bool passThrough = false;
    bool edgeGrows = true;

    if ( !src.get() ) {
        // no source image, use a dummy transform
        invtransform.resize(1);
        invtransformsize = 1;
        invtransform[0].setNullTransform();
    } else {
        BitDepthEnum srcBitDepth      = src->getPixelDepth();
        PixelComponentEnum srcComponents = src->getPixelComponents();
        if ( (srcBitDepth != dstBitDepth) || (srcComponents != dstComponents) ) {
            setPersistentMessage(Message::eMessageError, "", "OFX Host gave image with wrong depth or components");
            throwSuiteStatusException(kOfxStatFailed);

            return;
        }

        if (_blackOutside) {
            _blackOutside->getValueAtTime(time, blackOutside);
        }
        // the edge handling of the transforms that the host folded into the source image replaces this effect's own
        // (the fold is not exact, see getTransform)
        blackOutside = ofxsFoldedBlackOutside(src.get(), blackOutside);
        if (_masked && _mix) {
            _mix->getValueAtTime(time, mix);
        }
        const bool fielded = args.fieldToRender == eFieldLower || args.fieldToRender == eFieldUpper;
        int view = 0;
#if defined(OFX_EXTENSIONS_VEGAS) || defined(OFX_EXTENSIONS_NUKE)
        view = args.renderView;
#endif
        RenderInverseTransforms transforms = getRenderInverseTransforms(time, view, args.renderScale, fielded, src->getPixelAspectRatio(),
                                                                        _dstClip->getPixelAspectRatio());
        motionblur = transforms.motionblur;
        if (fielded && blackOutside) {
            // with Black Outside, a fielded render decides whether the edge grows (scaled down) on the frame's
            // transforms, as getRegionOfDefinition does: in field lines, a rotation at scale 1 scales an axis down by up
            // to 2, and its edge would grow beyond the RoD (OfxsFilterEdge::grows)
            const double srcPar = src->getPixelAspectRatio();
            const RenderInverseTransforms frame = getRenderInverseTransforms(time, view, args.renderScale, false, srcPar,
                                                                             _dstClip->getPixelAspectRatio());
            OfxRectI frameRoD;
            Coords::toPixelEnclosing(_srcClip->getRegionOfDefinition(time), args.renderScale, srcPar, &frameRoD);
            const FilterEnum filter = getRegionFilter(time);
            edgeGrows = false;
            for (const Matrix3x3& H : frame.invtransform) {
                edgeGrows = edgeGrows || ofxsFilterEdgeScalesDown(H, frameRoD, filter);
            }
        }
        invtransform.swap(transforms.invtransform);
        invtransformalpha.swap(transforms.invtransformalpha);
        invtransformsize = invtransform.size();
        // eFilterClampNegative (the Deringing param's presence) at the identity, as isIdentity and getTransform see it
        // (a directional blur of Amount 0, or isIdentity at the time of the transform rendered: with motion blur, a
        // shutter whose samples all give the same transform renders the one at its start, #419), without blur and between
        // clips of the same PAR: the source passes through, whatever the filter, Clamp and Deringing
        // (Transform3x3Processor::passesThrough), also where the inverse transform in pixels differs from the identity by
        // rounding (e.g. at PAR 0.91)
        passThrough = _deringing && (motionblur == 0.) &&
                      ( getRegionBlurParams(time).amountNone || isIdentity(transforms.transformTime) ) &&
                      ( src->getPixelAspectRatio() == _dstClip->getPixelAspectRatio() );
#ifdef OFX_EXTENSIONS_NUKE
        // compose with the input transform
        if ( !src->getTransformIsIdentity() ) {
            passThrough = false; // the folded transform is rendered
            double srcTransform[9]; // transform to apply to the source image, in pixel coordinates, from source to destination
            src->getTransform(srcTransform);
            Matrix3x3 srcTransformMat;
            srcTransformMat(0,0) = srcTransform[0];
            srcTransformMat(0,1) = srcTransform[1];
            srcTransformMat(0,2) = srcTransform[2];
            srcTransformMat(1,0) = srcTransform[3];
            srcTransformMat(1,1) = srcTransform[4];
            srcTransformMat(1,2) = srcTransform[5];
            srcTransformMat(2,0) = srcTransform[6];
            srcTransformMat(2,1) = srcTransform[7];
            srcTransformMat(2,2) = srcTransform[8];
            // invert it
            Matrix3x3 srcTransformInverse;
            if ( srcTransformMat.inverse(&srcTransformInverse) ) {
                for (size_t i = 0; i < invtransformsize; ++i) {
                    invtransform[i] = srcTransformInverse * invtransform[i];
                }
            }
        }
#endif
    }

    // auto ptr for the mask.
    bool doMasking = ( _masked && ( !_maskApply || _maskApply->getValueAtTime(args.time) ) && _maskClip && _maskClip->isConnected() );
    auto_ptr<const Image> mask(doMasking ? _maskClip->fetchImage(args.time) : 0);
    if (doMasking) {
        bool maskInvert = false;
        if (_maskInvert) {
            _maskInvert->getValueAtTime(time, maskInvert);
        }
        // say we are masking
        processor.doMasking(true);

        // Set it in the processor
        processor.setMaskImg( mask.get(), maskInvert, _maskFringe && _maskFringe->getValueAtTime(time), _maskClamp );
    }
    if (_masked) {
        processor.setProcessChannels( _process.atTime(time) );
    }

    // set the images
    processor.setDstImg( dst.get() );
    processor.setSrcImg( src.get() );

    // set the render window
    processor.setRenderWindow(args.renderWindow, args.renderScale);
    assert(invtransform.size() && invtransformsize);
    processor.setValues(&invtransform.front(),
                        invtransformalpha.empty() ? 0 : &invtransformalpha.front(),
                        invtransformsize,
                        blackOutside,
                        motionblur,
                        mix);
    processor.setMixClamp(_mixClamp);
    processor.setPassThrough(passThrough);
    // Supersampling in draft renders, whose filter is Impulse: Supersampling never supersamples Impulse, so a draft
    // takes the nearest pixel, as None would; with Impulse, Exact, Feline and None cost the same (doc/filtering.md)
    const FilterDownscaleEnum downscale = args.renderQualityDraft ? eFilterDownscaleSupersampling : getDownscale(time);
    processor.setDownscale(downscale);
    processor.setEdgeGrows(edgeGrows);
    if (downscale == eFilterDownscaleRowsCompat) {
        // the project format in the pixels of the render, for Rows (compat) in perspective (a host may not have one)
        try {
            const OfxPointD size = getProjectSize();
            const OfxPointD offset = getProjectOffset();
            const double par = _dstClip->getPixelAspectRatio();
            const double sx = args.renderScale.x / ( (par > 0.) ? par : 1. );
            const double sy = ( (args.fieldToRender == eFieldLower) || (args.fieldToRender == eFieldUpper) ) ? args.renderScale.y * 0.5 : args.renderScale.y;
            if ( (size.x > 0.) && (size.y > 0.) && (size.x < 1e7) && (size.y < 1e7) ) {
                // rounded half up (not toPixelNearest, whose x2 and y2 round half down), clamped to the int range: the
                // offset is not bounded
                const auto nearest = [](double v) { return Coords::pixelToIntClamped(std::floor(v + 0.5), kOfxFlagInfiniteMin); };
                const OfxRectI format = { nearest(offset.x * sx), nearest(offset.y * sy), nearest( (offset.x + size.x) * sx ),
                                          nearest( (offset.y + size.y) * sy ) };
                processor.setRowsFormat(format);
            }
        } catch (const OFX::Exception::PropertyUnknownToHost&) {
            // no format: the widths in perspective are taken without it (ofxsFilterRowsCrossOfRow)
        }
    }

    // a GPU render (Section 9.3 of doc/gpu-filters.md: render() checked the API and the parameters first) renders what
    // the processor was set up with on the GPU, in a binary with the component TRANSFORM3X3_GPU; else it is refused
    if (args.isEnabledOpenCLRender || args.isEnabledMetalRender || args.isEnabledMetalTextureRender || args.isEnabledCudaRender) {
        if (!Transform3x3Detail::gGPU.render) {
            throwSuiteStatusException(kOfxStatGPURenderFailed);
        }
        Transform3x3Detail::gGPU.render(processor, args);

        return;
    }
    // Call the base class process member, this will call the derived templated process code
    processor.process();
} // setupAndProcess

// Compute the bounding box of the transform of four points representing a quadrilateral.
// - If a point has a negative Z, it is not taken into account (thus, if all points have a negative Z, the region is empty)
// - If two consecutive points have a chage of Z-sign, find a point close to the point with the negative z with a Z equal to 0.
// This gives a direction which must be fully included in the rod, and thus a full quadrant must be included, ie an infinite
// value for one of the x bounds and an infinite value for one of the y bounds.
static void
ofxsTransformRegionFromPoints(const Point3D p[4],
                              OfxRectD &rod)
{
    // extract the x/y bounds
    double x1, y1, x2, y2;
    bool empty = true;
    
    int i = 0, j = 1;
    for (; i < 4; ++i, j = (j + 1) % 4) {
        if (p[i].z > 0) {
            double x = p[i].x / p[i].z;
            double y = p[i].y / p[i].z;

            if (empty) {
                empty = false;
                x1 = x2 = x;
                y1 = y2 = y;
            } else {
                if (x < x1) {
                    x1 = x;
                } else if (x > x2) {
                    x2 = x;
                }
                if (y < y1) {
                    y1 = y;
                } else if (y > y2) {
                    y2 = y;
                }
            }
        } else if (p[j].z > 0) {
            // add next point if set is empty
            if (empty) {
                empty = false;
                x1 = x2 = p[j].x / p[j].z;
                y1 = y2 = p[j].y / p[j].z;
            }
        }
        if ( (p[i].z > 0 && p[j].z <= 0) ||
             (p[i].z <= 0 && p[j].z > 0) ) {
            // find position of the z=0 point on the line
            double a = -p[i].z / (p[j].z - p[i].z);
            // compute infinite direction
            double dx = p[i].x + a * (p[j].x - p[i].x);
            double dy = p[i].y + a * (p[j].y - p[i].y);
            // add next point if set is empty
            if (empty) {
                empty = false;
                x1 = x2 = p[j].x / p[j].z;
                y1 = y2 = p[j].y / p[j].z;
            }
            // add the full quadrant
            if (dx < 0) {
                x1 = kOfxFlagInfiniteMin;
            } else if (dx > 0) {
                x2 = kOfxFlagInfiniteMax;
            }
            if (dy < 0) {
                y1 = kOfxFlagInfiniteMin;
            } else if (dy > 0) {
                y2 = kOfxFlagInfiniteMax;
            }
        }
    }

    if (empty) {
        rod.x1 = rod.x2 = rod.y1 = rod.y2 = 0;
    } else {
        rod.x1 = x1;
        rod.x2 = x2;
        rod.y1 = y1;
        rod.y2 = y2;
    }
    // a corner that is not finite, or whose position in the image overflows (a huge Skew, which has no hard range, or
    // a subclass's matrix), gives the infinite region, as when the transform can't be computed (a NaN corner would
    // otherwise be dropped or kept)
    bool finite = std::isfinite(rod.x1) && std::isfinite(rod.x2) && std::isfinite(rod.y1) && std::isfinite(rod.y2);
    for (int k = 0; k < 4; ++k) {
        finite = finite && std::isfinite(p[k].x) && std::isfinite(p[k].y) && std::isfinite(p[k].z);
    }
    if (!finite) {
        rod.x1 = kOfxFlagInfiniteMin;
        rod.x2 = kOfxFlagInfiniteMax;
        rod.y1 = kOfxFlagInfiniteMin;
        rod.y2 = kOfxFlagInfiniteMax;
    }
    assert(rod.x1 <= rod.x2 && rod.y1 <= rod.y2);
} // ofxsTransformRegionFromPoints

// compute the bounding box of the transform of a rectangle
static void
ofxsTransformRegionFromRoD(const OfxRectD &srcRoD,
                           const Matrix3x3 &transform,
                           Point3D p[4],
                           OfxRectD &rod)
{
    /// now transform the 4 corners of the source clip to the output image
    p[0] = transform * Point3D(srcRoD.x1, srcRoD.y1, 1);
    p[1] = transform * Point3D(srcRoD.x1, srcRoD.y2, 1);
    p[2] = transform * Point3D(srcRoD.x2, srcRoD.y2, 1);
    p[3] = transform * Point3D(srcRoD.x2, srcRoD.y1, 1);

    ofxsTransformRegionFromPoints(p, rod);
}

// the blur parameters of getRegionOfDefinition and getRegionsOfInterest (getRenderInverseTransforms
// has other defaults)
Transform3x3Plugin::RegionBlurParams
Transform3x3Plugin::getRegionBlurParams(double time) const
{
    RegionBlurParams blur;

    if (_invert) {
        _invert->getValueAtTime(time, blur.invert);
    }
    if (_motionblur) {
        _motionblur->getValueAtTime(time, blur.motionblur);
    }
    blur.directionalBlur = (_paramsType != eTransform3x3ParamsTypeNone);
    if (_dirBlurAmount) {
        _dirBlurAmount->getValueAtTime(time, blur.amountTo);
        blur.amountNone = (blur.amountTo == 0.);
    }
    if (_dirBlurCentered) {
        bool centered;
        _dirBlurCentered->getValueAtTime(time, centered);
        if (centered) {
            blur.amountFrom = -blur.amountTo;
        }
    }
    if (_directionalBlur) {
        blur.directionalBlur = _directionalBlur->getValueAtTime(time);
        blur.shutter = _shutter->getValueAtTime(time);
        blur.shutteroffset = ofxsTransform3x3ShutterOffset(_shutteroffset, time);
        blur.shuttercustomoffset = _shuttercustomoffset->getValueAtTime(time);
    }

    return blur;
}

// getRegionOfDefinition passes blur.invert negated, to get the *DIRECT* transform;
// getRegionsOfInterest passes it as is, to get the inverse
void
Transform3x3Plugin::transformRegion(const OfxRectD &rectFrom,
                                    double time,
                                    int view,
                                    const RegionBlurParams &blur,
                                    bool isIdentity,
                                    OfxRectD *rectTo)
{
    // Algorithm:
    // - Compute positions of the four corners at start and end of shutter, and every multiple of 0.25 within this range.
    // - Update the bounding box from these positions.
    // - At the end, expand the bounding box by the maximum L-infinity distance between consecutive positions of each corner.

    const bool directionalBlur = blur.directionalBlur;
    const double amountFrom = blur.amountFrom;
    const double amountTo = blur.amountTo;
    OfxRangeD range;
    bool hasmotionblur = ( (blur.shutter != 0. || directionalBlur) && blur.motionblur != 0. );

    if ( blur.shutterBlurred() ) {
        shutterRange(time, blur.shutter, blur.shutteroffset, blur.shuttercustomoffset, &range);
        // The loop below samples every quarter frame. A shutter longer than this
        // (possible on hosts that don't clamp to the param's range), infinite or NaN
        // gives an infinite region, as when the transform can't be computed.
        const double kMaxRoDShutterFrames = 10000.;
        if ( !(range.max - range.min <= kMaxRoDShutterFrames) ) {
            rectTo->x1 = kOfxFlagInfiniteMin;
            rectTo->x2 = kOfxFlagInfiniteMax;
            rectTo->y1 = kOfxFlagInfiniteMin;
            rectTo->y2 = kOfxFlagInfiniteMax;

            return;
        }
    } else {
        ///if is identity return the input rod instead of transforming
        if (isIdentity) {
            *rectTo = rectFrom;

            return;
        }
        range.min = range.max = time;
    }

    // initialize with a super-empty RoD (note that max and min are reversed)
    rectTo->x1 = kOfxFlagInfiniteMax;
    rectTo->x2 = kOfxFlagInfiniteMin;
    rectTo->y1 = kOfxFlagInfiniteMax;
    rectTo->y2 = kOfxFlagInfiniteMin;
    double t = range.min;
    bool first = true;
    bool last = !hasmotionblur; // ony one iteration if there is no motion blur
    bool finished = false;
    double expand = 0.;
    double amount = 1.;
    int dirBlurIter = 0;
    Point3D p_prev[4];
    while (!finished) {
        // compute transformed positions
        OfxRectD thisRoD;
        Matrix3x3 transform;
        bool success = getInverseTransformCanonicalSnapped(t, view, amountFrom + amount * (amountTo - amountFrom), blur.invert, &transform);
        if (!success) {
            // return infinite region
            rectTo->x1 = kOfxFlagInfiniteMin;
            rectTo->x2 = kOfxFlagInfiniteMax;
            rectTo->y1 = kOfxFlagInfiniteMin;
            rectTo->y2 = kOfxFlagInfiniteMax;

            return;
        }
        Point3D p[4];
        ofxsTransformRegionFromRoD(rectFrom, transform, p, thisRoD);

        // update min/max
        Coords::rectBoundingBox(*rectTo, thisRoD, rectTo);

        // if first iteration, continue
        if (first) {
            first = false;
        } else if (_exactRoDMargins) {
            // the L-infinity distance between consecutive tested points, in the image plane (x/z, y/z):
            // the homogeneous coordinates of a homography have an arbitrary scale (#259). A corner
            // behind the camera (z <= 0) has no image position and gives no margin (a quadrilateral
            // that crosses the horizon already gives an infinite region, see ofxsTransformRegionFromPoints).
            // Known gap, kept from the off path: if every corner crosses z = 0 between two samples (a fast
            // Card3D move), the region between them is unbounded but the RoD stays finite.
            for (int k = 0; k < 4; ++k) {
                if ( (p_prev[k].z > 0.) && (p[k].z > 0.) ) {
                    expand = (std::max)( expand, std::fabs(p_prev[k].x / p_prev[k].z - p[k].x / p[k].z) );
                    expand = (std::max)( expand, std::fabs(p_prev[k].y / p_prev[k].z - p[k].y / p[k].z) );
                }
            }
        } else {
            // compute the L-infinity distance between consecutive tested points
            expand = (std::max)( expand, std::fabs(p_prev[0].x - p[0].x) );
            expand = (std::max)( expand, std::fabs(p_prev[0].y - p[0].y) );
            expand = (std::max)( expand, std::fabs(p_prev[1].x - p[1].x) );
            expand = (std::max)( expand, std::fabs(p_prev[1].y - p[1].y) );
            expand = (std::max)( expand, std::fabs(p_prev[2].x - p[2].x) );
            expand = (std::max)( expand, std::fabs(p_prev[2].y - p[2].y) );
            expand = (std::max)( expand, std::fabs(p_prev[3].x - p[3].x) );
            expand = (std::max)( expand, std::fabs(p_prev[3].y - p[3].y) );
        }

        if (last) {
            finished = true;
        } else {
            // prepare for next iteration
            p_prev[0] = p[0];
            p_prev[1] = p[1];
            p_prev[2] = p[2];
            p_prev[3] = p[3];
            if (directionalBlur) {
                const int dirBlurIterMax = 8;
                ++dirBlurIter;
                amount = 1. - dirBlurIter / (double)dirBlurIterMax;
                last = dirBlurIter == dirBlurIterMax;
            } else {
                const double tNext = std::floor(t * 4 + 1) / 4; // next quarter-frame
                // !(tNext > t): no progress for huge |t|, or NaN; finish with range.max
                t = (tNext > t) ? tNext : range.max;
                if ( !(t < range.max) ) {
                    // last iteration should be done with range.max
                    t = range.max;
                    last = true;
                }
            }
        }
    }
    // expand to take into account errors due to motion blur
    ofxsFilterExpandRect(expand, expand, rectTo);
} // transformRegion

// override the rod call
// Transform3x3-GENERIC
// the RoD should at least contain the region of definition of the source clip,
// which will be filled with black or by continuity.
bool
Transform3x3Plugin::getRegionOfDefinition(const RegionOfDefinitionArguments &args,
                                          OfxRectD &rod)
{
    if (!_srcClip || !_srcClip->isConnected()) {
        return false;
    }
    const double time = args.time;
    const OfxRectD& srcRoD = _srcClip->getRegionOfDefinition(time);

    if ( Coords::rectIsInfinite(srcRoD) ) {
        // return an infinite RoD
        rod.x1 = kOfxFlagInfiniteMin;
        rod.x2 = kOfxFlagInfiniteMax;
        rod.y1 = kOfxFlagInfiniteMin;
        rod.y2 = kOfxFlagInfiniteMax;

        return true;
    }

    if ( Coords::rectIsEmpty(srcRoD) ) {
        // return an empty RoD
        rod.x1 = 0.;
        rod.x2 = 0.;
        rod.y1 = 0.;
        rod.y2 = 0.;

        return true;
    }

    // mix applies with or without a mask (the render blends with the source whenever mix != 1)
    double mix = 1.;
    bool doMasking = ( ( !_maskApply || _maskApply->getValueAtTime(args.time) ) && _maskClip && _maskClip->isConnected() );
    if (_masked && _mix) {
        _mix->getValueAtTime(time, mix);
        // as the render where no mask is applied (a Mix in [0, 1] is unchanged); with a mask, eMixClampWeight clamps the
        // weight instead, but then 0 is 0 too, and doMasking reads the source anyway
        mix = ofxsMixClamped(mix, _mixClamp);
        if (mix == 0.) {
            // identity transform
            rod = srcRoD;

            return true;
        }
    }

    RegionBlurParams blur = getRegionBlurParams(time);
    blur.invert = !blur.invert; // only for getRegionOfDefinition

    // with a shutter motion blur, the render's transforms are those over the shutter, which need not contain time: the
    // identity at time is not the render's (#419)
    const bool identity = !blur.shutterBlurred() && isIdentity(args.time);

    // set rod from srcRoD
#ifdef OFX_EXTENSIONS_NUKE
    const int view = args.view;
#else
    const int view = 0;
#endif

    // If identity do not expand for black outside, otherwise we would never be able to have identity.
    // We want the RoD to be the same as the src RoD when we are identity. With a shutter motion
    // blur, transformRegion returns the blurred RoD even when the transform is the identity at time, which the render
    // fills like any other transform (with directional blur, it returns the source RoD at identity).
    const bool expandForBlackOutside = !identity;
    bool blackOutside = false;
    if (_blackOutside) {
        _blackOutside->getValueAtTime(time, blackOutside);
    }

    // with Black Outside, the filter is non-zero up to its support beyond the edge of the source image:
    // transform the source RoD, enclosed in pixels at this render scale (the image holds a partly
    // covered edge pixel whole), expanded by the support (in source pixels, as ofxsFilterExpandRoI),
    // so that the RoD contains the soft edge, which is wider than a pixel when scaling up (#258).
    // This is exact where the image is not scaled down, by a rule of the render (ofxsTransform3x3Processor.h): with
    // Black Outside, a sample beyond the output pixels that the image of the source covers has no Jacobian, so it gets
    // the plain filter, whose reach is the support. Downscale Filtering Rows' support is at least one source pixel: its
    // Impulse reads the nearest pixel on the row's line, up to half a source pixel from the nearest one, and keeps the
    // derivatives (ofxsFilterInterpolate2DRows). Supersampling, Exact, Feline and Rows where the image is scaled down,
    // below.
    // It assumes that the bounds of the source image are the source RoD enclosed in pixels, as hosts
    // give it (the spec allows larger bounds, black beyond the RoD, where the prefilter reaches further).
    // The source RoD is finite here (an infinite one returned above).
    OfxRectD srcRoDFiltered = srcRoD;
    if (_exactRoDMargins && blackOutside && expandForBlackOutside) {
        const FilterEnum filter = getRegionFilter(time);
        double support = ofxsFilterSupport(filter);
        if ( ofxsFilterDownscaleIsRows( getDownscale(time) ) ) {
            support = (std::max)(support, 1.);
        }
        const double srcPar = _srcClip->getPixelAspectRatio();
        // in y, field lines of 2 canonical rows (ofxsMatPixelToCanonical), since the field is not known
        // here: their grid contains the unfielded one
        const OfxPointD fieldScale = { args.renderScale.x, args.renderScale.y * 0.5 };
        OfxRectI srcPixels;
        Coords::toPixelEnclosing(srcRoD, fieldScale, srcPar, &srcPixels);
        Coords::toCanonical(srcPixels, fieldScale, srcPar, &srcRoDFiltered);
        ofxsFilterExpandRect(support * srcPar / args.renderScale.x, support * 2. / args.renderScale.y, &srcRoDFiltered);
    }

    transformRegion(srcRoDFiltered, time, view, blur, identity, &rod);

    // Supersampling, Exact, Feline and Rows with Black Outside: where the image is scaled down, their filters reach the
    // output pixels whose footprint is within their reach of the source (ofxsFilterEdgeReach: R output pixels for
    // Exact, R the filter's radius; Box, its footprint, ofxsFilterEdgeGrow), and the render is black beyond
    // (ofxsFilterEdgeCovers): the RoD contains the image of the source, enclosed in pixels, grown by that reach, and
    // the one pixel of ofxsFilterExpandRoD contains the footprints. The widths are bounded over the render's transforms
    // (as getPrefilterRoIExpansion), unfielded and fielded, at the output pixels of the image of the source grown by
    // the support and one output pixel, which contain those where ofxsFilterEdgeBox bounds them. Whether it is scaled
    // down (ofxsFilterWidthScalesDown) is decided on the unfielded transforms, as a fielded render decides it
    // (setupAndProcess, OfxsFilterEdge::grows): a rotation at scale 1 has a width up to 2 in field lines, and its edge
    // doesn't grow. Where it is scaled down, the reach is the larger of the two fields', in canonical units: in y, a
    // field line is two canonical rows, so the reach doubles there (Cubic at 1/2 grows the RoD by 1 pixel in x and 2
    // in y). Where it is not scaled down, they render the output pixels that the image covers, and the plain filter
    // beyond, as above, but Rows, which keeps its own filter (with the derivatives) beyond them at every scale: its RoD
    // grows by its reach also where nothing is scaled down (2 R + 1/64 - 1/2 source pixels at the width 1, R the
    // filter's radius), and in field lines. That bound takes the row's slope at its largest (1): where there is none (a
    // scale, a translation) the taps reach about R, so the RoD is a few pixels larger than the render needs there (Cubic:
    // 3.5 source pixels instead of 2; with Box, its footprint at the width 1 beyond its support).
    // Without a box (a corner behind the camera), the render keeps the plain filter outside the source.
    const FilterDownscaleEnum downscale = getDownscale(time);
    const FilterEnum edgeFilter = getRegionFilter(time);
    if ( blackOutside && expandForBlackOutside && ( (ofxsFilterRadius(edgeFilter) > 0) || (edgeFilter == eFilterBox) ) &&
         (downscale != eFilterDownscaleNone) ) {
        const double srcPar = _srcClip->getPixelAspectRatio();
        const double dstPar = _dstClip->getPixelAspectRatio();
        const OfxPointD fieldScale = { args.renderScale.x, args.renderScale.y * 0.5 };
        OfxRectI srcPixels;
        Coords::toPixelEnclosing(srcRoD, fieldScale, srcPar, &srcPixels);
        OfxRectD srcEnclosed;
        Coords::toCanonical(srcPixels, fieldScale, srcPar, &srcEnclosed);
        const double sup = ofxsFilterSupport(edgeFilter);
        OfxRectD supported = srcEnclosed;
        ofxsFilterExpandRect(sup * srcPar / args.renderScale.x, sup * 2. / args.renderScale.y, &supported);
        OfxRectD plain;
        transformRegion(supported, time, view, blur, identity, &plain);
        ofxsFilterExpandRect(dstPar / args.renderScale.x, 2. / args.renderScale.y, &plain);
        bool down = false;
        OfxPointD reachCanonical = { 0., 0. };
        for (int field = 0; field < 2; ++field) {
            const bool fielded = (field == 1);
            const RenderInverseTransforms transforms = getRenderInverseTransforms(time, view, args.renderScale, fielded, srcPar, dstPar);
            // the output pixels that cover plain, in the pixel coordinates of the transforms (ofxsMatCanonicalToPixel)
            const double sx = args.renderScale.x / dstPar;
            const double sy = args.renderScale.y * (fielded ? 0.5 : 1.);
            const OfxRectD dstPixels = { std::floor(plain.x1 * sx), std::floor(plain.y1 * sy), std::ceil(plain.x2 * sx), std::ceil(plain.y2 * sy) };
            OfxPointD w = { 1., 1. };
            for (size_t t = 0; t < transforms.invtransform.size(); ++t) {
                const OfxPointD wt = ofxsFilterPrefilterWidthsBound(transforms.invtransform[t], dstPixels);
                w.x = (std::max)(w.x, wt.x);
                w.y = (std::max)(w.y, wt.y);
            }
            // scaled down: by the unfielded transforms, as the render decides (see above)
            if (!fielded) {
                down = ofxsFilterWidthScalesDown(w.x) || ofxsFilterWidthScalesDown(w.y);
            }
            // source pixels (in y, field lines when fielded) to canonical coordinates (ofxsMatPixelToCanonical)
            const OfxPointD reach = ofxsFilterEdgeGrow(edgeFilter, downscale, w);
            reachCanonical.x = (std::max)( reachCanonical.x, reach.x * srcPar / args.renderScale.x );
            reachCanonical.y = (std::max)( reachCanonical.y, reach.y * (fielded ? 2. : 1.) / args.renderScale.y );
        }
        if ( down || ofxsFilterDownscaleIsRows(downscale) ) {
            OfxRectD reached = srcEnclosed;
            ofxsFilterExpandRect(reachCanonical.x, reachCanonical.y, &reached);
            OfxRectD edge;
            transformRegion(reached, time, view, blur, identity, &edge);
            Coords::rectBoundingBox(rod, edge, &rod);
        }
    }

    if (expandForBlackOutside) {
        ofxsFilterExpandRoD(this, _dstClip->getPixelAspectRatio(), args.renderScale, blackOutside, &rod);
    }

    if ( _masked && ( doMasking || (mix != 1.) || processesSomeChannelsOnly(time) ) ) {
        // for masking or mixing, or the channels that are not transformed, the output also contains the source image:
        // compute the union of both RODs
        Coords::rectBoundingBox(rod, srcRoD, &rod);
    }
    if ( extendsEdges(time, blackOutside, identity) ) {
        // Extend Edges: the output also covers the source RoD, where the filters repeat the source's edge pixels (at the
        // identity, the RoD is already the source RoD)
        Coords::rectBoundingBox(rod, srcRoD, &rod);
    }

    // say we set it
    return true;
} // getRegionOfDefinition

bool
Transform3x3Plugin::extendsEdges(double time,
                                 bool blackOutside,
                                 bool identity) const
{
    return _extendEdges && !blackOutside && !identity && _extendEdges->getValueAtTime(time);
}

FilterDownscaleEnum
Transform3x3Plugin::getDownscale(double time,
                                 bool* known) const
{
    if (known) {
        *known = true;
    }
    if (!_downscale) {
        // the plug-ins without the param, whose versions filtered with supersampling
        return eFilterDownscaleSupersampling;
    }
    const std::optional<FilterDownscaleEnum> downscale =
        ofxsFilterDownscaleFromIndex(_downscale->getValueAtTime(time), _downscaleOptions);
    // an unknown value (a corrupt project, a buggy host, an option of a later version): the render fails (#306),
    // and the RoI is Exact's, the documented default
    if (known) {
        *known = downscale.has_value();
    }

    return downscale.value_or(eFilterDownscaleExact);
}

FilterEnum
Transform3x3Plugin::getRegionFilter(double time) const
{
    if (!_filter) {
        return eFilterCubic;
    }

    // Cubic also for an unknown value: the render then fails (#306)
    return ofxsChoiceToEnum(_filter->getValueAtTime(time), eFilterSinc4).value_or(eFilterCubic);
}

// Downscale Filtering: the kernel of radius R (prefilterRadius) is widened by the derivative of the
// transform, up to kOfxsFilterPrefilterMaxWidth (ofxsFilterInterpolate2DPrefilter): the source RoI must
// be expanded by R * (width - 1) source pixels more, returned here in canonical coordinates (x, y); with
// Feline, whose widths go up to kOfxsFilterFelineMaxWidth, its reach (ofxsFilterPrefilterFelineReach) less R;
// with Rows, whose widths go up to kOfxsFilterRowsMaxWidth, the reaches of its table (ofxsFilterRowsReach) less
// R (Rows (compat), the reaches of the samples of weight 0 that it reads, ofxsFilterRowsZeroReachPixels). The
// widths are bounded at the pixels of roi, over the inverse transforms of the render, in the same pixel
// coordinates (PAR, render scale), for both an unfielded and a fielded render (the field is not known in
// getRegionsOfInterest): exact for an affine transform (see ofxsFilterPrefilterWidthsBound). They are
// those of this effect H. A host that can attach a transform M to the source image (hostTransform)
// renders M H, with widths larger by the upstream scale-down, which is not known here (#282): the
// footprint may fall short by less than half a source pixel, which is added. A larger footprint than the
// RoI is clamped by the render to the source image it got.
OfxPointD
Transform3x3Plugin::getPrefilterRoIExpansion(double time,
                                             int view,
                                             const OfxPointD& renderScale,
                                             const OfxRectD& roi,
                                             FilterEnum filter,
                                             FilterDownscaleEnum downscale,
                                             bool hostTransform) const
{
    const int prefilterRadius = ofxsFilterRadius(filter);
    const double cap = ofxsFilterDownscaleIsRows(downscale) ? kOfxsFilterRowsMaxWidth
                       : (downscale == eFilterDownscaleFeline) ? kOfxsFilterFelineMaxWidth : kOfxsFilterPrefilterMaxWidth;
    const double srcPar = _srcClip->getPixelAspectRatio();
    const double dstPar = _dstClip->getPixelAspectRatio();
    double ex = 0.;
    double ey = 0.;
    for (int field = 0; field < 2; ++field) {
        const bool fielded = (field == 1);
        const RenderInverseTransforms transforms = getRenderInverseTransforms(time, view, renderScale, fielded, srcPar, dstPar);
        // the output pixels that cover roi (their centres are inside), in the pixel coordinates of the
        // transforms (ofxsMatCanonicalToPixel)
        const double sx = renderScale.x / dstPar;
        const double sy = renderScale.y * (fielded ? 0.5 : 1.);
        const OfxRectD dstPixels = { std::floor(roi.x1 * sx), std::floor(roi.y1 * sy), std::ceil(roi.x2 * sx), std::ceil(roi.y2 * sy) };
        // Rows (compat): the source RoD in the source pixels of the transforms (ofxsMatPixelToCanonical), if it is
        // finite and not empty
        OfxRectI srcPixels = {0, 0, 0, 0};
        bool srcBounded = false;
        if (downscale == eFilterDownscaleRowsCompat) {
            const OfxRectD srcRoD = _srcClip->getRegionOfDefinition(time);
            srcBounded = !Coords::rectIsInfinite(srcRoD) && !Coords::rectIsEmpty(srcRoD);
            if (srcBounded) {
                // clamped to the int range: with a PAR below 1, a finite RoD may be beyond it in pixels. The scale is
                // renderScale.x / srcPar with a PAR of 1, so that x is rounded as x * (s / p), as before, not (x * s) / p
                const OfxPointD scale = { renderScale.x / srcPar, sy };
                Coords::toPixelEnclosing(srcRoD, scale, 1., &srcPixels);
            }
        }
        double wx = 1.;
        double wy = 1.;
        for (size_t t = 0; t < transforms.invtransform.size(); ++t) {
            // Rows (compat) in perspective: the widths across a row are those of the row's ends inside the source
            // (ofxsFilterRowsCrossOfRow), which a tile may not hold
            const OfxRectD region = (downscale == eFilterDownscaleRowsCompat) ?
                                    ofxsFilterRowsWidthsRegion(transforms.invtransform[t], dstPixels, srcBounded ? &srcPixels : nullptr) :
                                    dstPixels;
            const OfxPointD w = ofxsFilterPrefilterWidthsBound(transforms.invtransform[t], region, cap);
            wx = (std::max)(wx, w.x);
            wy = (std::max)(wy, w.y);
        }
        // in source pixels beyond the radius R that ofxsFilterExpandRoI adds: the filter's, or Feline's
        double px = prefilterRadius * (wx - 1.);
        double py = prefilterRadius * (wy - 1.);
        if (downscale == eFilterDownscaleFeline) {
            const OfxPointD r = ofxsFilterPrefilterFelineReach(filter, wx, wy);
            px = r.x - prefilterRadius;
            py = r.y - prefilterRadius;
        } else if ( ofxsFilterDownscaleIsRows(downscale) && (filter == eFilterImpulse) ) {
            // Impulse: the nearest pixel along the row, then the nearest one on the line, whose shift from the
            // sample is at most half a source pixel (the slope is at most 1)
            px = py = 0.5;
        } else if ( (downscale == eFilterDownscaleRowsCompat) && ofxsFilterIsKernel(filter) ) {
            // Rows (compat): the same with the reach of the samples of weight 0, which it also reads
            // (ofxsFilterRowsZeroReachPixels, at least ofxsFilterRowsReach), as the footprint that the render tests
            // (transform3x3RowsFootprint): a tile then gets the samples that a whole render reads
            px = py = ofxsFilterRowsZeroReachPixels(filter, wx) + ofxsFilterRowsZeroReachPixels(filter, wy) - prefilterRadius;
        } else if ( ofxsFilterDownscaleIsRows(downscale) && (prefilterRadius > 0) ) {
            // on each axis, the taps of the filter along the row reach ofxsFilterRowsReach() of its width (at
            // most wx or wy), and those of the other filter, centred on the line, reach that of its own width
            // plus a shift of the line of at most the reach along the row (the slope is at most 1)
            // (ofxsFilterInterpolate2DRows)
            px = py = ofxsFilterRowsReach(filter, wx) + ofxsFilterRowsReach(filter, wy) - prefilterRadius;
        }
        if (hostTransform) {
            // the footprint of M H, bounded in upstream pixels, may fall short of that of H by about
            // 0.5 (s - 1) upstream pixels, less than 0.5 of our source pixels (#282)
            px += 0.5;
            py += 0.5;
        }
        // source pixels to canonical coordinates (ofxsMatPixelToCanonical: a field line is 2 lines)
        ex = (std::max)( ex, px * srcPar / renderScale.x );
        ey = (std::max)( ey, py * (fielded ? 2. : 1.) / renderScale.y );
    }
    const OfxPointD e = { ex, ey };

    return e;
} // getPrefilterRoIExpansion

// With Black Outside off, the filters clamp their taps to the bounds of the source image, which repeats
// its edge pixels: a source RoI that misses the source RoD gets no pixels from the host ("clip those
// regions of interest against the region of definition of each of those inputs", ofxRendering.rst),
// and the tile rendered black. On each side of srcRoD, where srcRoI's near end is before that edge plus the
// edge strip (pixelSize thick, in canonical coordinates, see the caller), srcRoI gets that strip added: its
// far end reaches at least the end of the strip, and its near end at least the edge. An srcRoI that misses
// srcRoD on that side, or only touches it (which also gives an empty image once clipped), starts at the edge:
// it is the strip. The taps that fell beyond the edge, clamped to the full image, read that edge strip, so
// the tile gets the pixels of the full frame. A larger srcRoI starts no later, so it gets the strip too:
// it never gives fewer pixels once clipped to srcRoD. Elsewhere srcRoI is unchanged. srcRoD is not empty.
static void
ofxsTransformRoIToNearestEdge(const OfxRectD& srcRoD,
                              const OfxPointD& pixelSize,
                              OfxRectD* srcRoI)
{
    // the low side of an axis, [lo, hi] the RoI and [e1, e2] the RoD along it; the high side as the low side of -x
    const auto low = [](double e1, double e2, double size, double* lo, double* hi) {
        const double strip = (std::min)(e1 + size, e2);
        if (*lo < strip) {
            *lo = (*hi <= e1) ? e1 : (std::min)(*lo, e1);
            *hi = (std::max)(*hi, strip);
        }
    };
    const auto high = [&low](double e1, double e2, double size, double* lo, double* hi) {
        double l = -*hi, h = -*lo;
        low(-e2, -e1, size, &l, &h);
        *lo = -h;
        *hi = -l;
    };
    low(srcRoD.x1, srcRoD.x2, pixelSize.x, &srcRoI->x1, &srcRoI->x2);
    high(srcRoD.x1, srcRoD.x2, pixelSize.x, &srcRoI->x1, &srcRoI->x2);
    low(srcRoD.y1, srcRoD.y2, pixelSize.y, &srcRoI->y1, &srcRoI->y2);
    high(srcRoD.y1, srcRoD.y2, pixelSize.y, &srcRoI->y1, &srcRoI->y2);
}

// override the roi call
// Transform3x3-GENERIC
// The source region under the transformed output region (the union of the motion blur and directional blur samples),
// plus what the render also reads: only the output region itself at Mix 0; the source under the output with a mask, a
// Mix or some channels only; the prefilter widening and the filter support; the clamp to the source edge with Black
// Outside off or a folded Extend Edges, unless the host owns it (hostClampsRoIToEdges); and an infinite RoI bounded by
// the project, which keeps the source RoD where the edges may repeat. The mask clip's RoI is not set. A plug-in that
// overrides it without calling it covers those of these that its own render reads: its render must read no more than it
// asks.
void
Transform3x3Plugin::getRegionsOfInterest(const RegionsOfInterestArguments &args,
                                         RegionOfInterestSetter &rois)
{
    if (!_srcClip || !_srcClip->isConnected()) {
        return;
    }
    const double time = args.time;
    const OfxRectD roi = args.regionOfInterest;
    OfxRectD srcRoI;
    // mix applies with or without a mask (the render blends with the source whenever mix != 1)
    double mix = 1.;
    bool doMasking = ( ( !_maskApply || _maskApply->getValueAtTime(args.time) ) && _maskClip && _maskClip->isConnected() );
    if (_masked && _mix) {
        _mix->getValueAtTime(time, mix);
        // as the render where no mask is applied (a Mix in [0, 1] is unchanged); with a mask, eMixClampWeight clamps the
        // weight instead, but then 0 is 0 too, and doMasking reads the source anyway
        mix = ofxsMixClamped(mix, _mixClamp);
        if (mix == 0.) {
            // identity transform
            srcRoI = roi;
            rois.setRegionOfInterest(*_srcClip, srcRoI);

            return;
        }
    }

    const RegionBlurParams blur = getRegionBlurParams(time);
#ifdef OFX_EXTENSIONS_NUKE
    const int view = args.view;
#else
    const int view = 0;
#endif

    const FilterEnum filter = getRegionFilter(time);
    const FilterDownscaleEnum downscale = getDownscale(time);

    // set srcRoI from roi. With Box (in every mode but None, which reads no footprint), from the output pixels that cover
    // roi: under a perspective, Box integrates the bounding box of the pixel's projected corners
    // (transform3x3InterpolateRow), which holds the image of the pixel's square. The corners are inside the image of the
    // covering pixels, so that box lies within the bounding box of their image, srcRoI. In y in field lines (2 canonical
    // rows), which hold the frame's rows too, since the field is not known here; field line k is the canonical rows
    // [2k, 2k + 2) / renderScale.y, for the upper field too (ofxsMatCanonicalToPixel and its FIXME): if an upper-field
    // offset is ever added there, this rounding moves with it
    OfxRectD covered = roi;
    if ( (filter == eFilterBox) && (downscale != eFilterDownscaleNone) && !Coords::rectIsInfinite(roi) ) {
        const double sx = args.renderScale.x / _dstClip->getPixelAspectRatio();
        const double sy = args.renderScale.y * 0.5;
        covered.x1 = (std::min)( roi.x1, std::floor(roi.x1 * sx) / sx );
        covered.x2 = (std::max)( roi.x2, std::ceil(roi.x2 * sx) / sx );
        covered.y1 = (std::min)( roi.y1, std::floor(roi.y1 * sy) / sy );
        covered.y2 = (std::max)( roi.y2, std::ceil(roi.y2 * sy) / sy );
    }
    transformRegion(covered, time, view, blur, isIdentity(time), &srcRoI);

    bool blackOutside = false;
    if (_blackOutside) {
        _blackOutside->getValueAtTime(time, blackOutside);
    }
    // A host that folds the edge handling of transforms may attach a folded Extend Edges to the source image, which
    // this action can't see (it is on the fetched image, setupAndProcess): on such a host, if it can attach a transform
    // to the source image, the edges may repeat, and the edge clamp below applies even with Black Outside on. It is
    // larger than needed when nothing is folded.
#ifdef OFXS_SUPPORT_HAS_TRANSFORM_EDGES
    const bool mayFoldExtend = getImageEffectHostDescription()->supportsTransformEdges &&
                               getImageEffectHostDescription()->canTransform;
#else
    const bool mayFoldExtend = false;
#endif

    assert(srcRoI.x1 <= srcRoI.x2 && srcRoI.y1 <= srcRoI.y2);

    // prefilter: widen srcRoI by the widened kernel (see getPrefilterRoIExpansion)
    // (Rows' Impulse too: it reads the nearest pixel on the row's line, up to half a source pixel from the sample's);
    // Supersampling and None don't widen the kernel
    if ( (downscale != eFilterDownscaleSupersampling) && (downscale != eFilterDownscaleNone) && ( (ofxsFilterRadius(filter) > 0) || ( ofxsFilterDownscaleIsRows(downscale) && (filter == eFilterImpulse) ) ) ) {
        // a host that can attach a transform to the source image (kFnOfxImageEffectCanTransform, Natron's
        // concatenation of the upstream transforms; not with a mask, see Transform3x3Describe)
#ifdef OFX_EXTENSIONS_NUKE
        const bool hostTransform = !_masked && getImageEffectHostDescription()->canTransform;
#else
        const bool hostTransform = false;
#endif
        const OfxPointD e = getPrefilterRoIExpansion(time, view, args.renderScale, roi, filter, downscale, hostTransform);
        ofxsFilterExpandRect(e.x, e.y, &srcRoI);
    }

    const bool someChannelsOnly = _masked && processesSomeChannelsOnly(time);
    // the filter's support, in source pixels: in y, in field lines (2 canonical rows, ofxsMatPixelToCanonical), since the
    // field is not known here (a render scale of half the RoI's)
    const OfxPointD supportScale = { args.renderScale.x, args.renderScale.y * 0.5 };
    ofxsFilterExpandRoI(roi, _srcClip->getPixelAspectRatio(), supportScale, filter, doMasking || someChannelsOnly, mix, &srcRoI);

    // Rows (compat)'s Impulse without Black Outside: where an output pixel's position is more than one source pixel
    // beyond the source across its row, the reference reads the edge pixel where the row's line leaves the source grown
    // by one pixel (ofxsFilterRowsImpulseCompat), which may be any distance along the row from the position (the
    // distance over the slope): where srcRoI reaches beyond the source by more than one source pixel (it holds every
    // position), it holds the whole source too. This comes before the clamp to the edge below, which may move srcRoI
    // into the source.
    if ( (downscale == eFilterDownscaleRowsCompat) && (filter == eFilterImpulse) && !blackOutside ) {
        const OfxRectD srcRoD = _srcClip->getRegionOfDefinition(time);
        if ( !Coords::rectIsEmpty(srcRoD) && !Coords::rectIsInfinite(srcRoD) ) {
            // one source pixel in canonical coordinates (in y the frame's line, the smaller of a line and a field line)
            const double px = _srcClip->getPixelAspectRatio() / args.renderScale.x, py = 1. / args.renderScale.y;
            if ( (srcRoI.x1 < srcRoD.x1 - px) || (srcRoI.x2 > srcRoD.x2 + px) || (srcRoI.y1 < srcRoD.y1 - py) ||
                 (srcRoI.y2 > srcRoD.y2 + py) ) {
                Coords::rectBoundingBox(srcRoI, srcRoD, &srcRoI);
            }
        }
    }

    // with Black Outside off (or a folded Extend Edges, which repeats the edge too), the RoI reaches the source edge
    // (see ofxsTransformRoIToNearestEdge), before the union with the masking RoI below, which could otherwise give an
    // image whose bounds are not the edge, and before an infinite RoI (an output region across the horizon of a
    // perspective) falls back to the project: the clamp of its infinite sides keeps the edge strip that the pixels in
    // front of the camera read, which the project may not contain. A host with the flag that clamps it itself
    // (hostClampsRoIToEdges: when it can apply this effect's transform, masked or not) does so with the same rule, edge
    // strip included, against the RoD of the source it actually fetches (with a folded transform, the source of the
    // fold, which this action can't see: here _srcClip's RoD is that of the folded node); the clamp then has one owner,
    // the host, and it is skipped here. Extend Edges needs nothing more: it renders as Black Outside off, over a larger
    // RoD.
#ifdef OFXS_SUPPORT_HAS_TRANSFORM_EDGES
    const bool clampsToEdge = (!blackOutside || mayFoldExtend) && !hostClampsRoIToEdges(time, view, args.renderScale, blur);
#else
    const bool clampsToEdge = !blackOutside || mayFoldExtend;
#endif
    if (clampsToEdge) {
        const OfxRectD srcRoD = _srcClip->getRegionOfDefinition(time);
        if ( !Coords::rectIsEmpty(srcRoD) ) {
            // 2 pixels thick: in y, a field line (2 canonical rows, ofxsMatPixelToCanonical), since the field is
            // not known here, and in x 2 pixels, so that the strip holds a whole source pixel in either field
            // and wherever the RoD's edge is, without relying on the host rounding the RoI outward (#285)
            const OfxPointD pixelSize = { 2. * _srcClip->getPixelAspectRatio() / args.renderScale.x, 2. / args.renderScale.y };
            ofxsTransformRoIToNearestEdge(srcRoD, pixelSize, &srcRoI);
        }
    }

    if ( Coords::rectIsInfinite(srcRoI) ) {
        // RoI cannot be infinite.
        // This is not a mathematically correct solution, but better than nothing: set to the
        // bounding box of the input RoD and the project size.
        const OfxRectD srcRoD = _srcClip->getRegionOfDefinition(args.time);
        if ( ( !Coords::rectIntersection(srcRoI, srcRoD, &srcRoI) || Coords::rectIsEmpty(srcRoI) ) &&
             (!blackOutside || mayFoldExtend) ) {
            // nothing of the source is left (the RoI misses it or only touches it), but the edges may repeat: keep the
            // whole source, so that the edge that the pixels in front of the camera read is in the RoI. This is only
            // reached when the host owns the edge clamp (above, the plug-in's own clamp leaves a RoI that meets the
            // source). The host clamps after this, against the source it actually fetches: under a fold, srcRoD is the
            // RoD of the folded node, which contains the image of the fold's source, and only the host knows that
            // source's edges.
            srcRoI = srcRoD;
        }
        OfxPointD size = getProjectSize();
        OfxPointD offset = getProjectOffset();
        OfxRectD projectRoD;
        projectRoD.x1 = offset.x;
        projectRoD.y1 = offset.y;
        projectRoD.x2 = offset.x + size.x;
        projectRoD.y2 = offset.y + size.y;
        Coords::rectBoundingBox(srcRoI, projectRoD, &srcRoI);
        // an infinite source RoD leaves infinite sides: clamp them to the project ("Plug-ins need to
        // check for infinite RoDs when asking input clips for them", ofxProcessingArch.rst)
        if (srcRoI.x1 <= kOfxFlagInfiniteMin) {
            srcRoI.x1 = projectRoD.x1;
        }
        if (srcRoI.y1 <= kOfxFlagInfiniteMin) {
            srcRoI.y1 = projectRoD.y1;
        }
        if (srcRoI.x2 >= kOfxFlagInfiniteMax) {
            srcRoI.x2 = projectRoD.x2;
        }
        if (srcRoI.y2 >= kOfxFlagInfiniteMax) {
            srcRoI.y2 = projectRoD.y2;
        }
    }

    if ( _masked && ( doMasking || (mix != 1.) || someChannelsOnly ) ) {
        // masking or mixing, and the channels that are not transformed, also read the source under the output: compute the bounding box with the default ROI
        Coords::rectBoundingBox(srcRoI, args.regionOfInterest, &srcRoI);
    }

    // no need to set it on mask (the default ROI is OK)
    rois.setRegionOfInterest(*_srcClip, srcRoI);
} // getRegionsOfInterest

// the overridden render function
void
Transform3x3Plugin::render(const RenderArguments &args)
{
    // before any GPU work: a GPU render that the instance doesn't declare, or at a time that needs the CPU
    _gpu.checkRender(args);
    // instantiate the render code based on the pixel depth of the dst clip
    BitDepthEnum dstBitDepth    = _dstClip->getPixelDepth();
    int dstComponentCount  = _dstClip->getPixelComponentCount();

    assert(1 <= dstComponentCount && dstComponentCount <= 4);
    switch (dstComponentCount) {
    case 4:
        renderInternal<4>(args, dstBitDepth);
        break;
    case 3:
        renderInternal<3>(args, dstBitDepth);
        break;
    case 2:
        renderInternal<2>(args, dstBitDepth);
        break;
    case 1:
        renderInternal<1>(args, dstBitDepth);
        break;
    default:
        break;
    }
}

bool
Transform3x3Plugin::isIdentity(const IsIdentityArguments &args,
                               Clip * &identityClip,
                               double & /*identityTime*/
#ifdef OFX_EXTENSIONS_NUKE
                               , int& /*view*/, std::string& /*plane*/
#endif
                               )
{
    const double time = args.time;
    // In the new versions (eFilterClampNegative), Clamp at the identity sets the negative values to 0: the render
    // passes the source through and clips it (Transform3x3Processor::passesThrough), so it is no identity, unless the
    // mask and Mix keep the source (the clip comes before them). Deringing doesn't change the identity: it only pulls
    // a render toward its source values, and the identity's output is the source. The released versions' Clamp
    // (eFilterClampSourceRange) filters at the identity.
    const bool clamp = _clamp && _clamp->getValueAtTime(time);
    const bool clipNegative = clamp && _deringing;

    if (_dirBlurAmount) {
        double amount = 1.;
        _dirBlurAmount->getValueAtTime(time, amount);
        if (amount == 0.) {
            if ( !clipNegative || keepsSource(args) ) {
                identityClip = _srcClip;

                return true;
            }

            return false;
        }
    }

    // if there is motion blur, we suppose the transform is not identity
    double motionblur = _invert ? 1. : 0.; // default is 1 for GodRays, 0 for Mirror
    if (_motionblur) {
        _motionblur->getValueAtTime(time, motionblur);
    }
    double shutter = 0.;
    if (_shutter) {
        _shutter->getValueAtTime(time, shutter);
    }
    bool hasmotionblur = (shutter != 0. && motionblur != 0.);
    if (hasmotionblur) {
        return false;
    }

    if (clamp && !_deringing) {
        return false;
    }

    if ( !clipNegative && isIdentity(time) ) { // let's call the Transform-specific one first
        identityClip = _srcClip;

        return true;
    }

    // GENERIC
    if ( keepsSource(args) ) {
        identityClip = _srcClip;

        return true;
    }

    return false;
} // Transform3x3Plugin::isIdentity

// The mask and Mix of a masked plug-in keep the source in the render window: Mix 0, a render window outside the
// (non-inverted) mask RoD, or a channel selector that transforms no channel of the output
bool
Transform3x3Plugin::keepsSource(const IsIdentityArguments &args) const
{
    if (!_masked) {
        return false;
    }
    const double time = args.time;
    double mix = 1.;
    if (_mix) {
        _mix->getValueAtTime(time, mix);
    }

    return (ofxsMixClamped(mix, _mixClamp) == 0.) || // as the render
           ofxsMaskRoDExcludesRenderWindow(args, _maskClip, _maskApply, _maskInvert) ||
           ofxsProcessChannelsNone( _process.atTime(time), _dstClip->getPixelComponentCount() );
}

bool
Transform3x3Plugin::processesSomeChannelsOnly(double time) const
{
    return !ofxsProcessChannelsAll( _process.atTime(time), _dstClip->getPixelComponentCount() );
}

#ifdef OFX_EXTENSIONS_NUKE
// overridden getTransform
bool
Transform3x3Plugin::getTransform(const TransformArguments &args,
                                 Clip * &transformClip,
                                 double transformMatrix[9])
{
    // Even if the plugin advertizes it cannot transform, getTransform() may be called, e.g. to
    // get a transform for the overlays.
    // The filter settings (Filter, Clamp and Deringing) are not part of the transform: the effect that renders the
    // folded transform applies its own.
    //assert(!_masked); // this should never get called for masked plugins, since they don't advertise that they can transform
    //if (_masked) {
    //    return false;
    //}

    const double time = args.time;
    const bool blackOutside = _blackOutside && _blackOutside->getValueAtTime(time);
    // the params of the transform and its blur, as the RoD and the RoI read them
    const RegionBlurParams blur = getRegionBlurParams(time);
    // A directional blur with an Amount of 0 is the identity (isIdentity(args)), whatever the plug-in's transform at
    // amount 0: the returned matrix is then the identity (below), and the edge handling none, as at any identity;
    // without the edge handling of folded transforms (no Natron extensions), Extend Edges then doesn't decline the
    // transform
    const bool identity = blur.amountNone || isIdentity(time);

#ifdef OFXS_SUPPORT_HAS_TRANSFORM_EDGES
    // The edge handling is folded with the transform (openfx-misc#539): the transform is given whatever Black Outside
    // and Extend Edges, in draft and non-draft renders alike, and this effect's edge handling is reported in
    // args.transformEdges: Black Outside, else Extend Edges, else none; none at the identity, where neither changes the
    // image, and when the returned matrix is the identity (below). A host that folds it
    // (kNatronOfxImageEffectHostPropSupportsTransformEdges) attaches to the image it passes downstream the setting of
    // the folded effect closest to the source that is not none, which the effect that renders the folded transform
    // applies instead of its own (setupAndProcess). The fold is not exact: the settings of the folded effects downstream
    // of that one are dropped. Another host ignores the value, and the effect that renders the folded transform applies
    // its own settings, as the reference host does.
    if (blackOutside && !identity) {
        args.transformEdges = eTransformEdgesBlackOutside;
    } else if ( extendsEdges(time, blackOutside, identity) ) {
        args.transformEdges = eTransformEdgesExtend;
    } else {
        args.transformEdges = eTransformEdgesNone;
    }
#else
    // Without the edge handling of folded transforms (a build without the Natron extensions), Extend Edges gives no
    // transform: its RoD also covers the source RoD (getRegionOfDefinition), which a host that folds this transform
    // with others would not use, also in a draft render
    if ( extendsEdges(time, blackOutside, identity) ) {
        return false;
    }
#endif

    const bool fielded = args.fieldToRender == eFieldLower || args.fieldToRender == eFieldUpper;
    const std::optional<Matrix3x3> hostTransform = getHostTransform(time, args.renderView, args.renderScale, fielded,
                                                                    args.renderQualityDraft, blur);
    if (!hostTransform) {
        return false; // no transform available, render as usual
    }
    const Matrix3x3& transformPixel = *hostTransform;
    transformClip = _srcClip;
    transformMatrix[0] = transformPixel(0,0);
    transformMatrix[1] = transformPixel(0,1);
    transformMatrix[2] = transformPixel(0,2);
    transformMatrix[3] = transformPixel(1,0);
    transformMatrix[4] = transformPixel(1,1);
    transformMatrix[5] = transformPixel(1,2);
    transformMatrix[6] = transformPixel(2,0);
    transformMatrix[7] = transformPixel(2,1);
    transformMatrix[8] = transformPixel(2,2);
#ifdef OFXS_SUPPORT_HAS_TRANSFORM_EDGES
    // The returned matrix is the identity (a multiple of it, as ImageBase::getTransformIsIdentity says) also where
    // isIdentity(time) doesn't see it, e.g. once the render scale and the PARs are applied: folded, the effect is then a
    // pass-through, which has no edge handling, whatever Black Outside and Extend Edges
    const double* m = transformMatrix;
    if ( (m[1] == 0.) && (m[2] == 0.) && (m[3] == 0.) && (m[5] == 0.) && (m[6] == 0.) && (m[7] == 0.) &&
         (m[0] == m[4]) && (m[0] == m[8]) ) {
        args.transformEdges = eTransformEdgesNone;
    }
#endif

    return true;
} // Transform3x3Plugin::getTransform

// The transform that getTransform gives the host, in the pixel coordinates of renderScale (and of a field if fielded),
// with blur the params of the transform and its blur at time (getRegionBlurParams): none where it gives none, i.e. a
// blurred transform in a non-draft render, or a transform that can't be inverted. getRegionsOfInterest asks it too, to
// know whether the host clamps the RoI to the source's edges (hostClampsRoIToEdges).
std::optional<Matrix3x3>
Transform3x3Plugin::getHostTransform(double time,
                                     int view,
                                     const OfxPointD& renderScale,
                                     bool fielded,
                                     bool draft,
                                     const RegionBlurParams& blur)
{
    // A blurred transform is not one matrix: with motion blur or directional blur, no transform, except in draft
    // renders, which the host folds as if there were no blur (Natron also draws the overlays of the upstream effects
    // through the transform of a draft render)
    if ( !draft && ( blur.directionalBlur || blur.shutterBlurred() ) ) {
        return std::nullopt;
    }

    // the transform of the render without blur (getRenderInverseTransforms, Motion Blur 0): at the Amount with
    // directional blur, else at 1; the identity at Amount 0 (as getTransform's identity)
    Matrix3x3 invtransform;
    if (blur.amountNone) {
        invtransform.setIdentity();
    } else if ( !getInverseTransformCanonicalSnapped(time, view, singleTransformAmount(blur.directionalBlur, blur.amountTo),
                                                     blur.invert, &invtransform) ) {
        return std::nullopt;
    }

    // invert it
    Matrix3x3 transformCanonical;
    if ( !invtransform.inverse(&transformCanonical) ) {
        return std::nullopt;
    }
    const double srcpixelaspectratio = ( _srcClip && _srcClip->isConnected() ) ? _srcClip->getPixelAspectRatio() : 1.;
    const double dstpixelaspectratio = _dstClip ? _dstClip->getPixelAspectRatio() : 1.;

    return ( ofxsMatCanonicalToPixel(dstpixelaspectratio, renderScale.x, renderScale.y, fielded) *
             transformCanonical *
             ofxsMatPixelToCanonical(srcpixelaspectratio, renderScale.x, renderScale.y, fielded) );
}

#ifdef OFXS_SUPPORT_HAS_TRANSFORM_EDGES
// Whether the host clamps the source RoI to the source's edges, so that getRegionsOfInterest doesn't
// (ofxsTransformRoIToNearestEdge), with blur the params at time (getRegionBlurParams). The contract is the
// documentation of kNatronOfxImageEffectHostPropSupportsTransformEdges in ofxNatron.h
// (https://github.com/NatronGitHub/openfx/pull/507): a host that sets it to 1 and can transform
// (kFnOfxImageEffectCanTransform) clamps the region of interest of a transform effect's input, with the rule and the
// strip of ofxsTransformRoIToNearestEdge, against the RoD of the source it actually fetches, wherever the edges may
// repeat there:
// - an effect that can transform (not masked, Transform3x3Describe), when the transform action gives a transform in a
//   non-draft render, whatever the quality of the current render (getHostTransform: no motion blur or directional
//   blur, an inverse); otherwise the host doesn't fold it nor into it, and this action clamps the RoI itself;
// - a masked effect, which only applies transforms: the host folds the upstream transforms into its Source whether or
//   not its transform action succeeds, so it always owns the clamp. If the action fails (a blur, no inverse), the edge
//   value is unknown and counts as repeating.
// In the remaining cases (Black Outside, nothing folded, or a folded value that doesn't repeat the edges) the edges are
// black and no clamp is needed. In a draft render without a request pass, a host may fold into a blurred effect that
// can transform and fetch the whole RoD of the source of the fold instead.
// The host tells the two kinds apart by the instance's kFnOfxImageEffectCanTransform, and this function by _masked: an
// unmasked effect that turns kFnOfxImageEffectCanTransform off at run time (Reformat without Preserve BBox) is one
// that only applies transforms for the host. The two still agree while its transform action succeeds, which it does
// unless a format is empty. Keep in step with ofxNatron.h and with the host (Natron's
// EffectInstance::getOwnTransformRepeatedEdgesInput()).
bool
Transform3x3Plugin::hostClampsRoIToEdges(double time,
                                         int view,
                                         const OfxPointD& renderScale,
                                         const RegionBlurParams& blur)
{
    if ( !getImageEffectHostDescription()->supportsTransformEdges || !getImageEffectHostDescription()->canTransform ) {
        return false;
    }

    return _masked || getHostTransform(time, view, renderScale, /*fielded=*/false, /*draft=*/false, blur).has_value();
}
#endif // OFXS_SUPPORT_HAS_TRANSFORM_EDGES

#endif // ifdef OFX_EXTENSIONS_NUKE

size_t
Transform3x3Plugin::getInverseTransforms(double time,
                                         int view,
                                         OfxPointD renderscale,
                                         bool fielded,
                                         double srcpixelAspectRatio,
                                         double dstpixelAspectRatio,
                                         bool invert,
                                         double shutter,
                                         ShutterOffsetEnum shutteroffset,
                                         double shuttercustomoffset,
                                         Matrix3x3* invtransform,
                                         size_t invtransformsizealloc) const
{
    OfxRangeD range;

    shutterRange(time, shutter, shutteroffset, shuttercustomoffset, &range);
    double t_start = range.min;
    double t_end = range.max; // shutter time
    bool allequal = true;
    size_t invtransformsize = invtransformsizealloc;
    Matrix3x3 canonicalToPixel = ofxsMatCanonicalToPixel(srcpixelAspectRatio, renderscale.x, renderscale.y, fielded);
    Matrix3x3 pixelToCanonical = ofxsMatPixelToCanonical(dstpixelAspectRatio, renderscale.x, renderscale.y, fielded);
    Matrix3x3 invtransformCanonical;

    for (size_t i = 0; i < invtransformsize; ++i) {
        double t = (i == 0) ? t_start : ( t_start + i * (t_end - t_start) / (double)(invtransformsizealloc - 1) );
        bool success = getInverseTransformCanonicalSnapped(t, view, 1., invert, &invtransformCanonical);
        if (success) {
            invtransform[i] = canonicalToPixel * invtransformCanonical * pixelToCanonical;
        } else {
            invtransform[i].setNullTransform();
        }
        allequal = allequal && (invtransform[i] == invtransform[0]);
    }
    if (allequal) { // there is only one transform, no need to do motion blur!
        invtransformsize = 1;
    }

    return invtransformsize;
}

size_t
Transform3x3Plugin::getInverseTransformsBlur(double time,
                                             int view,
                                             OfxPointD renderscale,
                                             bool fielded,
                                             double srcpixelAspectRatio,
                                             double dstpixelAspectRatio,
                                             bool invert,
                                             double amountFrom,
                                             double amountTo,
                                             Matrix3x3* invtransform,
                                             double *amount,
                                             size_t invtransformsizealloc) const
{
    bool allequal = true;
    Matrix3x3 canonicalToPixel = ofxsMatCanonicalToPixel(srcpixelAspectRatio, renderscale.x, renderscale.y, fielded);
    Matrix3x3 pixelToCanonical = ofxsMatPixelToCanonical(dstpixelAspectRatio, renderscale.x, renderscale.y, fielded);
    Matrix3x3 invtransformCanonical;
    size_t invtransformsize = 0;

    for (size_t i = 0; i < invtransformsizealloc; ++i) {
        //double a = 1. - i / (double)(invtransformsizealloc - 1); // Theoretically better
        double a = 1. - (i + 1) / (double)(invtransformsizealloc); // To be compatible with Nuke (Nuke bug?)
        double amt = amountFrom + (amountTo - amountFrom) * a;
        bool success = getInverseTransformCanonicalSnapped(time, view, amt, invert, &invtransformCanonical);
        if (success) {
            if (amount) {
                amount[invtransformsize] = amt;
            }
            invtransform[invtransformsize] = canonicalToPixel * invtransformCanonical * pixelToCanonical;
            allequal = allequal && (invtransform[invtransformsize] == invtransform[0]);
            ++invtransformsize;
        }
    }
    if ( (invtransformsize != 0) && allequal ) { // there is only one transform, no need to do motion blur!
        invtransformsize = 1;
    }

    return invtransformsize;
}

void
Transform3x3Plugin::changedClip(const InstanceChangedArgs &args,
                                const string &clipName)
{
    (void)clipName;
    _gpu.changedClip(args);
}

void
Transform3x3Plugin::purgeCaches()
{
    // the layer's buffers are the binary's, not the instance's (kOfxActionPurgeCaches is sent per instance): any
    // instance that may render on the GPU releases them; the next GPU render allocates again
    if (Transform3x3Detail::gGPU.purge && _gpu.declaresAny()) {
        Transform3x3Detail::gGPU.purge();
    }
}

// override changedParam
void
Transform3x3Plugin::changedParam(const InstanceChangedArgs &args,
                                 const string &paramName)
{
    // must clear persistent message, or render() is not called by Nuke after an error
    clearPersistentMessage();
    _gpu.changedParam(args, paramName);
    if ( (paramName == kParamTransform3x3Invert) ||
         ( paramName == kParamShutter) ||
         ( paramName == kParamShutterOffset) ||
         ( paramName == kParamShutterCustomOffset) ) {
        // Motion Blur is the only parameter that doesn't matter
        assert(paramName != kParamTransform3x3MotionBlur);

        changedTransform(args);
    }
    if ( (paramName == kParamFilterBlackOutside) && _extendEdges && _blackOutside ) {
        _extendEdges->setEnabled( !_blackOutside->getValueAtTime(args.time) );
    }
    if (paramName == kParamTransform3x3DirectionalBlur && _directionalBlur) {
        bool directionalBlur;
        _directionalBlur->getValueAtTime(args.time, directionalBlur);
        _shutter->setEnabled(!directionalBlur);
        _shutteroffset->setEnabled(!directionalBlur);
        _shuttercustomoffset->setEnabled(!directionalBlur);
    }
}

// this method must be called by the derived class when the transform was changed
void
Transform3x3Plugin::changedTransform(const InstanceChangedArgs &args)
{
    if (_placedByTimings) {
        _gpu.update(args.time);
    }
}
} // namespace OFX
