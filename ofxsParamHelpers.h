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
 * Parameter helpers:
 * - Choice params: the value as an enum, range-checked, and the render's failure on a value that is not an option;
 * - normalised defaults of spatial double params on hosts that ignore kOfxParamPropDefaultCoordinateSystem.
 */

/*
 * The value of a Choice parameter as an enum, with a range check (#327), and the render's failure on a value that
 * is not an option (#348), and the check of the minimum openfx (ParamSetDescriptor::defineChoiceParamByID()).
 */

/*
 * Normalised defaults on hosts that ignore kOfxParamPropDefaultCoordinateSystem.
 *
 * A spatial double param can give its default in normalised coordinates
 * (kOfxParamPropDefaultCoordinateSystem = kOfxParamCoordinatesNormalised, OFX 1.2): "by saying
 * normalised and 0.5 it would be in the 'middle'". Some hosts (e.g. DaVinci Resolve) don't
 * support the property and give the plug-in the normalised default as is, so a default size of
 * (1, 1) becomes a 1x1 pixel rectangle.
 *
 * - In describe, call ofxsSetDefaultCoordinateSystemNormalised(param) instead of
 *   param.setDefaultCoordinateSystem(eCoordinatesNormalised): it also records whether the host
 *   ignores the property.
 * - Last in the effect's constructor (after fetching every member that changedParam() uses: a
 *   host may send kOfxActionInstanceChanged from setValue), call ofxsDenormaliseUntouchedDefault()
 *   for each such param. On those hosts only, a value that still equals its normalised default (a
 *   new instance, or an old project's untouched default: "if the values are being loaded from an
 *   old setup, that load should have taken place before the create instance action is called")
 *   is converted to canonical coordinates as the spec says ("you use the project size and
 *   offset": size * value for a size, size * value + offset for a position). Edited values are
 *   kept. A value the user set to exactly the default can't be told apart from an untouched one;
 *   for a rectangle, convert its size only if its corner was untouched too (see below).
 *   Converting again is a no-op, and a value that the conversion leaves unchanged (e.g. a (0, 0)
 *   position with a (0, 0) offset) is not set.
 * - Setting a value in the constructor (kOfxActionCreateInstance) goes beyond ofxParam.h's
 *   "paramSetValue should only be called from within a kOfxActionInstanceChanged or interact
 *   action", as ofxsGenerator.cpp and several plug-ins already do: it is the only time an
 *   untouched default can be recognised.
 */

#ifndef openfx_supportext_ofxsParamHelpers_h
#define openfx_supportext_ofxsParamHelpers_h

#include <optional>
#include <string>
#include <type_traits>
#include <utility> // std::declval

#include "ofxsImageEffect.h"

