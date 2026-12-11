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
 * The value of a Choice parameter as an enum, with a range check (#327), and the render's failure on a value that
 * is not an option (#348), and the check of the minimum openfx (ParamSetDescriptor::defineChoiceParamByID()).
 */

#ifndef openfx_supportext_ofxsChoiceToEnum_h
#define openfx_supportext_ofxsChoiceToEnum_h

#include <optional>
#include <string>
#include <type_traits>
#include <utility> // std::declval

#include "ofxsImageEffect.h"

namespace OFX {
// SupportExt needs openfx a5d55f0a or later, whose Support library has ParamSetDescriptor::defineChoiceParamByID(),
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
              "SupportExt needs NatronGitHub openfx a5d55f0a (2026-12-09) or later, whose Support library has "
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
} // namespace OFX

#endif // openfx_supportext_ofxsChoiceToEnum_h
