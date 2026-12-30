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
 * OFX Masking/Mixing help functions
 */

#ifndef Misc_ofxsMaskMix_h
#define Misc_ofxsMaskMix_h

#include <algorithm> // max, min
#include <cfloat> // DBL_MAX, FLT_EPSILON, FLT_MAX
#include <cmath> // copysign

#include <ofxsImageEffect.h>
#include "ofxsParamHelpers.h" // the check of defineChoiceParamByID()
#include "ofxsCoords.h"
#include "ofxsMacros.h" // ALWAYS_INLINE
#include "ofxsNonFinite.h"

#define kParamPremult "premult"
#define kParamPremultLabel "(Un)premult"
#define kParamPremultHint \
    "Divide the image by the alpha channel before processing, and re-multiply it afterwards. " \
    "Use if the input images are premultiplied."
// The hint of the plug-in versions with PremultRuleEnum::ePremultRuleReference (ofxsPremultDescribeParams).
#define kParamPremultHintReference \
    "Divide the color by the alpha channel (by 1 - alpha with Invert) before processing, and multiply it back by the " \
    "same value afterwards. The alpha itself is left unchanged. Where that value is 0 or negative, the color is " \
    "black; where it is 1 or more, the color is processed as it is. Use if the input images are premultiplied. " \
    "To process the alpha too, uncheck this and put an Unpremult node before this one and a Premult node after it."

// The sentence of the plug-in descriptions about the (Un)premult default (ofxsPremultUpdateFromSourceClip).
#define kParamPremultAutoDescription \
    "\n\n(Un)premult is checked when a premultiplied input is connected, so that the colors are processed " \
    "unpremultiplied (and unchecked for an opaque or unpremultiplied one), as long as it was not changed by hand; " \
    "uncheck it to process the premultiplied values."

#define kParamPremultChannel "premultChannel"
#define kParamPremultChannelLabel "By"
#define kParamPremultChannelHint \
    "The channel to use for (un)premult."
#define kParamPremultChannelR "R", "R channel from input", "r"
#define kParamPremultChannelG "G", "G channel from input", "g"
#define kParamPremultChannelB "B", "B channel from input", "b"
#define kParamPremultChannelA "A", "A channel from input", "a"

#define kParamPremultInvert "premultInvert"
#define kParamPremultInvertLabel "Invert"
#define kParamPremultInvertHint \
    "When checked, (un)premult divides by 1 - alpha before processing, and re-multiplies by it afterwards, " \
    "instead of alpha."

#define kParamMix "mix"
#define kParamMixLabel "Mix"
#define kParamMixHint "Mix factor between the original and the transformed image."
#define kParamMaskApply "mask"
#define kParamMaskApplyLabel "Mask"
#define kParamMaskApplyHint "When checked, mask is applied."
#define kParamMaskInvert "maskInvert"
#define kParamMaskInvertLabel "Invert Mask"
#define kParamMaskInvertHint "When checked, the effect is fully applied where the mask is 0."
#define kParamMaskFringe "maskFringe"
#define kParamMaskFringeLabel "Fringe"
#define kParamMaskFringeHint "When checked, the effect is only applied at the soft edge of the mask: fully where the mask " \
    "is 0.5, less and less towards 0 and 1, and not where the mask is 0 or 1 or outside 0..1 (the weight is " \
    "4m(1-m), for the mask value m). With Invert Mask, the opposite (1-4m(1-m)): the effect is applied fully " \
    "outside and inside the mask, where it is 0 or 1, and not where it is 0.5."

