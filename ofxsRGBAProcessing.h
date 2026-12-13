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
 * Helpers shared by the openfx-misc color plugins that process selected
 * R/G/B/A channels with a mask/mix (Add, Multiply, Gamma, Clamp, Grade, ...).
 */

#ifndef openfx_supportext_ofxsRGBAProcessing_h
#define openfx_supportext_ofxsRGBAProcessing_h

#include <string>

#include "ofxsImageEffect.h"
#include "ofxsCoords.h"
#include "ofxsMaskMix.h"
#ifdef OFX_EXTENSIONS_NATRON
#include "ofxNatron.h"
#endif

// The R, G, B and A checkboxes of the channel selector (ofxsProcessDescribeParams): Natron shows the
// kNatronOfxParamProcess* params in its own channel selector.
#ifdef OFX_EXTENSIONS_NATRON
#define kOfxsParamProcessR kNatronOfxParamProcessR
#define kOfxsParamProcessRLabel kNatronOfxParamProcessRLabel
#define kOfxsParamProcessRHint kNatronOfxParamProcessRHint
#define kOfxsParamProcessG kNatronOfxParamProcessG
#define kOfxsParamProcessGLabel kNatronOfxParamProcessGLabel
#define kOfxsParamProcessGHint kNatronOfxParamProcessGHint
#define kOfxsParamProcessB kNatronOfxParamProcessB
#define kOfxsParamProcessBLabel kNatronOfxParamProcessBLabel
#define kOfxsParamProcessBHint kNatronOfxParamProcessBHint
#define kOfxsParamProcessA kNatronOfxParamProcessA
#define kOfxsParamProcessALabel kNatronOfxParamProcessALabel
#define kOfxsParamProcessAHint kNatronOfxParamProcessAHint
#else
#define kOfxsParamProcessR      "processR"
#define kOfxsParamProcessRLabel "R"
#define kOfxsParamProcessRHint  "Process red channel."
#define kOfxsParamProcessG      "processG"
#define kOfxsParamProcessGLabel "G"
#define kOfxsParamProcessGHint  "Process green channel."
#define kOfxsParamProcessB      "processB"
#define kOfxsParamProcessBLabel "B"
#define kOfxsParamProcessBHint  "Process blue channel."
#define kOfxsParamProcessA      "processA"
#define kOfxsParamProcessALabel "A"
#define kOfxsParamProcessAHint  "Process alpha channel."
#endif

namespace OFX {
/** @brief The A checkbox of a channel selector (ofxsProcessDescribeParams): none (an effect that never changes
   alpha), checked by default, or unchecked by default (a plug-in whose A was unchecked by default). */
enum class ProcessAlphaEnum
{
    eProcessAlphaNone,
    eProcessAlphaChecked,
    eProcessAlphaUnchecked,
};

/** @brief Define the checkboxes of a channel selector, on one line: R, G, B, and A as alpha says. R, G and B are
   checked by default, so that a plug-in that adds them to an existing version keeps its output. Their names are
   Natron's (kNatronOfxParamProcess*), which it shows in its channel selector; a plug-in that defines its own
   kParamProcess* macros keeps them. */
inline void
ofxsProcessDescribeParams(ImageEffectDescriptor &desc,
                          PageParamDescriptor *page,
                          ProcessAlphaEnum alpha)
{
    const struct {
        const char* name;
        const char* label;
        const char* hint;
    } params[4] = {
        { kOfxsParamProcessR, kOfxsParamProcessRLabel, kOfxsParamProcessRHint },
        { kOfxsParamProcessG, kOfxsParamProcessGLabel, kOfxsParamProcessGHint },
        { kOfxsParamProcessB, kOfxsParamProcessBLabel, kOfxsParamProcessBHint },
        { kOfxsParamProcessA, kOfxsParamProcessALabel, kOfxsParamProcessAHint },
    };
    const int n = (alpha == ProcessAlphaEnum::eProcessAlphaNone) ? 3 : 4;
    for (int i = 0; i < n; ++i) {
        BooleanParamDescriptor* param = desc.defineBooleanParam(params[i].name);
        param->setLabel(params[i].label);
        param->setHint(params[i].hint);
        param->setDefault( (i < 3) || (alpha == ProcessAlphaEnum::eProcessAlphaChecked) );
#ifdef OFX_EXTENSIONS_NUKE
        if (i < n - 1) {
            param->setLayoutHint(eLayoutHintNoNewLine, 1);
        }
#endif
        if (page) {
            page->addChild(*param);
        }
    }
}

/** @brief The same, with A unless alpha is false (for an effect that never changes alpha), all checked by default. */
inline void
ofxsProcessDescribeParams(ImageEffectDescriptor &desc,
                          PageParamDescriptor *page,
                          bool alpha = true)
{
    ofxsProcessDescribeParams(desc, page, alpha ? ProcessAlphaEnum::eProcessAlphaChecked : ProcessAlphaEnum::eProcessAlphaNone);
}

/** @brief The channels to process of a channel selector (ofxsProcessDescribeParams). */
struct OfxsProcessChannels
{
    bool r, g, b, a;
};

/** @brief The params of a channel selector (ofxsProcessDescribeParams), NULL where the plug-in has none. */
struct OfxsProcessParams
{
    BooleanParam* r;
    BooleanParam* g;
    BooleanParam* b;
    BooleanParam* a;

