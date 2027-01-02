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

#ifndef openfx_supportext_ofxsTransform3x3_h
#define openfx_supportext_ofxsTransform3x3_h

#include <memory>
#include <optional>

#include <vector>

#include "ofxsImageEffect.h"
#include "ofxsGPUDecision.h"
#include "ofxsTransform3x3Processor.h"
#include "ofxsTime.h"
#include "ofxsMacros.h"

#define kParamTransform3x3Invert "invert"
#define kParamTransform3x3InvertLabel "Invert"
#define kParamTransform3x3InvertHint "Invert the transform."

#define kParamTransform3x3MotionBlur "motionBlur"
#define kParamTransform3x3MotionBlurLabel "Motion Blur"
#define kParamTransform3x3MotionBlurHint "Quality of motion blur rendering. 0 disables motion blur, 1 is a good value. Increasing this slows down rendering."

// opt-in (extendEdges of Transform3x3DescribeInContextEnd): with Black Outside off, the RoD also contains the source's RoD
#define kParamTransform3x3ExtendEdges "extendEdges"
#define kParamTransform3x3ExtendEdgesLabel "Extend Edges"
#define kParamTransform3x3ExtendEdgesHint "When Black outside is unchecked, the output also covers the region of the source image, where the pixels outside the transformed image repeat its edge pixels (under a perspective, the pixels behind the camera stay transparent). Ignored when Black outside is checked."

// extra parameters for DirBlur:

#define kParamTransform3x3DirBlurAmount "amount"
#define kParamTransform3x3DirBlurAmountLabel "Amount"
#define kParamTransform3x3DirBlurAmountHint "Amount of blur transform to apply. A value of 1 means to apply the full transform range. A value of 0 means to apply no blur at all. Default is 1."

#define kParamTransform3x3DirBlurCentered "centered"
#define kParamTransform3x3DirBlurCenteredLabel "Centered"
#define kParamTransform3x3DirBlurCenteredHint "When checked, apply directional blur symmetrically around the neutral position."

#define kParamTransform3x3DirBlurFading "fading"
#define kParamTransform3x3DirBlurFadingLabel "Fading"
#define kParamTransform3x3DirBlurFadingHint "Controls the fading function. A value of 1 corresponds to linear fading. A value of 0 disables fading. Default is 0."

// extra parameters for non-DirBlur

#define kParamTransform3x3DirectionalBlur "directionalBlur"
#define kParamTransform3x3DirectionalBlurLabel "Directional Blur Mode"
#define kParamTransform3x3DirectionalBlurHint "Motion blur is computed from the original image to the transformed image, each parameter being interpolated linearly. The motionBlur parameter must be set to a nonzero value, and the blackOutside parameter may have an important effect on the result."