namespace OFX {
/// The rule of the (un)premult of ofxsUnPremult, ofxsPremult, the functions that call them, and the copiers of
/// ofxsCopier.h (PixelProcessorFilterBase::setPremultMaskMix), for an RGBA pixel whose alpha a is normalised by
/// maxValue, and b = a, or b = 1 - a with premultInvert:
/// - ePremultRuleLegacy (the default), the released versions' rule: the colour is divided by b where FLT_EPSILON < b
///   (above 1 too, an infinite b as FLT_MAX), and multiplied by the alpha of the processed pixel, clamped to
///   [0, FLT_MAX] (by 1 - that alpha with premultInvert, where it is in (0, 1));
/// - ePremultRuleReference, the reference host's rule (measured on its Add and Multiply with "(un)premult by"): out =
///   op(c / b) * b and out.a = a, bit for bit, where a is the alpha of the input (the premult functions and copiers
///   write it after the mask and the mix, so at every Mix and mask weight, NaN included); where b <= 0 (-inf
///   included), the colour is black (+0, as measured); where b >= 1, +inf and NaN included, the colour is op(c),
///   neither divided nor multiplied. No FLT_EPSILON threshold: every 0 < b < 1 divides, subnormals included (measured
///   down to the smallest, 1.4e-45). The quotient overflows to +-inf (ofxsNonFinite.h) only where b < |c| / FLT_MAX:
///   for |c| <= 1, only for a subnormal b below about 2.9e-39; the premult keeps it, as on the reference host. This
///   holds in the default floating-point environment, as Natron and the reference host run: with denormals-are-zero
///   a subnormal b reads as 0, and with flush-to-zero a subnormal result is 0. Integer images follow the same rule.
/// A plug-in passes ePremultRuleReference from its first major version with the rule on (ofxsPremultRuleFromMajor).
/// A class enum for the same reason as MaskClampEnum.
enum class PremultRuleEnum
{
    ePremultRuleLegacy = 0,
    ePremultRuleReference,
};

/// The (un)premult rule of a plug-in instance whose major version is major, for a plug-in whose first major version
/// with ePremultRuleReference is firstReferenceMajor, by the rules of ofxsMaskClampFromMajor (ofxsMaskMix.h).
constexpr PremultRuleEnum
ofxsPremultRuleFromMajor(unsigned int major,
                         unsigned int firstReferenceMajor)
{
    return (major >= firstReferenceMajor) ? PremultRuleEnum::ePremultRuleReference : PremultRuleEnum::ePremultRuleLegacy;
}

/// The factor that ePremultRuleReference divides the colour by before processing, and multiplies it by afterwards,
/// for the input alpha a (normalised): b = a, or 1 - a with premultInvert; 0 where b <= 0 (the colour is black after
/// the premult, and ofxsUnPremult leaves it as stored), b where 0 < b < 1, and 1 otherwise (b >= 1, +inf, NaN: every
/// comparison with NaN is false), where the colour is neither divided nor multiplied.
inline float
ofxsPremultReferenceFactor(float a,
                           bool premultInvert)
{
    const float b = premultInvert ? 1.f - a : a;

    return (b <= 0.f) ? 0.f : ( (b < 1.f) ? b : 1.f );
}

/// The alpha of an RGBA pixel, normalised as ofxsUnPremult reads it with ePremultRuleReference (a float sample as
/// stored, bit for bit), or 0 without a pixel (black and transparent). Only for RGBA pixels: the others have no alpha.
template <class PIX, int nComponents, int maxValue>
inline float
ofxsPremultInputAlpha(const PIX *srcPix)
{
    static_assert(nComponents == 4, "ofxsPremultInputAlpha: only an RGBA pixel has an alpha");

    return srcPix ? sampleToFloat<PIX, maxValue>(srcPix[3]) : 0.f;
}

// The (Un)premult checkbox, and its Invert if premultInvert (opt-in: a plug-in that passes true reads
// kParamPremultInvert and gives it to ofxsUnPremult and ofxsPremult). Its hint is kParamPremultHintReference with
// ePremultRuleReference, kParamPremultHint otherwise.
inline
void
ofxsPremultDescribeParams(OFX::ImageEffectDescriptor &desc,
                          OFX::PageParamDescriptor *page,
                          bool premultInvert = false,
                          PremultRuleEnum premultRule = PremultRuleEnum::ePremultRuleLegacy) //!< the hint's rule
{
    {
        OFX::BooleanParamDescriptor* param = desc.defineBooleanParam(kParamPremult);
        param->setLabel(kParamPremultLabel);
        param->setHint( (premultRule == PremultRuleEnum::ePremultRuleReference) ? kParamPremultHintReference : kParamPremultHint );
#ifdef OFX_EXTENSIONS_NUKE
        param->setLayoutHint(eLayoutHintNoNewLine, 1);
#endif
        if (page) {
            page->addChild(*param);
        }
    }
    {
        // not yet implemented, for future use (whenever deep compositing is supported)
        OFX::ChoiceParamDescriptor* param = desc.defineChoiceParamByID(kParamPremultChannel, OFX::eChoiceAnimationNo);
        param->setLabel(kParamPremultChannelLabel);
        param->setHint(kParamPremultChannelHint);
        param->appendOption(kParamPremultChannelR);
        param->appendOption(kParamPremultChannelG);
        param->appendOption(kParamPremultChannelB);
        param->appendOption(kParamPremultChannelA);
        param->setDefault(3); // alpha
        param->setIsSecret(true); // not yet implemented
        if (page) {
            page->addChild(*param);
        }
    }
    if (premultInvert) {
        OFX::BooleanParamDescriptor* param = desc.defineBooleanParam(kParamPremultInvert);
        param->setLabel(kParamPremultInvertLabel);
        param->setHint(kParamPremultInvertHint);
        param->setDefault(false);
        if (page) {
            page->addChild(*param);
        }
    }
}

/// True if the alpha is left unchanged at time: (Un)premult is checked, with ePremultRuleReference, which writes the
/// input alpha (out.a = a, see PremultRuleEnum), whatever the A (process alpha) checkbox says. False with
/// ePremultRuleLegacy, or without an (Un)premult param. The render and isIdentity() then process the alpha as if A
/// were unchecked (ofxsPremultUpdateProcessAEnabled greys A out in the UI).
inline
bool
ofxsPremultAlphaLeftOut(OFX::BooleanParam* premult,
                        PremultRuleEnum premultRule,
                        double time)
{
    return premult && (premultRule == PremultRuleEnum::ePremultRuleReference) && premult->getValueAtTime(time);
}

/// Greys out the A (process alpha) checkbox processA while (Un)premult is checked, with ePremultRuleReference: that
/// rule leaves the alpha unchanged (out.a = a, see PremultRuleEnum), so A has no effect then. Does nothing with
/// ePremultRuleLegacy, whose (un)premult processes the alpha as A says, or without an A or (Un)premult param.
/// To be called from the instance's constructor, and from changedParam() on kParamPremult. It reads the current value
/// of (Un)premult (getValue()), since the enabled state of a param is not animated.
inline
void
ofxsPremultUpdateProcessAEnabled(OFX::BooleanParam* processA,
                                 OFX::BooleanParam* premult,
                                 PremultRuleEnum premultRule)
{
    if ( processA && premult && (premultRule == PremultRuleEnum::ePremultRuleReference) ) {
        processA->setEnabled( !premult->getValue() );
    }
}

inline
bool
ofxsMaskIsAlwaysConnected(OFX::ImageEffectHostDescription *desc)
{
    return (desc->hostName.compare(0, 14, "DaVinciResolve") == 0);
}

/// If the mask is applied and not inverted, set *maskRoD to the mask clip RoD
/// in pixel coordinates and return true. Outside of this rectangle, a masked
/// effect outputs its unmasked source. Return false otherwise (*maskRoD is
/// then left unchanged).
/// fieldToRender gives the field scale (ofxCoordSystem.rst, Canonical to
/// Pixel: "Y' = Y * SY * FS", FS = 0.5 for images whose kOfxImagePropField is
/// kOfxImageFieldLower or kOfxImageFieldUpper, i.e. half-height single-field
/// images). The default, eFieldNone (FS = 1), is right for progressive clips,
/// and for fielded clips with the default field extraction kOfxImageFieldDoubled
/// ("making a full height image") or kOfxImageFieldBoth. Pass args.fieldToRender
/// only if the plug-in sets kOfxImageFieldSingle extraction ("making a half
/// height image") on its clips.
/// Infinite bounds are scaled like finite ones; results outside the int range
/// are clamped to kOfxFlagInfiniteMin/Max, and NaN bounds become infinite
/// in IEEE builds (see Coords::pixelToIntClamped).
inline
bool
ofxsMaskGetRoDPixel(OFX::Clip* maskClip,
                    OFX::BooleanParam* maskApply,
                    OFX::BooleanParam* maskInvert,
                    double time,
                    const OfxPointD& renderScale,
                    OfxRectI* maskRoD,
                    OFX::FieldEnum fieldToRender = OFX::eFieldNone)
{
    bool doMasking = ( ( !maskApply || maskApply->getValueAtTime(time) ) && maskClip && maskClip->isConnected() );
    if ( !doMasking || ( maskInvert && maskInvert->getValueAtTime(time) ) ) {
        return false;
    }
    OfxPointD scale = renderScale;
    if ( (fieldToRender == OFX::eFieldLower) || (fieldToRender == OFX::eFieldUpper) ) {
        scale.y *= 0.5;
    }
    OFX::Coords::toPixelEnclosing(maskClip->getRegionOfDefinition(time), scale, maskClip->getPixelAspectRatio(), maskRoD);

    return true;
}

// The Mask checkbox (on hosts where the mask clip always looks connected), Invert Mask, and Fringe if maskFringe
// (opt-in: a plug-in that passes true reads kParamMaskFringe and gives it to ofxsMaskMixPix).
inline
void
ofxsMaskDescribeParams(OFX::ImageEffectDescriptor &desc,
                       OFX::PageParamDescriptor *page,
                       bool maskFringe = false)
{
    // If the host always sees mask clips are connected, this is a problem because
    // mask will appear as black and transparent, although it is not connected
    if ( ofxsMaskIsAlwaysConnected( OFX::getImageEffectHostDescription() ) ) {
        OFX::BooleanParamDescriptor* param = desc.defineBooleanParam(kParamMaskApply);
        param->setLabel(kParamMaskApplyLabel);
        param->setHint(kParamMaskApplyHint);
        if (page) {
            page->addChild(*param);
        }
    }
    {
        OFX::BooleanParamDescriptor* param = desc.defineBooleanParam(kParamMaskInvert);
        param->setLabel(kParamMaskInvertLabel);
        param->setHint(kParamMaskInvertHint);
        if (page) {
            page->addChild(*param);
        }
    }
    if (maskFringe) {
        OFX::BooleanParamDescriptor* param = desc.defineBooleanParam(kParamMaskFringe);
        param->setLabel(kParamMaskFringeLabel);
        param->setHint(kParamMaskFringeHint);
        param->setDefault(false);
        if (page) {
            page->addChild(*param);
        }
    }
}

/// Fringe (kParamMaskFringe) on the raw mask value m, then Invert Mask: 4 m (1 - m), or with Invert Mask its
/// complement 1 - 4 m (1 - m), unbounded outside [0, 1] (negative, and with Invert Mask above 1). The weight that
/// eMaskClampWeight clamps (ofxsMaskClampedWeight), as the reference host computes it; ofxsMaskFringe clamps m first.
inline
float
ofxsMaskFringeUnclamped(float m,
                        bool maskInvert)
{
    const float f = 4.f * m * (1.f - m);

    return maskInvert ? 1.f - f : f;
}

/// Fringe (kParamMaskFringe): the weight of the effect at a pixel whose mask value is m (before Invert Mask), to
/// apply the effect only at the edge of the mask, where 0 < m < 1. With c the mask clamped to [0, 1], it is
/// 4 c (1 - c): 1 at 0.5, 0 at 0 and 1, and 0 outside [0, 1]. With Invert Mask, it is its complement, 1 - 4 c (1 - c),
/// for every m: the effect applies fully outside and inside the mask (m <= 0 and m >= 1), less and less towards its
/// edge, and not at 0.5; the weight is continuous everywhere, at 1 too. A NaN mask is 0, as the mixing functions
/// read a NaN mask sample (ofxsMaskMixPix): 0 without Invert Mask, 1 with it. eMaskClampNone and eMaskClampMask use
/// it, since the raw polynomial (ofxsMaskFringeUnclamped) would extrapolate without bound there.
inline
float
ofxsMaskFringe(float m,
               bool maskInvert)
{
    return ofxsMaskFringeUnclamped( (std::max)( 0.f, (std::min)(m, 1.f) ), maskInvert ); // also NaN gives 0
}

/// Whether and where the mask is clamped to [0, 1] (openfx-supportext#358), where a mask is applied (without a mask,
/// the weight is Mix, clamped as MixClampEnum says). It changes the rendered output where the mask is outside [0, 1],
/// so a plug-in chooses it by its version: its released versions keep eMaskClampNone (the default everywhere), its new
/// versions pass eMaskClampWeight, or eMaskClampMask for a plug-in whose reference node clamps the mask before it
/// multiplies it. Each gives its weight through ofxsMaskClampedWeight, where v is the mask value after Invert Mask
/// (1 - m, on the raw mask value m) or Fringe (with eMaskClampWeight on the raw mask, ofxsMaskFringeUnclamped,
/// else on the mask clamped to [0, 1], ofxsMaskFringe, already in [0, 1]):
/// - eMaskClampNone: v x Mix;
/// - eMaskClampWeight: clamp(v x max(Mix, 0)), the weight clamped to [0, 1], 0 for a negative Mix;
/// - eMaskClampMask: clamp(v) x Mix, the mask clamped to [0, 1] before Mix multiplies it.
/// The last two differ only where v is outside [0, 1] and the weight is not clamped again: with Mix 0.6, a mask of
/// 1.5 gives 0.9 with eMaskClampWeight and 0.6 with eMaskClampMask, and with Fringe, Invert Mask and Mix 0.5 a mask
/// of -0.1 gives 0.72 and 0.5. With v in [0, 1] (a mask in [0, 1]), they are the
/// same, bit for bit, for every Mix in [0, 1], and also for a Mix above 1 with eMixClampWeight, which clamps the
/// weight (ofxsMaskMixWeight). With a Mix above 1 and eMixClamp, Mix is 1 and both give clamp(v). With eMixClampNone,
/// eMaskClampMask lets Mix extrapolate as it does without a mask (a mask of 1.5 with Mix 2 gives 2, a negative Mix a
/// negative weight, a NaN Mix black), where eMaskClampWeight keeps the weight in [0, 1], and 0 for a negative Mix.
/// A class enum, so that it doesn't convert to the bools before it (I.24, Enum.3): with a plain enum,
/// setMaskImg(mask, invert, eMaskClampWeight) would compile and turn Fringe on.
enum class MaskClampEnum
{
    eMaskClampNone = 0, // the raw mask value: the effect is extrapolated where the mask is outside [0, 1]
    eMaskClampWeight, // as the reference host's masks: the weight of the effect is clamped to [0, 1]
    eMaskClampMask, // the mask is clamped to [0, 1] before it is multiplied by Mix (a blend factor that scales a
                    // clamped mask, as the reference host's Dissolve does with Which)
};

/// The mask clamp of a plug-in instance whose major version is major, for a plug-in whose first major version with the
/// clamp is firstClampedMajor: eMaskClampWeight from that major version on, eMaskClampNone before it. A host loads a
/// project's effect with the plug-in of the same major version and the greatest minor version (the OFX rule "when
/// loading a setup"), so only a new major version can keep the output of the released one:
/// - a plug-in whose major version was released (in Natron 2.5.0) takes the clamp in a new major version kNewMajor,
///   and keeps the released one: in createInstance, ofxsMaskClampFromMajor(getMajorVersion(), kNewMajor);
/// - a plug-in whose major version was not released passes eMaskClampWeight, whatever its version, and bumps its minor
///   version.
constexpr MaskClampEnum
ofxsMaskClampFromMajor(unsigned int major,
                       unsigned int firstClampedMajor)
{
    return (major >= firstClampedMajor) ? MaskClampEnum::eMaskClampWeight : MaskClampEnum::eMaskClampNone;
}

/// What the mixing functions (ofxsMixPix, ofxsMaskMixPix and the functions that call them) do with a Mix outside
/// [0, 1]. The Mix param's hard range follows the same choice (ofxsMixDescribeParams), bounded on each side that the
/// render clamps: [0, 1] with eMixClamp, as in the released versions, [0, DBL_MAX] with eMixClampWeight, which uses a
/// Mix above 1 only, and unbounded with eMixClampNone; its display range is [0, 1] in all three. So a plug-in with
/// eMixClamp has a Mix outside [0, 1] only from a host that doesn't enforce the hard range, and eMixClamp (the default)
/// renders it as a Mix in [0, 1], as before, bit for bit. Where a mask is applied with eMaskClampWeight, the weight
/// (the mask times Mix, Mix first clamped as mixClamp says) is still clamped to [0, 1] (ofxsMaskClampedWeight), so
/// eMixClampNone doesn't extrapolate there. A NaN Mix is 0 with eMixClamp and eMixClampWeight (the output is the
/// source); with eMixClampNone the output is 0 (black), except where a mask is applied with eMaskClampWeight, whose
/// weight is then 0 (the source). A Mix beyond FLT_MAX becomes +-inf in the float render, where eMixClampNone gives a
/// finite but meaningless result: 0 or +-FLT_MAX, or, where a mask is applied with eMaskClampWeight, the effect where
/// the mask times Mix is positive and the source elsewhere; eMixClamp and eMixClampWeight render it as a huge finite
/// Mix. A |Mix| of about 2^24 or more loses the precision of the mix. A class enum for the same reason as
/// MaskClampEnum.
enum class MixClampEnum
{
    eMixClamp = 0, // Mix is clamped to [0, 1] (most of the reference host's nodes, its KeyMix among them)
    // a Mix below 0 is 0; above 1, Mix multiplies the mask value and the weight of the effect is clamped to [0, 1]
    // (with a mask of 0.25, a Mix of 2 gives 0.5), so that where no mask is applied Mix is clamped to [0, 1]. The
    // reference host's masked Transform clamps the weight mask x Mix to [0, 1] at every Mix: that is eMixClampWeight
    // with eMaskClampWeight. With eMaskClampNone, a mask outside [0, 1] still extrapolates the effect for a Mix up to 1
    // (the raw weight, as before), and is clamped above 1
    eMixClampWeight,
    eMixClampNone, // Mix extrapolates the effect on both sides of [0, 1], without bound (the reference host's
                   // CopyRectangle, at Mix -10 and 11 too); NaN gives black
};

/// The Mix clamp of a plug-in instance whose major version is major, for a plug-in whose first major version with
/// eMixClampWeight is firstClampedMajor: eMixClampWeight from that major version on, eMixClamp before it, by the rules
/// of ofxsMaskClampFromMajor (in describeInContext and createInstance).
constexpr MixClampEnum
ofxsMixClampFromMajor(unsigned int major,
                      unsigned int firstClampedMajor)
{
    return (major >= firstClampedMajor) ? MixClampEnum::eMixClampWeight : MixClampEnum::eMixClamp;
}

/// mix clamped as mixClamp says, where no mask is applied: [0, 1] with eMixClamp and eMixClampWeight, where NaN gives 0;
/// unchanged with eMixClampNone, NaN included.
/// In float for the render, in double for the actions that decide on the param's value (Transform3x3's isIdentity, RoD
/// and RoI): a Mix in [0, 1] is returned unchanged, so they decide as before on it.
template <class T>
inline
T
ofxsMixClamped(T mix,
               MixClampEnum mixClamp)
{
    switch (mixClamp) {
    case MixClampEnum::eMixClamp:
    case MixClampEnum::eMixClampWeight:
        return (std::max)( T(0), (std::min)( mix, T(1) ) ); // NaN gives 0
    case MixClampEnum::eMixClampNone:
        break;
    }

    return mix;
}

/// The weight of the effect with maskClamp (MaskClampEnum), at a pixel where a mask is applied and whose mask value is
/// m (0 where there is no mask pixel), for a Mix already clamped as the mix clamp says: Invert Mask (1 - m) applies to
/// the raw mask value, as the reference host computes it. With eMaskClampWeight, Fringe applies to the raw mask value
/// too, before Invert Mask (ofxsMaskFringeUnclamped: 4 m (1 - m), or 1 - 4 m (1 - m)), as measured on the reference
/// host (256 mask values in [0, 1] and masks from -1 to 3, with Mix 1 and 0.5, within 1.8e-7 for this float function,
/// 1.6e-7 for the rule in double); so with Fringe, Invert Mask and Mix 0.5, a mask of -0.1 gives 0.72, 1.001 gives
/// 0.502, and 1.5 or more gives 1. The reference host also gives 0 with Fringe and Invert Mask on runs of masks of 1 or
/// more that touch the start or the end of a row: a defect, not reproduced. With eMaskClampNone and eMaskClampMask,
/// Fringe is that of ofxsMaskFringe (with c the mask clamped to [0, 1], 4 c (1 - c), or with Invert Mask 1 - 4 c (1 -
/// c), so a mask outside [0, 1] counts as 0 or 1), since the raw polynomial would extrapolate without bound. That value
/// v is then clamped and multiplied by Mix as maskClamp says; with eMaskClampWeight a negative Mix (eMixClampNone)
/// gives 0 for every mask, with and without Fringe and Invert Mask, as measured on the reference host (Mix -0.5 and -1,
/// masks from -1 to 4), rather than the clamped product (1 for a mask of -1 with Fringe and Mix -1). So with
/// eMaskClampWeight and Mix 0.5 a mask of 2 or more applies the effect fully (without Fringe), and with eMaskClampMask
/// and Mix 0.5 it applies it at 0.5. With eMaskClampWeight, a NaN Mix or mask gives 0, with or without Fringe and
/// Invert Mask; with eMaskClampNone and eMaskClampMask, a NaN Mix gives NaN (black in ofxsMaskMixPix, as without a
/// mask). With those two and Fringe, a NaN mask is a mask of 0, as in ofxsMaskFringe (so the weight is Mix with Invert
/// Mask); without Fringe, eMaskClampMask gives 0 for a NaN mask, with or without Invert Mask, and eMaskClampNone gives
/// NaN. ofxsMaskMixPix reads a NaN mask sample as 0 before it calls this. For Mix in [0, 1] and without Fringe, or with
/// Fringe and m in [0, 1], eMaskClampWeight is the weight of eMaskClampNone clamped to [0, 1], bit for bit, so for m in
/// [0, 1] it is that weight unchanged, and so is eMaskClampMask. maskClamp has no default (the other functions default
/// to eMaskClampNone): each caller names it.
inline
float
ofxsMaskClampedWeight(float m,
                      bool maskInvert,
                      bool maskFringe,
                      float mix,
                      MaskClampEnum maskClamp)
{
    const bool rawFringe = (maskClamp == MaskClampEnum::eMaskClampWeight); // Fringe on the raw mask
    const float v = !maskFringe ? (maskInvert ? 1.f - m : m) :
                    rawFringe ? ofxsMaskFringeUnclamped(m, maskInvert) : ofxsMaskFringe(m, maskInvert);

    switch (maskClamp) {
    case MaskClampEnum::eMaskClampNone:
        return v * mix;
    case MaskClampEnum::eMaskClampMask:
        return (std::max)( 0.f, (std::min)(v, 1.f) ) * mix; // NaN gives 0
    case MaskClampEnum::eMaskClampWeight:
        break;
    }

    // a negative Mix gives 0, as measured on the reference host (also where v is negative); NaN gives 0
    return (std::max)( 0.f, (std::min)(v * (std::max)(0.f, mix), 1.f) );
}

inline
void
ofxsMixDescribeParams(OFX::ImageEffectDescriptor &desc,
                      OFX::PageParamDescriptor *page,
                      MixClampEnum mixClamp = MixClampEnum::eMixClamp) //!< what the render does with a Mix outside [0, 1]
{
    // GENERIC (MASKED)
    //
    {
        OFX::DoubleParamDescriptor* param = desc.defineDoubleParam(kParamMix);
        param->setLabel(kParamMixLabel);
        param->setHint(kParamMixHint);
        param->setDefault(1.);
        param->setIncrement(0.01);
        // the hard range follows what the render does with Mix (MixClampEnum): bounded on each side that it clamps,
        // unbounded (DBL_MAX, the OFX default, set explicitly as ofxsGenerator.cpp and openfx-misc do for Resolve) on
        // each side that it uses. Before the display range, which setting the range resets (kOfxParamPropMin)
        switch (mixClamp) {
        case MixClampEnum::eMixClamp:
            param->setRange(0., 1.);
            break;
        case MixClampEnum::eMixClampWeight:
            param->setRange(0., DBL_MAX); // a Mix below 0 is 0, above 1 it multiplies the mask
            break;
        case MixClampEnum::eMixClampNone:
            param->setRange(-DBL_MAX, DBL_MAX);
            break;
        }
        param->setDisplayRange(0., 1.);
        if (page) {
            page->addChild(*param);
        }
    }
}

inline
void
ofxsMaskMixDescribeParams(OFX::ImageEffectDescriptor &desc,
                          OFX::PageParamDescriptor *page,
                          bool maskFringe = false, //!< opt-in Fringe (ofxsMaskDescribeParams)
                          MixClampEnum mixClamp = MixClampEnum::eMixClamp) //!< Mix's hard range (ofxsMixDescribeParams)
{
    // GENERIC (MASKED)
    //
    ofxsMaskDescribeParams(desc, page, maskFringe);
    ofxsMixDescribeParams(desc, page, mixClamp);
}


template <class T>
inline
T
ofxsClamp(T v,
          int min,
          int max)
{
    if ( v < T(min) ) {
        return T(min);
    }
    if ( v > T(max) ) {
        return T(max);
    }

    return v;
}

// v is not normalized, it is within [0,maxValue] (but is allowed to be outside of this range)
template <typename PIX, int maxValue>
inline
PIX
ofxsClampIfInt(float v,
               int min,
               int max)
{
    if (maxValue == 1) {
        return (PIX)(v);
    }

    return (PIX)(ofxsClamp(v, min, max) + 0.5);
}

// normalize in [0,1]
template <class PIX, int nComponents, int maxValue>
void
ofxsToRGBA(const PIX *srcPix,
           float unpPix[4])
{
    if (!srcPix) {
        // no src pixel here, be black and transparent
        for (int c = 0; c < 4; ++c) {
            unpPix[c] = 0.f;
        }

        return;
    }

    if (nComponents == 1) {
        unpPix[0] = 0.f;
        unpPix[1] = 0.f;
        unpPix[2] = 0.f;
        unpPix[3] = srcPix[0] / (float)maxValue;

        return;
    }

    if (nComponents == 2) {
        unpPix[0] = srcPix[0] / (float)maxValue;
        unpPix[1] = srcPix[1] / (float)maxValue;
        unpPix[2] = 0.f;
        unpPix[3] = 1.0f;

        return;
    }

    unpPix[0] = srcPix[0] / (float)maxValue;
    unpPix[1] = srcPix[1] / (float)maxValue;
    unpPix[2] = srcPix[2] / (float)maxValue;
    unpPix[3] = (nComponents == 4) ? (srcPix[3] / (float)maxValue) : 1.0f;
}

// normalize in [0,1] and unpremultiply srcPix
// if premult is false, just normalize
// unpremult by alpha <= 0 gives identity, by alpha = +inf as by FLT_MAX
// the quotient is not clamped: an overflow, or an infinite colour, gives +-inf
// premult(unpremult(p)) or unpremult(premult(p)) is thus not identity for alpha <= 0
// premultInvert (the (un)premult Invert, kParamPremultInvert): divide by d = 1 - alpha instead, only where
// FLT_EPSILON < d < 1, as openfx-misc's reference cases (openfx-misc#271): d >= 1 (alpha <= 0) and d <= 0 (alpha >= 1)
// give identity
// premultRule (PremultRuleEnum): the above is ePremultRuleLegacy; with ePremultRuleReference, an RGBA colour is
// divided by ofxsPremultReferenceFactor(a, premultInvert) (where it is not 0), and the alpha is the stored one
template <class PIX, int nComponents, int maxValue>
void
ofxsUnPremult(const PIX *srcPix,
              float unpPix[4],
              bool premult,
              int /*premultChannel*/,
              bool premultInvert = false,
              PremultRuleEnum premultRule = PremultRuleEnum::ePremultRuleLegacy)
{
    if (!srcPix) {
        // no src pixel here, be black and transparent
        for (int c = 0; c < 4; ++c) {
            unpPix[c] = 0.f;
        }

        return;
    }

    if (nComponents == 1) {
        unpPix[0] = 0.f;
        unpPix[1] = 0.f;
        unpPix[2] = 0.f;
        unpPix[3] = srcPix[0] / (float)maxValue;

        return;
    }

    if (nComponents == 2) {
        unpPix[0] = srcPix[0] / (float)maxValue;
        unpPix[1] = srcPix[1] / (float)maxValue;
        unpPix[2] = 0.f;
        unpPix[3] = 1.0f;

        return;
    }

    if ( premult && (nComponents == 4) && (premultRule == PremultRuleEnum::ePremultRuleReference) ) {
        // a float sample as stored (sampleToFloat), so that the alpha and a colour that is not divided keep their bits
        const float a = sampleToFloat<PIX, maxValue>(srcPix[3]);
        const float b = ofxsPremultReferenceFactor(a, premultInvert);
        for (int c = 0; c < 3; ++c) {
            const float v = sampleToFloat<PIX, maxValue>(srcPix[c]);
            // b is 0 (not divided: the premult makes the colour black), 1 (the colour as stored) or in (0, 1): the
            // plain float division, whose overflow gives +-inf, as below; it makes no NaN (b is finite and not 0)
            unpPix[c] = ( (b > 0.f) && (b < 1.f) ) ? v / b : v;
        }
        unpPix[3] = a;

        return;
    }

    if ( premult && premultInvert && (nComponents == 4) ) {
        // the colour divided by 1 - alpha
        const float a = srcPix[3] / (float)maxValue;
        const float d = 1.f - a;
        for (int c = 0; c < 3; ++c) {
            const float v = srcPix[c] / (float)maxValue;
            // as below: the plain float division, an overflow or an infinite colour gives +-inf
            unpPix[c] = ( (FLT_EPSILON < d) && (d < 1.f) ) ? v / d : v;
        }
        unpPix[3] = a;

        return;
    }

    // unpremult by alpha <= 0 gives identity
    if ( !premult || (nComponents == 3) || (srcPix[3] <= 0) ) {
        unpPix[0] = srcPix[0] / (float)maxValue;
        unpPix[1] = srcPix[1] / (float)maxValue;
        unpPix[2] = srcPix[2] / (float)maxValue;
        unpPix[3] = (nComponents == 4) ? (srcPix[3] / (float)maxValue) : 1.0f;

        return;
    }

    assert(nComponents == 4);
    PIX alpha = srcPix[3];
    if ( alpha > (PIX)(FLT_EPSILON * maxValue) ) {
        // c / alpha, the plain float division: a quotient beyond the float range (a huge colour with a
        // tiny alpha) gives +-inf, and an infinite colour stays +-inf. An infinite value is a valid
        // result, not an error: an operation that would turn it into a NaN (inf * 0, inf - inf) guards
        // its own computation, as ofxsPremult and the merge operators do, so it is not clamped here.
        // An infinite alpha divides as FLT_MAX, as ofxsPremult multiplies by it, so that the round trip
        // gives back the colour (c / inf gives 0, which ofxsPremult would multiply by inf: 0 * inf = NaN).
        const float a = (std::min)( (float)alpha, FLT_MAX );
        unpPix[0] = srcPix[0] / a;
        unpPix[1] = srcPix[1] / a;
        unpPix[2] = srcPix[2] / a;
    } else {
        unpPix[0] = srcPix[0] / (float)maxValue;
        unpPix[1] = srcPix[1] / (float)maxValue;
        unpPix[2] = srcPix[2] / (float)maxValue;
    }
    unpPix[3] = srcPix[3] / (float)maxValue;
} // ofxsUnPremult

// unpPix is in [0, 1]
// premultiply and denormalize in [0, maxValue]
// if premult is false, just denormalize
// premult by alpha <= 0 gives 0, by alpha = +inf as by FLT_MAX
// premult(unpremult(p)) or unpremult(premult(p)) is thus not identity for alpha <= 0
// premultInvert (the (un)premult Invert, kParamPremultInvert): multiply by d = 1 - alpha instead, as openfx-misc's
// reference cases (openfx-misc#271): d <= 0 (alpha >= 1) or a NaN alpha gives 0, d >= 1 (alpha <= 0) leaves the
// colour unchanged (as ofxsUnPremult, which then does not divide), and alpha is unchanged
template <class PIX, int nComponents, int maxValue>
void
ofxsPremult(const float unpPix[4],
            float *tmpPix,
            bool premult,
            int /*premultChannel*/,
            bool premultInvert = false)
{
    if (nComponents == 1) {
        tmpPix[0] = unpPix[3] * maxValue;

        return;
    }

    if ( !premult ) {
        tmpPix[0] = unpPix[0] * maxValue;
        if (nComponents >= 2) {
            tmpPix[1] = unpPix[1] * maxValue;
        }
        if (nComponents >= 3) {
            tmpPix[2] = unpPix[2] * maxValue;
        }
        if (nComponents >= 4) {
            tmpPix[3] = unpPix[3] * maxValue;
        }

        return;
    }

    if (premultInvert && nComponents == 4) {
        const float d = 1.f - unpPix[3];
        for (int c = 0; c < 3; ++c) {
            // a signed zero for d <= 0 and for a NaN alpha (not d > 0), as below
            tmpPix[c] = (d > 0.f) ? ( (d >= 1.f) ? unpPix[c] * maxValue : unpPix[c] * d * maxValue ) : std::copysign(0.f, unpPix[c]);
        }
        tmpPix[3] = unpPix[3] * maxValue;

        return;
    }

    // premult by alpha <= 0 gives 0, and by an infinite alpha as by the largest finite one, FLT_MAX, as ofxsUnPremult
    // divides (0 * inf gave NaN)
    float alpha = (std::min)( (std::max)(0.f, unpPix[3]), FLT_MAX );

    if (alpha == 0.f) {
        // a signed zero, as c * 0 gives for a finite c: an infinite colour (HDR values that
        // overflowed upstream) gave inf * 0 = NaN
        tmpPix[0] = std::copysign(0.f, unpPix[0]);
        if (nComponents >= 2) {
            tmpPix[1] = std::copysign(0.f, unpPix[1]);
        }
        if (nComponents >= 3) {
            tmpPix[2] = std::copysign(0.f, unpPix[2]);
        }
    } else {
        tmpPix[0] = unpPix[0] * alpha * maxValue;
        if (nComponents >= 2) {
            tmpPix[1] = unpPix[1] * alpha * maxValue;
        }
        if (nComponents >= 3) {
            tmpPix[2] = unpPix[2] * alpha * maxValue;
        }
    }
    if (nComponents >= 4) {
        tmpPix[3] = alpha * maxValue;
    }
}

// ofxsPremult with the (un)premult rule premultRule (PremultRuleEnum): with ePremultRuleLegacy, the function above
// (inputAlpha is not used). With ePremultRuleReference, inputAlpha points to the alpha of the input pixel, the one
// that was unpremultiplied (the srcPix of ofxsUnPremult, normalised: ofxsPremultInputAlpha), not to the processed
// alpha unpPix[3]; it is null where the input has no alpha (an RGB, XY or Alpha input). The colour (its first
// min(nComponents, 3) samples) is multiplied by ofxsPremultReferenceFactor(*inputAlpha, premultInvert), the factor
// that ofxsUnPremult divided it by: black where it is 0 (+0, also for an infinite colour), unchanged where it
// is 1; an RGBA output gets *inputAlpha as its alpha, bit for bit for a float image. So an RGBA input copied to an
// RGB output (the copiers) is premultiplied by its alpha, as ePremultRuleLegacy does. Without an input alpha, and for
// an Alpha output (which writes unpPix[3], as ePremultRuleLegacy does), the pixel is that of ePremultRuleLegacy
// without premult.
template <class PIX, int nComponents, int maxValue>
void
ofxsPremult(const float unpPix[4],
            float *tmpPix,
            bool premult,
            int premultChannel,
            bool premultInvert,
            PremultRuleEnum premultRule,
            const float *inputAlpha)
{
    if (premultRule == PremultRuleEnum::ePremultRuleLegacy) {
        ofxsPremult<PIX, nComponents, maxValue>(unpPix, tmpPix, premult, premultChannel, premultInvert);

        return;
    }
    if ( !premult || !inputAlpha || (nComponents == 1) ) {
        ofxsPremult<PIX, nComponents, maxValue>(unpPix, tmpPix, false, premultChannel, false);

        return;
    }
    const float b = ofxsPremultReferenceFactor(*inputAlpha, premultInvert);
    for (int c = 0; c < (std::min)(nComponents, 3); ++c) {
        // b is in [0, 1]: the product doesn't overflow, and only an infinite colour times 0 would be a NaN, so b = 0
        // writes +0, the reference host's black
        tmpPix[c] = (b > 0.f) ? ( (b < 1.f) ? unpPix[c] * b * maxValue : unpPix[c] * maxValue ) : 0.f;
    }
    if (nComponents == 4) {
        tmpPix[3] = (maxValue == 1) ? *inputAlpha : *inputAlpha * maxValue;
    }
}

// ofxsPremult with the (un)premult rule premultRule, where the input pixel srcPix has the components of the output:
// with ePremultRuleReference, srcPix is the pixel that was unpremultiplied (the srcPix of ofxsUnPremult), whose alpha
// is multiplied by and written (0 without a pixel); an input without alpha is not premultiplied
template <class PIX, int nComponents, int maxValue>
void
ofxsPremultByInput(const float unpPix[4],
                   float *tmpPix,
                   bool premult,
                   int premultChannel,
                   bool premultInvert,
                   PremultRuleEnum premultRule,
                   const PIX *srcPix)
{
    if (premultRule == PremultRuleEnum::ePremultRuleLegacy) {
        // the former path: srcPix is not read
        ofxsPremult<PIX, nComponents, maxValue>(unpPix, tmpPix, premult, premultChannel, premultInvert);

        return;
    }
    if constexpr (nComponents == 4) {
        const float inputAlpha = ofxsPremultInputAlpha<PIX, nComponents, maxValue>(srcPix);
        ofxsPremult<PIX, nComponents, maxValue>(unpPix, tmpPix, premult, premultChannel, premultInvert, premultRule, &inputAlpha);
    } else {
        (void)srcPix;
        ofxsPremult<PIX, nComponents, maxValue>(unpPix, tmpPix, premult, premultChannel, premultInvert, premultRule,
                                                static_cast<const float*>(nullptr));
    }
}

// With ePremultRuleReference, (un)premult on and an RGBA pixel, the alpha of srcPix (the pixel that was
// unpremultiplied; 0 without a pixel) written as stored to dstPix, after the pixel, mask and mix functions: the output
// alpha is then the input alpha at every Mix and mask weight (the mix of a with itself may round it by an ulp, and
// makes a NaN 0). Nothing otherwise.
template <class PIX, int nComponents>
inline void
ofxsPremultKeepInputAlpha(bool premult,
                          PremultRuleEnum premultRule,
                          const PIX *srcPix,
                          PIX *dstPix)
{
    if constexpr (nComponents == 4) {
        if ( premult && (premultRule == PremultRuleEnum::ePremultRuleReference) ) {
            dstPix[3] = srcPix ? srcPix[3] : PIX();
        }
    } else {
        (void)premult;
        (void)premultRule;
        (void)srcPix;
        (void)dstPix;
    }
}

// tmpPix is not normalized, it is within [0,maxValue] (but is allowed to be outside of this range)
template <class PIX, int nComponents, int maxValue>
void
ofxsPix(const float *tmpPix, //!< interpolated pixel
        PIX *dstPix) //!< destination pixel
{
    // no mask, no mix
    for (int c = 0; c < nComponents; ++c) {
        dstPix[c] = ofxsClampIfInt<PIX, maxValue>(tmpPix[c], 0, maxValue);
    }
} // ofxsPix

// unpPix is normalized between [0,1]
template <class PIX, int nComponents, int maxValue>
void
ofxsPremultPix(const float unpPix[4], //!< interpolated unpremultiplied pixel
               bool premult,
               int premultChannel,
               PIX *dstPix, //!< destination pixel
               bool premultInvert = false) //!< (un)premult by 1 - alpha (ofxsPremult)
{
    float tmpPix[nComponents];

    // unpPix is in [0..1]
    ofxsPremult<PIX, nComponents, maxValue>(unpPix, tmpPix, premult, premultChannel, premultInvert);
    // tmpPix is in [0..maxValue]
    ofxsPix<PIX, nComponents, maxValue>(tmpPix, dstPix);
}

// ofxsPremultPix with the (un)premult rule premultRule (PremultRuleEnum): with ePremultRuleReference, the input alpha
// is the alpha of srcPix, which must be the pixel that was unpremultiplied (the srcPix of ofxsUnPremult): it is
// multiplied by and written (ofxsPremultByInput: 0 without a pixel). Its flags come before the pixels, unlike the overload
// above whose premultInvert follows dstPix: the two overloads can't be mixed up, and the enum class keeps a bool from
// taking the rule's place (I.24)
template <class PIX, int nComponents, int maxValue>
void
ofxsPremultPix(const float unpPix[4], //!< interpolated unpremultiplied pixel
               bool premult,
               int premultChannel,
               bool premultInvert, //!< (un)premult by 1 - alpha (ofxsPremult)
               PremultRuleEnum premultRule,
               const PIX *srcPix, //!< the input pixel
               PIX *dstPix) //!< destination pixel
{
    float tmpPix[nComponents];

    ofxsPremultByInput<PIX, nComponents, maxValue>(unpPix, tmpPix, premult, premultChannel, premultInvert, premultRule, srcPix);
    ofxsPix<PIX, nComponents, maxValue>(tmpPix, dstPix);
    ofxsPremultKeepInputAlpha<PIX, nComponents>(premult, premultRule, srcPix, dstPix);
}


// tmp * alpha + (1 - alpha) * src, the mix of ofxsMixPix and ofxsMaskMixPix. The original float
// expression gives the result, an infinite one included: an infinite input, or an overflow, gives
// +-inf. The mix guards only the NaNs that its own computation would make:
// - a product rounds to infinity in float (an exact product, tested in double, of at least 2^128 -
//   2^103) but is finite: the result is computed in double, then rounded to float (+-inf beyond
//   its range; the other product may bring it back in range, e.g. Mix 2 of 3e38 over 3e38 gives
//   3e38). The float expression gave +-inf or a NaN there, or, with a product fused into an FMA by
//   the compiler, the same value up to rounding;
// - the two products are opposite infinities, with finite weights alpha and 1 - alpha (tmp and src
//   infinite): each infinity is taken as the same huge value M, so that the mix is M (|w1| - |w2|)
//   with the sign of the larger weight: the infinity whose weight is larger in magnitude, and 0 for
//   equal weights (Mix 0.5), where the two cancel; this is also the limit of the mix of two huge
//   opposite values of the same magnitude. An infinite weight (an overflowing mask times Mix, with
//   eMixClampNone) gives 0 there, as before;
// - one exact product is infinite (an infinite factor times a non-zero one) and the other is not
//   NaN: the result is that infinity. The float expression gave it too, except where the other
//   product overflows in float to the opposite infinity, where it gave a NaN, so 0, without
//   contraction and the infinity with a fused multiply-add: the result depended on the compiler;
// - a NaN, which comes from a NaN input (or from an infinite weight times a colour of 0), gives 0,
//   as before: a NaN is never a valid result, and an integer destination can't represent it.
// So every finite result is unchanged.
inline float
ofxsMixValue(float tmp,
             float src,
             float alpha)
{
    const float beta = 1.f - alpha;
    const double p1 = (double)tmp * (double)alpha; // exact
    const double p2 = (double)src * (double)beta; // exact
    if ( std::isinf(p1) && std::isinf(p2) && ( (p1 > 0.) != (p2 > 0.) ) ) {
        const float w1 = std::fabs(alpha);
        const float w2 = std::fabs(beta);

        return (w1 > w2) ? (float)p1 : ( (w2 > w1) ? (float)p2 : 0.f );
    }
    if ( ( std::isinf(p1) || std::isinf(p2) ) && !std::isnan(p1) && !std::isnan(p2) ) {
        return (float)(p1 + p2); // one infinite exact product, or two of the same sign
    }
    if ( ( (std::fabs(p1) >= kOfxsFloatOverflow) || (std::fabs(p2) >= kOfxsFloatOverflow) ) &&
         !std::isinf(p1) && !std::isinf(p2) ) {
        const double v = p1 + p2;

        return std::isnan(v) ? 0.f : roundFromDouble<float>(v);
    }
    const float v = tmp * alpha + beta * src;

    return std::isnan(v) ? 0.f : v;
}

// tmp * alpha without a source pixel (ofxsMixPix, ofxsMaskMixPix): an infinite tmp or an overflow
// gives +-inf; a NaN (a NaN input, or an infinite weight times 0) gives 0, as in ofxsMixValue.
inline float
ofxsMixNoSourceValue(float tmp,
                     float alpha)
{
    const float v = tmp * alpha;

    return std::isnan(v) ? 0.f : v;
}

namespace detail {
// The mix of ofxsMixPix and ofxsMaskMixPix with the weight alpha of the effect: the processed pixel tmpPix where it is
// 1, the source srcPix (black without one) where it is 0, and ofxsMixValue (ofxsMixNoSourceValue without a source) in
// between. tmpPix is not normalized, it is within [0,maxValue] (but is allowed to be outside of this range) (a helper
// of those two, not for the consumers)
template <class PIX, int nComponents, int maxValue>
void
ofxsMixPixByWeight(const float *tmpPix, //!< interpolated pixel
                   const PIX *srcPix, //!< the background image (the output is srcPix where alpha is 0)
                   float alpha, //!< the weight of the effect
                   PIX *dstPix) //!< destination pixel
{
    if (alpha == 1.) {
        ofxsPix<PIX, nComponents, maxValue>(tmpPix, dstPix);
    } else if (alpha == 0.) {
        if (srcPix) {
            for (int c = 0; c < nComponents; ++c) {
                dstPix[c] = ofxsClampIfInt<PIX, maxValue>(srcPix[c], 0, maxValue);
            }
        } else {
            for (int c = 0; c < nComponents; ++c) {
                dstPix[c] = 0;
            }
        }
    } else if (srcPix) {
        for (int c = 0; c < nComponents; ++c) {
            dstPix[c] = ofxsClampIfInt<PIX, maxValue>(ofxsMixValue(tmpPix[c], srcPix[c], alpha), 0, maxValue);
        }
    } else {
        for (int c = 0; c < nComponents; ++c) {
            dstPix[c] = ofxsClampIfInt<PIX, maxValue>(ofxsMixNoSourceValue(tmpPix[c], alpha), 0, maxValue);
        }
    }
} // ofxsMixPixByWeight
} // namespace detail

// tmpPix is not normalized, it is within [0,maxValue] (but is allowed to be outside of this range)
template <class PIX, int nComponents, int maxValue>
void
ofxsMixPix(const float *tmpPix, //!< interpolated pixel
           const PIX *srcPix, //!< the background image (the output is srcImg where maskImg=0, else it is tmpPix)
           float mix, //!< mix factor between the output and bkImg
           PIX *dstPix, //!< destination pixel
           MixClampEnum mixClamp = MixClampEnum::eMixClamp) //!< what a Mix outside [0, 1] does
{
    detail::ofxsMixPixByWeight<PIX, nComponents, maxValue>(tmpPix, srcPix, ofxsMixClamped(mix, mixClamp), dstPix);
} // ofxsMixPix

/// The weight of the effect that ofxsMaskMixPix (with masked true; for masked false, pass domask false) gives the
/// processed pixel at (x, y), bit for bit: the
/// source gets 1 - weight, and the output is the source where it is 0 and the processed pixel where it is 1. For a
/// plug-in that needs the weight without that mix (one that blends something else with the source, or applies the
/// weight inside its own algorithm). Without a mask (domask false), it is Mix clamped as mixClamp says, to [0, 1] with
/// eMixClampWeight too. With a mask, the mask sample (0 where there is no mask pixel, NaN read as 0 and +-inf as
/// +-FLT_MAX) gets Invert Mask and Fringe (as ofxsMaskClampedWeight says), then Mix, first clamped as mixClamp says
/// (but with eMixClampWeight a Mix above 1 is kept), multiplies it: with eMaskClampWeight the weight is then clamped
/// to [0, 1] (0 for a negative Mix), with eMaskClampMask the mask is clamped to [0, 1] before
/// (ofxsMaskClampedWeight); with eMaskClampNone it is
/// unclamped; with eMixClampWeight and a Mix above 1, the weight is clamped to [0, 1] after each of them. So a mask of
/// 0.25 with Mix 2 and eMaskClampWeight gives 0.25 with eMixClamp (Mix 1), and 0.5 with eMixClampWeight or
/// eMixClampNone. With eMaskClampNone, and with eMaskClampMask and eMixClampNone, the weight may be outside [0, 1],
/// and with eMixClampNone also infinite (where the mask times Mix overflows) or NaN (a NaN Mix, or an infinite one
/// times a mask of 0), where ofxsMaskMixPix outputs 0 (black), not the source.
template <class PIX, int maxValue>
ALWAYS_INLINE
float
ofxsMaskMixWeight(int x, //!< coordinates of the pixel (PIXEL coordinates)
                  int y,
                  bool domask, //!< apply the mask?
                  const OFX::Image *maskImg, //!< the mask image (ignored if domask=false), with PIX samples
                  float mix, //!< mix factor between the output and the source
                  bool maskInvert, //!< invert mask behavior
                  bool maskFringe = false, //!< apply the effect only at the edge of the mask (ofxsMaskFringe)
                  MaskClampEnum maskClamp = MaskClampEnum::eMaskClampNone, //!< the mask clamp (MaskClampEnum)
                  MixClampEnum mixClamp = MixClampEnum::eMixClamp) //!< what a Mix outside [0, 1] does
{
    // For a multi-planar effect, the mask image may have any components
    assert(!domask || !maskImg || maskImg->getPixelComponentCount() > 0);
    // eMixClampWeight: a Mix above 1 multiplies the mask value, and the weight is clamped to [0, 1]
    const bool clampWeight = (mixClamp == MixClampEnum::eMixClampWeight) && (mix > 1.f);
    mix = clampWeight ? mix : ofxsMixClamped(mix, mixClamp);
    float alpha = mix;

    if (domask) {
        // Invert Mask, Fringe, Mix and the mask clamp apply to the raw mask value (0 where there is no mask pixel).
        // A NaN or infinite mask sample gave inf * 0 or inf - inf = NaN: make it finite (NaN gives 0, +-inf gives
        // +-FLT_MAX); every finite mask, also outside [0, 1], is unchanged
        const PIX *maskPix = maskImg ? (const PIX *)maskImg->getPixelAddress(x, y) : 0;
        alpha = ofxsMaskClampedWeight(maskPix ? clampToFloatRange(*maskPix / float(maxValue)) : 0.f, maskInvert, maskFringe, mix,
                                      maskClamp);
    }
    if (clampWeight) {
        alpha = (std::max)( 0.f, (std::min)(alpha, 1.f) ); // NaN (an infinite Mix where the mask is 0) gives 0
    }

    return alpha;
} // ofxsMaskMixWeight

// tmpPix is not normalized, it is within [0,maxValue] (but is allowed to be outside of this range)
template <class PIX, int nComponents, int maxValue, bool masked>
void
ofxsMaskMixPix(const float *tmpPix, //!< interpolated pixel
               int x, //!< coordinates for the pixel to be computed (PIXEL coordinates)
               int y,
               const PIX *srcPix, //!< the background image (the output is srcImg where maskImg=0, else it is tmpPix)
               bool domask, //!< apply the mask?
               const OFX::Image *maskImg, //!< the mask image (ignored if masked=false or domask=false), which must be Alpha
               float mix, //!< mix factor between the output and bkImg
               bool maskInvert, //!< invert mask behavior
               PIX *dstPix, //!< destination pixel
               bool maskFringe = false, //!< apply the effect only at the edge of the mask (ofxsMaskFringe)
               MaskClampEnum maskClamp = MaskClampEnum::eMaskClampNone, //!< the mask clamp (MaskClampEnum)
               MixClampEnum mixClamp = MixClampEnum::eMixClamp) //!< what a Mix outside [0, 1] does
{
    // are we doing masking (ofxsMaskMixWeight checks the mask image)
    if (!masked) {
        ofxsMixPix<PIX, nComponents, maxValue>(tmpPix, srcPix, mix, dstPix, mixClamp);
    } else {
        const float alpha = ofxsMaskMixWeight<PIX, maxValue>(x, y, domask, maskImg, mix, maskInvert, maskFringe, maskClamp, mixClamp);
        detail::ofxsMixPixByWeight<PIX, nComponents, maxValue>(tmpPix, srcPix, alpha, dstPix);
    }
} // ofxsMaskMixPix

// unpPix is normalized between [0,1]
// premultInvert comes right after premultChannel and maskFringe after dstPix, without defaults, so that the two
// flags can't be swapped by mistake (I.24); the overload below, without either, is the former one
// premultRule (PremultRuleEnum): with ePremultRuleReference, the input alpha is the alpha of srcPix, which must then be
// the pixel that was unpremultiplied (the srcPix of ofxsUnPremult), as well as the background: it is multiplied by
// and written (ofxsPremultByInput: 0 without a pixel). The same holds for the overload below and ofxsPremultMixPix
template <class PIX, int nComponents, int maxValue, bool masked>
void
ofxsPremultMaskMixPix(const float unpPix[4], //!< interpolated unpremultiplied pixel
                      bool premult,
                      int premultChannel,
                      bool premultInvert, //!< (un)premult by 1 - alpha (ofxsPremult)
                      int x, //!< coordinates for the pixel to be computed (PIXEL coordinates)
                      int y,
                      const PIX *srcPix, //!< the background image (the output is srcImg where maskImg=0, else it is tmpPix)
                      bool domask, //!< apply the mask?
                      const OFX::Image *maskImg, //!< the mask image (ignored if masked=false or domask=false)
                      float mix, //!< mix factor between the output and bkImg
                      bool maskInvert, //!< invert mask behavior
                      PIX *dstPix, //!< destination pixel
                      bool maskFringe, //!< apply the effect only at the edge of the mask (ofxsMaskFringe)
                      MaskClampEnum maskClamp = MaskClampEnum::eMaskClampNone, //!< the mask clamp (MaskClampEnum)
                      MixClampEnum mixClamp = MixClampEnum::eMixClamp, //!< what a Mix outside [0, 1] does
                      PremultRuleEnum premultRule = PremultRuleEnum::ePremultRuleLegacy) //!< the (un)premult rule
{
    assert(!domask || !maskImg || maskImg->getPixelComponents() == ePixelComponentAlpha);
    float tmpPix[nComponents];

    // unpPix is in [0..1]
    ofxsPremultByInput<PIX, nComponents, maxValue>(unpPix, tmpPix, premult, premultChannel, premultInvert, premultRule, srcPix);
    // tmpPix is in [0..maxValue]
    ofxsMaskMixPix<PIX, nComponents, maxValue, masked>(tmpPix, x, y, srcPix, domask, maskImg, mix, maskInvert, dstPix, maskFringe, maskClamp,
                                                       mixClamp);
    ofxsPremultKeepInputAlpha<PIX, nComponents>(premult, premultRule, srcPix, dstPix);
}

// unpPix is normalized between [0,1]: (un)premult by alpha, without Fringe
template <class PIX, int nComponents, int maxValue, bool masked>
void
ofxsPremultMaskMixPix(const float unpPix[4], //!< interpolated unpremultiplied pixel
                      bool premult,
                      int premultChannel,
                      int x, //!< coordinates for the pixel to be computed (PIXEL coordinates)
                      int y,
                      const PIX *srcPix, //!< the background image (the output is srcImg where maskImg=0, else it is tmpPix)
                      bool domask, //!< apply the mask?
                      const OFX::Image *maskImg, //!< the mask image (ignored if masked=false or domask=false)
                      float mix, //!< mix factor between the output and bkImg
                      bool maskInvert, //!< invert mask behavior
                      PIX *dstPix, //!< destination pixel
                      PremultRuleEnum premultRule = PremultRuleEnum::ePremultRuleLegacy) //!< the (un)premult rule; with
                                                                                         //!< ePremultRuleReference,
                                                                                         //!< srcPix is the pixel that
                                                                                         //!< was unpremultiplied
{
    ofxsPremultMaskMixPix<PIX, nComponents, maxValue, masked>(unpPix, premult, premultChannel, false, x, y, srcPix, domask, maskImg, mix,
                                                              maskInvert, dstPix, false, MaskClampEnum::eMaskClampNone,
                                                              MixClampEnum::eMixClamp, premultRule);
}

// unpPix is normalized between [0,1]
template <class PIX, int nComponents, int maxValue>
void
ofxsPremultMixPix(const float unpPix[4], //!< interpolated unpremultiplied pixel
                  bool premult,
                  int premultChannel,
                  const PIX *srcPix, //!< the background image (the output is srcImg where maskImg=0, else it is tmpPix)
                  float mix, //!< mix factor between the output and bkImg
                  PIX *dstPix, //!< destination pixel
                  bool premultInvert = false, //!< (un)premult by 1 - alpha (ofxsPremult)
                  MixClampEnum mixClamp = MixClampEnum::eMixClamp, //!< what a Mix outside [0, 1] does
                  PremultRuleEnum premultRule = PremultRuleEnum::ePremultRuleLegacy) //!< the (un)premult rule; with
                                                                                      //!< ePremultRuleReference, srcPix
                                                                                      //!< is the pixel that was
                                                                                      //!< unpremultiplied
{
    float tmpPix[nComponents];

    // unpPix is in [0..1]
    ofxsPremultByInput<PIX, nComponents, maxValue>(unpPix, tmpPix, premult, premultChannel, premultInvert, premultRule, srcPix);
    // tmpPix is in [0..maxValue]
    ofxsMixPix<PIX, nComponents, maxValue>(tmpPix, srcPix, mix, dstPix, mixClamp);
    ofxsPremultKeepInputAlpha<PIX, nComponents>(premult, premultRule, srcPix, dstPix);
}

// tmpPix is not normalized, it is within [0,maxValue] (but is allowed to be outside of this range)
template <class PIX, int nComponents, int maxValue, bool masked>
void
ofxsMaskMix(const float *tmpPix, //!< interpolated pixel
            int x, //!< coordinates for the pixel to be computed (PIXEL coordinates)
            int y,
            const OFX::Image *srcImg, //!< the background image (the output is srcImg where maskImg=0, else it is tmpPix)
            bool domask, //!< apply the mask?
            const OFX::Image *maskImg, //!< the mask image (ignored if masked=false or domask=false)
            float mix, //!< mix factor between the output and bkImg
            bool maskInvert, //!< invert mask behavior
            PIX *dstPix, //!< destination pixel
            bool maskFringe = false, //!< apply the effect only at the edge of the mask (ofxsMaskFringe)
            MaskClampEnum maskClamp = MaskClampEnum::eMaskClampNone, //!< the mask clamp (MaskClampEnum)
            MixClampEnum mixClamp = MixClampEnum::eMixClamp) //!< what a Mix outside [0, 1] does
{
    assert(!domask || !maskImg || maskImg->getPixelComponents() == ePixelComponentAlpha);
    const PIX *srcPix = NULL;

    // are we doing masking/mixing? in this case, retrieve srcPix
    if (masked && srcImg) {
        if ( (domask /*&& maskImg*/) || (mix != 1.) ) {
            srcPix = (const PIX *)srcImg->getPixelAddress(x, y);
        }
    }

    return ofxsMaskMixPix<PIX, nComponents, maxValue, masked>(tmpPix, x, y, srcPix, domask, maskImg, mix, maskInvert, dstPix, maskFringe, maskClamp,
                                                              mixClamp);
}
} // OFX

#endif // ifndef Misc_ofxsMaskMix_h
