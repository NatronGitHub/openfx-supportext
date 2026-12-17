/* -*- mode: c++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4; -*- */
/* ***** BEGIN LICENSE BLOCK *****
 * This file is part of openfx-supportext <https://github.com/NatronGitHub/openfx-supportext>,
 * (C) 2018-2026 The Natron Developers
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
 * Time: the Shutter, Shutter Offset and Custom Offset params of motion blur and the shutter interval
 * (ofxsShutter.cpp, the SHUTTER component), and the time domain of an effect from its connected inputs
 * (header only, below).
 */

#ifndef openfx_supportext_ofxsTime_h
#define openfx_supportext_ofxsTime_h

#include <algorithm>
#include <climits> // INT_MIN, INT_MAX (kOfxFlagInfiniteMin, kOfxFlagInfiniteMax)
#include <cmath>
#include <initializer_list>
#include <memory>

#include "ofxsImageEffect.h"
#include "ofxsMacros.h"

// The shutter of motion blur (ofxsShutter.cpp, the SHUTTER component). Its kParamShutter* macros are global: a
// plug-in that includes this header doesn't define macros of the same names.

#define kParamShutter "shutter"
#define kParamShutterLabel "Shutter"
#define kParamShutterHint "Controls how long (in frames) the shutter should remain open."

#define kParamShutterOffset "shutterOffset"
#define kParamShutterOffsetLabel "Shutter Offset"
#define kParamShutterOffsetHint "Controls when the shutter should be open/closed. Ignored if there is no motion blur (i.e. shutter=0 or motionBlur=0)."
#define kParamShutterOffsetOptionCentered "Centered", "Centers the shutter around the frame (from t-shutter/2 to t+shutter/2)", "centered"
#define kParamShutterOffsetOptionStart "Start", "Open the shutter at the frame (from t to t+shutter)", "start"
#define kParamShutterOffsetOptionEnd "End", "Close the shutter at the frame (from t-shutter to t)", "end"
#define kParamShutterOffsetOptionCustom "Custom", "Open the shutter at t+shuttercustomoffset (from t+shuttercustomoffset to t+shuttercustomoffset+shutter)", "custom"

enum ShutterOffsetEnum
{
    eShutterOffsetCentered,
    eShutterOffsetStart,
    eShutterOffsetEnd,
    eShutterOffsetCustom
};


#define kParamShutterCustomOffset "shutterCustomOffset"
#define kParamShutterCustomOffsetLabel "Custom Offset"
#define kParamShutterCustomOffsetHint "When custom is selected, the shutter is open at current time plus this offset (in frames). Ignored if there is no motion blur (i.e. shutter=0 or motionBlur=0)."

namespace OFX {
void shutterDescribeInContext(OFX::ImageEffectDescriptor &desc, OFX::ContextEnum context, OFX::PageParamDescriptor* page);
void shutterRange(double time, double shutter, ShutterOffsetEnum shutteroffset, double shuttercustomoffset, OfxRangeD* range);

/*
 * The time domain (header only): the infinite ends of a frame range, and the time domain of an effect whose image
 * inputs are all optional.
 *
 * kOfxImageEffectActionGetTimeDomain (ofxImageEffect.h) is defined for the general context (Natron also calls it
 * in other contexts), and its default is "the union of all the frame ranges of the non optional input clips,
 * infinite if there are no non optional input clips". An effect whose image inputs are all optional (Merge, Switch,
 * a keyer with an optional Source, a text renderer drawn over an optional background...) thus gets an infinite
 * time domain from a host that follows the spec, even when an input with a finite range is connected. Such an
 * effect traps the action and returns the union of the frame ranges of its connected image inputs (an effect with a
 * non-optional image input doesn't trap it, and gets the spec's default). Mask inputs don't count: they are
 * optional, and a mask may cover only part of the frames, so the caller doesn't pass them:
 *
 *     bool
 *     MyPlugin::getTimeDomain(OfxRangeD &range)
 *     {
 *         if (getContext() != OFX::eContextGeneral) {
 *             return false; // the host's default
 *         }
 *
 *         return OFX::ofxsTimeDomainUnionOfConnectedClips({ _srcClipA, _srcClipB }, range);
 *     }
 */

/// True if t is the start of an infinite frame range: kOfxFlagInfiniteMin (ofxCore.h, INT_MIN, the value of Natron's
/// infinite ranges) or below, -infinity included. A shifted or scaled flag is no longer a flag, so an effect that
/// offsets or scales its input's frame range (a time offset, a retime) keeps such an end as it is.
inline bool
ofxsFrameIsInfiniteMin(double t)
{
    return t <= kOfxFlagInfiniteMin;
}

/// True if t is the end of an infinite frame range: kOfxFlagInfiniteMax (INT_MAX) or above, +infinity included.
inline bool
ofxsFrameIsInfiniteMax(double t)
{
    return t >= kOfxFlagInfiniteMax;
}

/// The union of the frame ranges (Clip::getFrameRange()) of the connected clips in [first, last), a range of
/// pointers to OFX::Clip (const or not), e.g. a std::vector<OFX::Clip*>.
///
/// - Only connected clips count: null pointers and unconnected clips are skipped, without reading their frame range
///   (an unconnected clip's frame range is the host's choice: Natron returns the project's frame range).
/// - A connected clip whose frame range is NaN or empty (min > max) is skipped too.
/// - The result spans the smallest start and the largest end of the counted clips, as the spec's default does: it
///   is infinite on a side (an infinite flag, see ofxsFrameIsInfiniteMin() and ofxsFrameIsInfiniteMax()) if a
///   counted clip is infinite on that side: a generator connected beside a clip of frames 1-100 gives an infinite
///   range.
/// - The ends are not rounded: the frame ranges are the host's, and the time domain is a range of doubles too.
///
/// Returns true and sets range if at least one clip counts. Returns false, and leaves range unchanged, if none
/// does (no input connected, or only inputs with a NaN or empty frame range): the plug-in should then return false
/// from getTimeDomain (the action is not trapped), so that the host's default applies (infinite on a host that
/// follows the spec, which suits an effect that renders without inputs); a plug-in that wants another range
/// without inputs (e.g. a single frame) sets it itself and returns true.
template <typename ClipIterator>
bool
ofxsTimeDomainUnionOfConnectedClips(ClipIterator first,
                                    ClipIterator last,
                                    OfxRangeD &range)
{
    bool found = false;
    OfxRangeD u = { 0., 0. };
    for (; first != last; ++first) {
        const Clip* clip = *first;
        if ( !clip || !clip->isConnected() ) {
            continue;
        }
        const OfxRangeD r = clip->getFrameRange();
        if ( std::isnan(r.min) || std::isnan(r.max) || (r.min > r.max) ) {
            continue;
        }
        if (!found) {
            u = r;
            found = true;
        } else {
            u.min = (std::min)(u.min, r.min);
            u.max = (std::max)(u.max, r.max);
        }
    }
    if (found) {
        range = u;
    }

    return found;
}

/// The same, for a list of clips: ofxsTimeDomainUnionOfConnectedClips({ _srcClipA, _srcClipB }, range).
inline bool
ofxsTimeDomainUnionOfConnectedClips(std::initializer_list<const Clip*> clips,
                                    OfxRangeD &range)
{
    return ofxsTimeDomainUnionOfConnectedClips(clips.begin(), clips.end(), range);
}
} // namespace OFX

#endif /* defined(openfx_supportext_ofxsTime_h) */