    /** @brief The channels to process at time: a channel without a param is processed. */
    OfxsProcessChannels atTime(double time) const
    {
        OfxsProcessChannels c = {
            !r || r->getValueAtTime(time),
            !g || g->getValueAtTime(time),
            !b || b->getValueAtTime(time),
            !a || a->getValueAtTime(time),
        };

        return c;
    }
};

/** @brief Fetch the params of a channel selector (ofxsProcessDescribeParams), if the plug-in defines them. */
inline OfxsProcessParams
ofxsProcessFetchParams(ImageEffect &effect)
{
    const char* names[4] = { kOfxsParamProcessR, kOfxsParamProcessG, kOfxsParamProcessB, kOfxsParamProcessA };
    BooleanParam* params[4];
    for (int i = 0; i < 4; ++i) {
        params[i] = effect.paramExists(names[i]) ? effect.fetchBooleanParam(names[i]) : NULL;
    }
    OfxsProcessParams p = { params[0], params[1], params[2], params[3] };

    return p;
}

/** @brief Whether the channel selector leaves every channel of an image with nComponents components
   unprocessed (then the effect is an identity). An XY image (2 components) is processed whole, as by the
   compile-time ofxsCopyBackUnprocessedChannels. */
inline bool
ofxsProcessChannelsNone(const OfxsProcessChannels& c,
                        int nComponents)
{
    switch (nComponents) {
    case 1:
        return !c.a;
    case 2:
        return false;
    case 3:
        return !c.r && !c.g && !c.b;
    default:
        return !c.r && !c.g && !c.b && !c.a;
    }
}

/** @brief Whether the channel selector processes every channel of an image with nComponents components (an XY
   image is processed whole). */
inline bool
ofxsProcessChannelsAll(const OfxsProcessChannels& c,
                       int nComponents)
{
    switch (nComponents) {
    case 1:
        return c.a;
    case 2:
        return true;
    case 3:
        return c.r && c.g && c.b;
    default:
        return c.r && c.g && c.b && c.a;
    }
}

/** @brief Copy back the source values of the channels that the selector does not process (0 if there is
   no source pixel), as the compile-time ofxsCopyBackUnprocessedChannels does: an image with 1 component is A,
   3 RGB and 4 RGBA, and an XY image (2 components) is left as it is. */
template <class PIX, int nComponents>
inline void
ofxsCopyBackUnprocessedChannels(const PIX *srcPix,
                                PIX *dstPix,
                                const OfxsProcessChannels& c)
{
    if (nComponents == 1) {
        if (!c.a) {
            dstPix[0] = srcPix ? srcPix[0] : PIX();
        }
    } else if (nComponents >= 3) {
        const bool process[4] = { c.r, c.g, c.b, c.a };
        for (int i = 0; i < nComponents; ++i) {
            if (!process[i]) {
                dstPix[i] = srcPix ? srcPix[i] : PIX();
            }
        }
    }
}

// Implementation of ofxsProcessRGBA() and ofxsProcessRGB(): each function turns one
// runtime bool into a template argument, then calls the function for the next channel.
namespace RGBAProcessingDetail {
template <class PROC, bool processR, bool processG, bool processB>
inline void
dispatchA(PROC &proc, bool a, const OfxRectI& procWindow, const OfxPointD& rs)
{
    if (a) {
        proc.template process<processR, processG, processB, true >(procWindow, rs);
    } else {
        proc.template process<processR, processG, processB, false>(procWindow, rs);
    }
}

template <class PROC, bool processR, bool processG>
inline void
dispatchB(PROC &proc, bool b, bool a, const OfxRectI& procWindow, const OfxPointD& rs)
{
    if (b) {
        dispatchA<PROC, processR, processG, true >(proc, a, procWindow, rs);
    } else {
        dispatchA<PROC, processR, processG, false>(proc, a, procWindow, rs);
    }
}

template <class PROC, bool processR>
inline void
dispatchG(PROC &proc, bool g, bool b, bool a, const OfxRectI& procWindow, const OfxPointD& rs)
{
    if (g) {
        dispatchB<PROC, processR, true >(proc, b, a, procWindow, rs);
    } else {
        dispatchB<PROC, processR, false>(proc, b, a, procWindow, rs);
    }
}

template <class PROC, bool processR, bool processG>
inline void
dispatchRGB_B(PROC &proc, bool b, const OfxRectI& procWindow, const OfxPointD& rs)
{
    if (b) {
        proc.template process<processR, processG, true >(procWindow, rs);
    } else {
        proc.template process<processR, processG, false>(procWindow, rs);
    }
}

template <class PROC, bool processR>
inline void
dispatchRGB_G(PROC &proc, bool g, bool b, const OfxRectI& procWindow, const OfxPointD& rs)
{
    if (g) {
        dispatchRGB_B<PROC, processR, true >(proc, b, procWindow, rs);
    } else {
        dispatchRGB_B<PROC, processR, false>(proc, b, procWindow, rs);
    }
}
} // namespace RGBAProcessingDetail

/** @brief Call proc.process<processR, processG, processB, processA>(procWindow, rs),
   where the template arguments are the selected channels that exist in an image
   with nComponents components. */
template <int nComponents, class PROC>
inline void
ofxsProcessRGBA(PROC &proc,
                bool processR,
                bool processG,
                bool processB,
                bool processA,
                const OfxRectI& procWindow,
                const OfxPointD& rs)
{
#ifndef __COVERITY__ // too many coverity[dead_error_line] errors
    const bool r = processR && (nComponents != 1);
    const bool g = processG && (nComponents >= 2);
    const bool b = processB && (nComponents >= 3);
    const bool a = processA && (nComponents == 1 || nComponents == 4);
    if (r) {
        RGBAProcessingDetail::dispatchG<PROC, true >(proc, g, b, a, procWindow, rs);
    } else {
        RGBAProcessingDetail::dispatchG<PROC, false>(proc, g, b, a, procWindow, rs);
    }
#else
    (void)proc; (void)processR; (void)processG; (void)processB; (void)processA; (void)procWindow; (void)rs;
#endif
}

/** @brief Same as ofxsProcessRGBA, for processors that only select R, G and B:
   calls proc.process<processR, processG, processB>(procWindow, rs). */
template <int nComponents, class PROC>
inline void
ofxsProcessRGB(PROC &proc,
               bool processR,
               bool processG,
               bool processB,
               const OfxRectI& procWindow,
               const OfxPointD& rs)
{
#ifndef __COVERITY__ // too many coverity[dead_error_line] errors
    const bool r = processR && (nComponents != 1);
    const bool g = processG && (nComponents >= 2);
    const bool b = processB && (nComponents >= 3);
    if (r) {
        RGBAProcessingDetail::dispatchRGB_G<PROC, true >(proc, g, b, procWindow, rs);
    } else {
        RGBAProcessingDetail::dispatchRGB_G<PROC, false>(proc, g, b, procWindow, rs);
    }
#else
    (void)proc; (void)processR; (void)processG; (void)processB; (void)procWindow; (void)rs;
#endif
}

/** @brief Copy back the original values of the channels that were not processed
   (or zero if there is no source pixel). */
template <class PIX, int nComponents, bool processR, bool processG, bool processB, bool processA>
inline void
ofxsCopyBackUnprocessedChannels(const PIX *srcPix,
                                PIX *dstPix)
{
    if (nComponents == 1) {
        if (!processA) {
            dstPix[0] = srcPix ? srcPix[0] : PIX();
        }
    } else if ( (nComponents == 3) || (nComponents == 4) ) {
        if (!processR) {
            dstPix[0] = srcPix ? srcPix[0] : PIX();
        }
        if (!processG) {
            dstPix[1] = srcPix ? srcPix[1] : PIX();
        }
        if (!processB) {
            dstPix[2] = srcPix ? srcPix[2] : PIX();
        }
        if ( !processA && (nComponents == 4) ) {
            dstPix[3] = srcPix ? srcPix[3] : PIX();
        }
    }
}

// the name of the param of ofxsPremultDescribeParamChanged that most plug-ins use (openfx-misc's plug-ins define it
// too, the same: an identical redefinition is valid)
#define kParamPremultChanged "premultChanged"

/** @brief The hidden Boolean param that records that the user changed (Un)premult (premultChanged), or
   another param that a plug-in sets from the source clip (e.g. processChanged), so that
   ofxsPremultUpdateFromSourceClip no longer sets it: false by default, not animated, and its changes don't
   render again. The plug-in sets it to true in changedParam, on a user edit of that param.
   To be called from describeInContext(). */
inline BooleanParamDescriptor*
ofxsPremultDescribeParamChanged(ImageEffectDescriptor &desc,
                                const std::string &name,
                                PageParamDescriptor *page)
{
    BooleanParamDescriptor* param = desc.defineBooleanParam(name);
    param->setDefault(false);
    param->setIsSecretAndDisabled(true);
    param->setAnimates(false);
    param->setEvaluateOnChange(false);
    if (page) {
        page->addChild(*param);
    }

    return param;
}

/** @brief When the user connects the source clip, and the premult parameter was never
   changed by the user, set premult according to the source premultiplication state.
   To be called from ImageEffect::changedClip(). */
inline void
ofxsPremultUpdateFromSourceClip(const InstanceChangedArgs &args,
                                const std::string &clipName,
                                Clip *srcClip,
                                BooleanParam *premult,
                                BooleanParam *premultChanged)
{
    if ( (clipName == kOfxImageEffectSimpleSourceClipName) &&
         srcClip && srcClip->isConnected() &&
         !premultChanged->getValue() &&
         ( args.reason == eChangeUserEdit) ) {
        if (srcClip->getPixelComponents() != ePixelComponentRGBA) {
            premult->setValue(false);
        } else {
            switch ( srcClip->getPreMultiplication() ) {
            case eImageOpaque:
                premult->setValue(false);
                break;
            case eImagePreMultiplied:
                premult->setValue(true);
                break;
            case eImageUnPreMultiplied:
                premult->setValue(false);
                break;
            }
        }
    }
}

/** @brief Returns true if masking is enabled with a non-inverted mask whose RoD does
   not intersect the render window, in which case the effect is identity.
   To be called from ImageEffect::isIdentity(). */
inline bool
ofxsMaskRoDExcludesRenderWindow(const IsIdentityArguments &args,
                                Clip *maskClip,
                                BooleanParam *maskApply,
                                BooleanParam *maskInvert)
{
    // Skipped on hosts without multi-resolution: there, all inputs have the same RoD anyway,
    // and some (e.g. Sony Catalyst Edit) return clip RoDs in pixels instead of canonical coordinates.
    OfxRectI maskRoD;

    return ( getImageEffectHostDescription()->supportsMultiResolution &&
             ofxsMaskGetRoDPixel(maskClip, maskApply, maskInvert, args.time, args.renderScale, &maskRoD) &&
             !Coords::rectIntersection<OfxRectI>(args.renderWindow, maskRoD, 0) );
}
} // namespace OFX

#endif // openfx_supportext_ofxsRGBAProcessing_h