namespace OFX {
namespace Transform3x3Detail {
// The GPU functions of Transform3x3Plugin, null unless the binary builds the component TRANSFORM3X3_GPU, whose
// ofxsTransform3x3GPU.cpp sets them when the binary is loaded: TRANSFORM3X3's own sources then compile the same in
// every target, and one compilation of them can serve targets with and without the GPU render
// (supportext_object_library()). render: transform3x3ProcessGPU(); purge: ofxsGPUPurge().
struct GPUFunctions
{
    void (*render)(const Transform3x3ProcessorBase& processor, const RenderArguments& args);
    void (*purge)();
};

extern GPUFunctions gGPU;
} // namespace Transform3x3Detail

////////////////////////////////////////////////////////////////////////////////
/** @brief The plugin that does our work */
class Transform3x3Plugin
    : public OFX::ImageEffect
{
protected:
    // do not need to delete these, the ImageEffect is managing them for us
    OFX::Clip *_dstClip;
    OFX::Clip *_srcClip;
    OFX::Clip *_maskClip;

public:

    enum Transform3x3ParamsTypeEnum
    {
        eTransform3x3ParamsTypeNone = 0,
        eTransform3x3ParamsTypeDirBlur,
        eTransform3x3ParamsTypeMotionBlur
    };

    /** @brief ctor. gpuApis: the GPU APIs that the plug-in version's describe gave to ofxsGPUDescribe(), the same set
        (Transform3x3GPUApis() for a version that renders on the GPU), and the empty set GPUApiSet() for a version that
        declares none (the GPU decision, _gpu). No default: every subclass passes its set */
    Transform3x3Plugin(OfxImageEffectHandle handle,
                       bool masked,
                       Transform3x3ParamsTypeEnum paramsType,
                       const OFX::GPUApiSet& gpuApis);

    /** @brief destructor */
    virtual ~Transform3x3Plugin();

    // a default implementation of isIdentity is provided, which may be overridden by the derived class
    virtual bool isIdentity(double /*time*/)
    {
        return false;
    }

    /** @brief recover a transform matrix from an effect */
    virtual bool getInverseTransformCanonical(double time, int view, double amount, bool invert, OFX::Matrix3x3* invtransform) const = 0;

    /** @brief getInverseTransformCanonical(), with its negligible entries set to 0 (ofxsMatSnapNegligible):
        the render, the RoD, the RoI and the transform given to the host all take it from here, so that
        they agree, and a rotation by 90 degrees built from cos and sin is exactly axis-swapped */
    bool getInverseTransformCanonicalSnapped(double time, int view, double amount, bool invert, OFX::Matrix3x3* invtransform) const;


    // The following functions override those in OFX::ImageEffect

    // override the rod call (not final, since overriden by Reformat)
    virtual bool getRegionOfDefinition(const OFX::RegionOfDefinitionArguments &args, OfxRectD &rod) OVERRIDE;

    // override the roi call (not final: a plug-in whose render reads more of the source overrides it; a replacement
    // covers what its render reads, including those of the base's additions that apply, see its definition)
    virtual void getRegionsOfInterest(const OFX::RegionsOfInterestArguments &args, OFX::RegionOfInterestSetter &rois) OVERRIDE;

    /* Override the render */
    virtual void render(const OFX::RenderArguments &args) OVERRIDE;

    // override isIdentity
    virtual bool isIdentity(const OFX::IsIdentityArguments &args, OFX::Clip * &identityClip, double &identityTime
#ifdef OFX_EXTENSIONS_NUKE
                            , int& view
                            , std::string& plane
#endif
                            ) OVERRIDE FINAL;

#ifdef OFX_EXTENSIONS_NUKE
    /** @brief recover a transform matrix from an effect */
    virtual bool getTransform(const OFX::TransformArguments & args, OFX::Clip * &transformClip, double transformMatrix[9]) OVERRIDE;
#endif

    // override changedParam. note that the derived class MUST explicitly call this method after handling its own parameter changes
    virtual void changedParam(const OFX::InstanceChangedArgs &args, const std::string &paramName) OVERRIDE;

    // override changedClip: a derived class that overrides it MUST call this method too (the GPU decision reads the
    // output's depth and components)
    virtual void changedClip(const OFX::InstanceChangedArgs &args, const std::string &clipName) OVERRIDE;

    // override purgeCaches: releases the buffers that the GPU layer keeps for reuse (ofxsGPUPurge()) in a binary with
    // the component TRANSFORM3X3_GPU, if the instance may render on the GPU (the constructor got GPU APIs); else
    // nothing. A derived class that overrides it MUST call this method too
    virtual void purgeCaches() OVERRIDE;

    // this method must be called by the derived class when the transform was changed (setGPUPlacement() follows it)
    void changedTransform(const OFX::InstanceChangedArgs &args);

protected:
    size_t getInverseTransforms(double time,
                                int view,
                                OfxPointD renderscale,
                                bool fielded,
                                double srcpixelAspectRatio,
                                double dstpixelAspectRatio,
                                bool invert,
                                double shutter,
                                ShutterOffsetEnum shutteroffset,
                                double shuttercustomoffset,
                                OFX::Matrix3x3* invtransform,
                                size_t invtransformsizealloc) const;

    size_t getInverseTransformsBlur(double time,
                                    int view,
                                    OfxPointD renderscale,
                                    bool fielded,
                                    double srcpixelAspectRatio,
                                    double dstpixelAspectRatio,
                                    bool invert,
                                    double amountFrom,
                                    double amountTo,
                                    OFX::Matrix3x3* invtransform,
                                    double* amount,
                                    size_t invtransformsizealloc) const;

    // the inverse transforms of the render (see getRenderInverseTransforms() in the .cpp)
    struct RenderInverseTransforms
    {
        std::vector<OFX::Matrix3x3> invtransform; // in pixel coordinates, from the output to the source
        std::vector<double> invtransformalpha; // their weights (empty: uniform)
        double motionblur = 0.; // the motion blur quality (0 for a single transform)
        // with a single transform, the time it is taken at: the render's time, or the shutter's start when every sample
        // over the shutter gives the same transform (getInverseTransforms)
        double transformTime = 0.;
    };

    RenderInverseTransforms getRenderInverseTransforms(double time, int view, const OfxPointD& renderScale, bool fielded,
                                                       double srcpixelAspectRatio, double dstpixelAspectRatio) const;

    // Downscale Filtering at time (kParamFilterDownscale; Supersampling without the param). A value that is not one of
    // the param's options gives Exact, and *known false if known is given: the render then fails (#306).
    FilterDownscaleEnum getDownscale(double time, bool* known = NULL) const;

    // how much the prefilter widens the source RoI of the output region roi, in canonical coordinates, with
    // Downscale Filtering downscale (Exact or Feline), for the filter of radius prefilterRadius, and for a
    // transform the host may attach to the source image if hostTransform (see the .cpp)
    OfxPointD getPrefilterRoIExpansion(double time, int view, const OfxPointD& renderScale, const OfxRectD& roi,
                                       FilterEnum filter, FilterDownscaleEnum downscale, bool hostTransform) const;

    // The exact RoD margins, off by default (the RoD of the released plug-in versions). Call it only
    // from the subclass's constructor, according to its plug-in version, since it changes the rendered
    // output (the RoD and RoI actions read it from other threads, so a later write is a data race):
    // - with Black Outside, the RoD contains the filter's soft edge beyond the transformed source
    //   (the source RoD, enclosed in pixels, is expanded by the filter's support; exact with Downscale
    //   Filtering Exact and Feline too, by a rule of the render, see the .cpp), in addition to the one pixel, which
    //   cuts the soft edge where support * scale exceeds it: scaling up above 2x for Bilinear and Cubic,
    //   above 2/3x for the 4-tap filters, above 0.4x for Lanczos6, and also rotations at scale 1
    //   (SupportExt#258);
    // - with motion blur or directional blur, the margin between the sampled transforms of the RoD
    //   and RoI is measured in the image plane (x/z, y/z), not in homogeneous coordinates, whose
    //   arbitrary scale made it too large or too small for projective transforms (SupportExt#259).
    void setExactRoDMargins(bool exact)
    {
        _exactRoDMargins = exact;
    }

    // The clamp of the mask weight (MaskClampEnum, ofxsMaskMix.h), eMaskClampNone by default (the released plug-in
    // versions). Call it only from the subclass's constructor, according to its plug-in version, as setExactRoDMargins().
    void setMaskClamp(MaskClampEnum maskClamp)
    {
        _maskClamp = maskClamp;
    }

    // What a Mix outside [0, 1] does (MixClampEnum, ofxsMaskMix.h), eMixClamp by default (as most of the reference
    // host's nodes). Call it only from the subclass's constructor, as setMaskClamp().
    void setMixClamp(MixClampEnum mixClamp)
    {
        _mixClamp = mixClamp;
    }

    // Tells the host where the GPU is worth it, by the timings of ofxsTransform3x3Placement.h: even alone, only next
    // to GPU effects, or nowhere (GPUInstanceDecision::placeWith(), doc/gpu-filters.md, Section 9.6). The host
    // chooses. Off by default: a plug-in whose scale comes from its input or a camera (Reformat, Card3D), or with its
    // own kernels (GodRays), doesn't call it. Call it once, last in the subclass's constructor: it calls
    // getInverseTransformCanonical(). Null entries are left out.
    // position: the parameters that only move the image (a translation, the centre of a rotation), which count only for
    // whether motion blur applies; shape: the other parameters that getInverseTransformCanonical() reads (Invert is the
    // base class's); perspective: whether they can give a perspective. The subclass calls changedTransform(), or this
    // class's changedParam(), when one of them changes.
    void setGPUPlacement(const std::vector<OFX::ValueParam*>& position,
                         const std::vector<OFX::ValueParam*>& shape,
                         bool perspective);

private:
    /* internal render function */
    template <class PIX, int nComponents, int maxValue>
    void renderInternalForBitDepth(const OFX::RenderArguments &args);

    template <int nComponents>
    void renderInternal(const OFX::RenderArguments &args, OFX::BitDepthEnum dstBitDepth);

    /* set up and run a processor */
    void setupAndProcess(Transform3x3ProcessorBase &, const OFX::RenderArguments &args);

    bool isIdentity(double time, OFX::Clip * &identityClip, double &identityTime);

    // the parameters of the motion blur and directional blur that the RoD and RoI read
    struct RegionBlurParams
    {
        bool invert = false;
        double motionblur = 1.; // the motion blur quality (default for GodRays)
        bool directionalBlur = false;
        double amountFrom = 0.;
        double amountTo = 1.;
        // DirBlur's Amount is 0: the transform is the identity (getTransform, getHostTransform)
        bool amountNone = false;
        double shutter = 0.;
        ShutterOffsetEnum shutteroffset = eShutterOffsetCentered;
        double shuttercustomoffset = 0.;

        // motion blur from the shutter (not directional blur)
        bool shutterBlurred() const
        {
            return shutter != 0. && !directionalBlur && motionblur != 0.;
        }
    };

    RegionBlurParams getRegionBlurParams(double time) const;

#ifdef OFX_EXTENSIONS_NUKE
    // the transform that getTransform gives the host, with the blur params blur at time (see its definition)
    std::optional<OFX::Matrix3x3> getHostTransform(double time,
                                                   int view,
                                                   const OfxPointD& renderScale,
                                                   bool fielded,
                                                   bool draft,
                                                   const RegionBlurParams& blur);
#endif
#ifdef OFXS_SUPPORT_HAS_TRANSFORM_EDGES
    // the host clamps the source RoI to the source's edges (see its definition)
    bool hostClampsRoIToEdges(double time,
                              int view,
                              const OfxPointD& renderScale,
                              const RegionBlurParams& blur);
#endif

    // the Filter at time that the RoD and the RoI read: Cubic without the param, and also for a value outside
    // FilterEnum (the render then fails)
    FilterEnum getRegionFilter(double time) const;

    // Extend Edges applies at time: the plug-in opted in and it is checked, Black Outside is off, and the transform is
    // not the identity
    bool extendsEdges(double time, bool blackOutside, bool identity) const;

    void transformRegion(const OfxRectD &rectFrom,
                         double time,
                         int view,
                         const RegionBlurParams &blur,
                         bool isIdentity,
                         OfxRectD *rectTo);

protected:
    // Transform3x3-GENERIC
    Transform3x3ParamsTypeEnum _paramsType;
    OFX::BooleanParam* _invert;
    // GENERIC
    OFX::ChoiceParam* _filter;
    OFX::BooleanParam* _clamp;
    // NULL in the released versions (eFilterClampSourceRange); its presence selects eFilterClampNegative
    // (FilterClampEnum, filterClamp of Transform3x3DescribeOptions)
    OFX::BooleanParam* _deringing;
    OFX::BooleanParam* _blackOutside;
    OFX::BooleanParam* _extendEdges; // NULL if the plug-in has no Extend Edges param (Transform3x3DescribeInContextEnd)
    OFX::ChoiceParam* _downscale; // may be NULL (kParamFilterDownscale, optional: Supersampling)
    FilterDownscaleSetEnum _downscaleOptions; // the options of _downscale: all, or Exact and Supersampling (by their number)
    OFX::DoubleParam* _motionblur;
    OFX::DoubleParam* _dirBlurAmount; // DirBlur only
    OFX::BooleanParam* _dirBlurCentered; // DirBlur only
    OFX::DoubleParam* _dirBlurFading; // DirBlur only
    OFX::BooleanParam* _directionalBlur; // non-DirBlur
    OFX::DoubleParam* _shutter; // non-DirBlur
    OFX::ChoiceParam* _shutteroffset; // non-DirBlur
    OFX::DoubleParam* _shuttercustomoffset; // non-DirBlur
    bool _masked;
    OFX::DoubleParam* _mix;
    OFX::BooleanParam* _maskApply;
    OFX::BooleanParam* _maskInvert;
    OFX::BooleanParam* _maskFringe; // NULL if the plug-in has no Fringe param (Transform3x3DescribeInContextEnd)
    OFX::OfxsProcessParams _process; // the channel selector of the masked plug-ins (NULLs if none)
    // the instance's GPU "supported" properties and the render's check (doc/gpu-filters.md, Section 9): Rows (compat)
    // needs the CPU; nothing, and every GPU render refused, without the constructor's GPU APIs
    OFX::GPUInstanceDecision _gpu;

    // whether the channel selector leaves some channels of the output untransformed (they are the source's)
    bool processesSomeChannelsOnly(double time) const;

private:
    // the answer of setGPUPlacement(), whose arguments it takes
    OFX::GPUPlacementEnum getGPUPlacement(double time, const std::vector<OFX::ValueParam*>& position,
                                          const std::vector<OFX::ValueParam*>& shape, bool perspective) const;

    // whether the mask and Mix keep the source in the render window (isIdentity)
    bool keepsSource(const OFX::IsIdentityArguments &args) const;

    bool _exactRoDMargins; // see setExactRoDMargins()
    MaskClampEnum _maskClamp; // see setMaskClamp()
    MixClampEnum _mixClamp; // see setMixClamp()
    bool _placedByTimings; // setGPUPlacement() was called
};

// The describe helpers (ofxsTransform3x3Describe.cpp, in the TRANSFORM3X3 component).
void Transform3x3Describe(OFX::ImageEffectDescriptor &desc, bool masked);

#ifdef OFXS_TRANSFORM3X3_GPU
// The GPU render of Transform3x3Plugin (ofxsTransform3x3GPU.cpp, in the TRANSFORM3X3_GPU component, which defines
// OFXS_TRANSFORM3X3_GPU). Transform3x3GPUApis() is the one list of its APIs: OpenCL, Metal and CUDA, of which it keeps
// those that the build has and OFXS_GPU_DISABLE leaves on (ofxsGPUAvailable()). The build has CUDA where the target that
// has TRANSFORM3X3_GPU also has GPU_CUDA, which needs a clang with the NVPTX target and doesn't exist on Apple's
// platforms (cmake/SupportExt.cmake); without it, the plug-in declares OpenCL or Metal only.
// A plug-in version that renders on the GPU gives one set, Transform3x3GPUApis(), to ofxsGPUDescribe() in its describe
// and to the Transform3x3Plugin constructor of its instances, whose GPU decision then declares those APIs on the
// instance unless its parameters need the CPU, and refuses a GPU render of any other API; the other versions give
// the empty set to their instances.
OFX::GPUApiSet Transform3x3GPUApis();
#endif

OFX::PageParamDescriptor * Transform3x3DescribeInContextBegin(OFX::ImageEffectDescriptor &desc, OFX::ContextEnum context, bool masked);

// Which filtering parameters Transform3x3DescribeInContextEnd() defines: the default keeps the parameters
// of the previous versions; a plug-in opts in to the sinc-based filters (Lanczos4, Lanczos6, Sinc4,
// appended to Filter) and the Downscale Filtering choice (all its options), right after Black Outside, so
// that the parameters that Nuke also has keep its order. OFX hosts identify parameters by name, so a
// parameter added in the middle doesn't affect saved projects. downscaleDefault is the choice's default
// (with eTransform3x3FilteringSincPrefilter only), Exact unless given; a released plug-in version, which filtered with
// supersampling before the choice, passes Supersampling, so that its projects render as before. maskFringe (masked
// only) opts in to the Fringe checkbox of the mask (ofxsMaskDescribeParams), which Transform3x3Plugin then applies.
// extendEdges opts in to the Extend Edges checkbox (kParamTransform3x3ExtendEdges, off by default): when it is checked,
// Black Outside is off and the transform is not the identity, the RoD is the union of the transformed source RoD and
// the source RoD, and getTransform gives the transform and reports Extend Edges (TransformArguments::transformEdges) to
// a host that folds the edge handling of transforms (built without the Natron extensions, hence without
// OFXS_SUPPORT_HAS_TRANSFORM_EDGES, it gives no transform). The image renders as with Black Outside off: outside the
// transformed image, the filters repeat the source's edge pixels (in every motion blur sample; behind the camera of a
// perspective, the pixels stay transparent). filterClamp (Transform3x3DescribeOptions only) is the mode of Clamp,
// which also describes Deringing with eFilterClampNegative (FilterClampEnum, ofxsFilter.h): the plug-in's new versions
// pass ofxsFilterClampFromMajor(majorVersion, kNewMajor), and Transform3x3Plugin renders with the mode that the
// Deringing param's presence gives. mixClamp (Transform3x3DescribeOptions only, masked only) gives Mix its hard range
// (ofxsMixDescribeParams): pass the MixClampEnum that the instance passes to setMixClamp().
enum Transform3x3FilteringEnum
{
    eTransform3x3FilteringCubic = 0, // Impulse to Notch, supersampling when scaling down
    eTransform3x3FilteringSincPrefilter, // also Lanczos4, Lanczos6, Sinc4 and Downscale Filtering
};

// The options of Transform3x3DescribeInContextEnd (see above); the defaults keep the previous versions' params, e.g.
// Transform3x3DescribeOptions o; o.filtering = eTransform3x3FilteringSincPrefilter; o.downscaleDefault = (majorVersion >= 2)
// ? eFilterDownscaleExact : eFilterDownscaleSupersampling; o.filterClamp = ofxsFilterClampFromMajor(majorVersion, 2);
struct Transform3x3DescribeOptions
{
    Transform3x3FilteringEnum filtering = eTransform3x3FilteringCubic;
    FilterDownscaleEnum downscaleDefault = eFilterDownscaleExact;
    bool maskFringe = false;
    bool extendEdges = false;
    FilterClampEnum filterClamp = FilterClampEnum::eFilterClampSourceRange;
    MixClampEnum mixClamp = MixClampEnum::eMixClamp;
};

void Transform3x3DescribeInContextEnd(OFX::ImageEffectDescriptor &desc, OFX::ContextEnum context, OFX::PageParamDescriptor* page, bool masked, OFX::Transform3x3Plugin::Transform3x3ParamsTypeEnum paramsType,
                                      const Transform3x3DescribeOptions& options);

// The same, with the options before filterClamp as arguments
void Transform3x3DescribeInContextEnd(OFX::ImageEffectDescriptor &desc, OFX::ContextEnum context, OFX::PageParamDescriptor* page, bool masked, OFX::Transform3x3Plugin::Transform3x3ParamsTypeEnum paramsType,
                                      Transform3x3FilteringEnum filtering = eTransform3x3FilteringCubic,
                                      FilterDownscaleEnum downscaleDefault = eFilterDownscaleExact,
                                      bool maskFringe = false,
                                      bool extendEdges = false);
} // namespace OFX
#endif /* defined(openfx_supportext_ofxsTransform3x3_h) */
