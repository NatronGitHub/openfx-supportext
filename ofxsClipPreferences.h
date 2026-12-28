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
 * Clip preferences of an effect whose Output follows one input (the shown clip) while other inputs, which only an
 * analysis reads, keep their own depth: openfx-misc's DenoiseSharpen, MatchGrade and Grain, and openfx-io's SeGrain.
 * Connecting an analysis input then never changes the output's format, and the host doesn't requantize what the
 * analysis measures.
 *
 * The spec (https://openfx.readthedocs.io/en/main/Reference/ofxClipPreferences.html, the same in OFX 1.5.1):
 * - depths (kOfxImageEffectPropSupportsMultipleClipDepths): "If the host sets this to 0, then all effect's input and
 *   output clips will always have the same component depth, and the plugin may not remap them." "If the plugin sets
 *   this to 0, then the host will transparently map all of an effect's input and output clips to a single depth".
 *   "In the above two cases, the common component depth chosen will be the deepest depth of any input clip mapped to
 *   a depth the plugin supports that loses the least precision" (why ofxsReadDepth reads half as float). "If both the
 *   plugin and host set this to 1, then the plugin can, during the kOfxImageEffectActionGetClipPreferences, specify
 *   how the host is to map each clip, including the output clip";
 * - pixel aspect ratios: likewise with kOfxImageEffectPropSupportsMultipleClipPARs ("the smallest on all the
 *   inputs");
 * - components: "In all contexts, except for the general context, mandated input clips cannot have their component
 *   types remapped, nor can the output. Optional input clips can always have their component types remapped." "In the
 *   general context, all input clips may be remapped, as can the output clip. The output clip has its default
 *   components set to be: RGBA if any of the inputs is RGBA";
 * - in the transition, paint and retimer contexts
 *   (https://openfx.readthedocs.io/en/main/Reference/ofxImageEffectContexts.html), "a plugin cannot change any of the
 *   pixel preferences of any of the clips": these helpers set nothing there.
 * The plug-in sets the Output's premultiplication, since the host's default comes from all the inputs.
 *
 * Precondition: the plug-in describes setSupportsMultipleClipDepths(true) and setSupportsMultipleClipPARs(true). The
 * spec needs both the plug-in's and the host's flag, and these helpers, which an instance calls, can read only the
 * host's.
 *
 * On a host that supports neither (an OFX 1.4 host may not), the spec's single depth and pixel aspect ratio apply, and
 * an analysis input may change them, but the components and the premultiplication are still set.
 */

#ifndef openfx_supportext_ofxsClipPreferences_h
#define openfx_supportext_ofxsClipPreferences_h

#include <algorithm> // std::find
#include <initializer_list>

#include "ofxsImageEffect.h"

namespace OFX {

// The depth at which an effect that reads 8-bit, 16-bit and float reads clip: its own (unmapped) depth if it is 8-bit
// or 16-bit, else float (half, which it doesn't read).
inline BitDepthEnum
ofxsReadDepth(const Clip& clip)
{
    const BitDepthEnum depth = clip.getUnmappedPixelDepth();

    return ( (depth == eBitDepthUByte) || (depth == eBitDepthUShort) ) ? depth : eBitDepthFloat;
}

// Whether the effect's context lets the clip preferences change the pixel preferences: not the transition, paint
// and retimer contexts (see above).
inline bool
ofxsPixelPreferencesSettable(const ImageEffect& effect)
{
    const ContextEnum context = effect.getContext();

    return (context != eContextTransition) && (context != eContextPaint) && (context != eContextRetimer);
}

// Each of clips that is connected (NULL skipped) keeps its own depth (ofxsReadDepth), on a host that supports
// multiple clip depths: the inputs that only an analysis reads. Their components and pixel aspect ratio are not set.
inline void
ofxsClipsKeepOwnDepth(const ImageEffect& effect,
                      ClipPreferencesSetter& clipPreferences,
                      std::initializer_list<Clip*> clips)
{
    if ( !ofxsPixelPreferencesSettable(effect) || !getImageEffectHostDescription()->supportsMultipleClipDepths ) {
        return;
    }
    for (Clip* clip : clips) {
        if ( clip && clip->isConnected() ) {
            clipPreferences.setClipBitDepth( *clip, ofxsReadDepth(*clip) );
        }
    }
}

// The Output (dst) follows the shown clip, if it is connected:
// - components, in the general context: shown's own (unmapped) components if they are among ownComponents, else
//   RGBA, to which the host maps the others; shown and dst get them (in the other contexts, the Output has the
//   components of the Source already);
// - premultiplication: shown's, or opaque for components without alpha (RGB, XY);
// - on a host that supports multiple clip depths, shown, dst and each connected clip of followers (NULL skipped) get
//   shown's depth (ofxsReadDepth): the followers are the inputs that the render reads with the Output's pixel type,
//   such as a mask;
// - on a host that supports multiple clip pixel aspect ratios, dst and each connected follower get shown's.
// Nothing in the transition, paint and retimer contexts.
inline void
ofxsOutputFollowsClip(const ImageEffect& effect,
                      ClipPreferencesSetter& clipPreferences,
                      Clip& shown,
                      Clip& dst,
                      std::initializer_list<PixelComponentEnum> ownComponents = { ePixelComponentRGB },
                      std::initializer_list<Clip*> followers = {})
{
    if ( !ofxsPixelPreferencesSettable(effect) || !shown.isConnected() ) {
        return;
    }
    PixelComponentEnum comps = shown.getUnmappedPixelComponents();
    if (std::find(ownComponents.begin(), ownComponents.end(), comps) == ownComponents.end()) {
        comps = ePixelComponentRGBA;
    }
    if (effect.getContext() == eContextGeneral) {
        clipPreferences.setClipComponents(shown, comps);
        clipPreferences.setClipComponents(dst, comps);
    }
    const bool hasAlpha = (comps == ePixelComponentRGBA) || (comps == ePixelComponentAlpha);
    clipPreferences.setOutputPremultiplication( hasAlpha ? shown.getPreMultiplication() : eImageOpaque );
    const ImageEffectHostDescription& host = *getImageEffectHostDescription();
    if (host.supportsMultipleClipDepths) {
        const BitDepthEnum depth = ofxsReadDepth(shown);
        clipPreferences.setClipBitDepth(shown, depth);
        clipPreferences.setClipBitDepth(dst, depth);
        for (Clip* clip : followers) {
            if ( clip && clip->isConnected() ) {
                clipPreferences.setClipBitDepth(*clip, depth);
            }
        }
    }
    if (host.supportsMultipleClipPARs) {
        const double par = shown.getPixelAspectRatio();
        clipPreferences.setPixelAspectRatio(dst, par);
        for (Clip* clip : followers) {
            if ( clip && clip->isConnected() ) {
                clipPreferences.setPixelAspectRatio(*clip, par);
            }
        }
    }
}
} // namespace OFX

#endif // openfx_supportext_ofxsClipPreferences_h