namespace OFX {
// Choice params

// SupportExt needs openfx 74a419e9 or later, whose Support library has ParamSetDescriptor::defineChoiceParamByID(),
// which defines a shared choice param by option ID. openfx defines no feature macro for it, and every macro that
// SupportExt checks predates it, so an #error can't tell: this static_assert on a call of the member (which allows
// overloads) is the check. A helper that calls the member includes this header first, so that the message comes
// before the errors of the calls.
namespace ofxsChoiceToEnumDetail {
template <class D, class = void>
struct HasDefineChoiceParamByID
    : std::false_type
{
};

template <class D>
struct HasDefineChoiceParamByID<D, std::void_t<decltype( std::declval<D&>().defineChoiceParamByID( std::string(), {} ) )> >
    : std::true_type
{
};
} // namespace ofxsChoiceToEnumDetail
static_assert(ofxsChoiceToEnumDetail::HasDefineChoiceParamByID<ParamSetDescriptor>::value,
              "SupportExt needs NatronGitHub openfx 74a419e9 (2026-12-26) or later, whose Support library has "
              "ParamSetDescriptor::defineChoiceParamByID()");

// The Choice value as the enum E, whose options are 0 to last, or no value if it is not one of them (a corrupt
// project, a buggy host or a script), since casting an int outside an enum's range is undefined. A render that
// gets no value fails with a persistent error message rather than render another option or leave its output
// unwritten (Transform3x3Plugin::render, #306; ofxsChoiceToEnumForRender below); the other actions use a default.
//     const FilterEnum roiFilter = ofxsChoiceToEnum(value, eFilterSinc4).value_or(eFilterCubic);
template <class E>
[[nodiscard]] constexpr std::optional<E>
ofxsChoiceToEnum(int value,
                 E last)
{
    static_assert(std::is_enum<E>::value, "ofxsChoiceToEnum converts to an enum");
    if ( (value < 0) || ( value > static_cast<int>(last) ) ) {
        return std::nullopt;
    }

    return static_cast<E>(value);
}

// The render fails (kOfxStatFailed) with the persistent error message if known is false, rather than render
// another option or leave its output unwritten; otherwise it clears the persistent message, which a previous
// render may have set.
// The convention for that message: the render that fails sets it, and the next render that has known values
// clears it (this call does both). A plug-in also clears it in changedParam, since Nuke doesn't call render
// again after an error, so that a render would never clear it there (Transform3x3Plugin::changedParam).
// It clears any persistent message: one that the plug-in set outside render (in getClipPreferences, say) doesn't
// last through a render. Concurrent renders at different times (an animated Choice) can clear each other's
// error: the last call wins.
// For a check that isn't a single Choice value (a filter dispatch, two Choice values):
//     ofxsRenderFailsUnless(*this, rendered, "Unknown filter");
inline void
ofxsRenderFailsUnless(ImageEffect& effect,
                      bool known,
                      const char* message)
{
    if (!known) {
        effect.setPersistentMessage(Message::eMessageError, "", message);
        throwSuiteStatusException(kOfxStatFailed);
    }
    effect.clearPersistentMessage();
}

// The Choice value as the enum E, whose options are 0 to last, for the render: ofxsChoiceToEnum, and the render
// fails with the persistent error message if the value is not an option (ofxsRenderFailsUnless).
//     const MergingFunctionEnum operation =
//         ofxsChoiceToEnumForRender(*this, _operation->getValueAtTime(time), eMergeXOR, "Unknown operation");
template <class E>
[[nodiscard]] E
ofxsChoiceToEnumForRender(ImageEffect& effect,
                          int value,
                          E last,
                          const char* message)
{
    const std::optional<E> e = ofxsChoiceToEnum(value, last);
    ofxsRenderFailsUnless(effect, e.has_value(), message);

    return *e;
}

// The UI colours (setUIColour) of the red, green, blue and alpha curves of a parametric param, shared by the
// curve plug-ins so that their curves look the same.
constexpr OfxRGBColourD kOfxsCurveColourRed = { 0.711519527404004, 0.164533420851110, 0.164533420851110 };
constexpr OfxRGBColourD kOfxsCurveColourGreen = { 0., 0.546986106552894, 0. };
constexpr OfxRGBColourD kOfxsCurveColourBlue = { 0.288480472595996, 0.288480472595996, 0.835466579148890 };
constexpr OfxRGBColourD kOfxsCurveColourAlpha = { 0.398979, 0.398979, 0.398979 };

// Normalised defaults

// Whether the host ignores kOfxParamPropDefaultCoordinateSystem: a host property, so one flag is
// shared by all the plug-ins of a binary (e.g. a combined bundle). Written in describe (which
// always comes before creating instances, in every process that loads the binary) and read when
// creating instances; it only goes from false to true. Like the other describe-time host
// capabilities, it is global state.
inline bool&
ofxsHostIgnoresNormalisedDefaults()
{
    static bool ignores = false;

    return ignores;
}

// Describe: the default of param is in normalised coordinates.
inline void
ofxsSetDefaultCoordinateSystemNormalised(BaseDoubleParamDescriptor& param)
{
    if ( param.supportsDefaultCoordinateSystem() ) {
        param.setDefaultCoordinateSystem(eCoordinatesNormalised);
    } else {
        ofxsHostIgnoresNormalisedDefaults() = true;
    }
}

// Instance (last in the effect's constructor): on a host that ignores normalised defaults, convert
// a value that still equals its normalised default to canonical coordinates: project size *
// value, plus the project offset if isPosition. Animated params (with keys) are left alone.
// Returns true if the value was its untouched default on such a host (whether or not the
// conversion changed it), so that a rectangle's size can be converted only if its corner was:
//     if ( ofxsDenormaliseUntouchedDefault(*this, *_btmLeft, /*isPosition=*/true) ) {
//         ofxsDenormaliseUntouchedDefault(*this, *_size, /*isPosition=*/false);
//     }
inline bool
ofxsDenormaliseUntouchedDefault(const ImageEffect& effect,
                                Double2DParam& param,
                                bool isPosition)
{
    if ( !ofxsHostIgnoresNormalisedDefaults() || (param.getNumKeys() > 0) ) {
        return false;
    }
    double dx, dy;
    param.getDefault(dx, dy);
    const OfxPointD v = param.getValue();
    if ( (v.x != dx) || (v.y != dy) ) {
        return false; // edited, or already converted
    }
    const OfxPointD size = effect.getProjectSize();
    const OfxPointD offset = isPosition ? effect.getProjectOffset() : OfxPointD{0., 0.};
    const double x = v.x * size.x + offset.x;
    const double y = v.y * size.y + offset.y;
    if ( (x != v.x) || (y != v.y) ) {
        param.setValue(x, y);
    }

    return true;
}
} // namespace OFX

#endif // openfx_supportext_ofxsParamHelpers_h
