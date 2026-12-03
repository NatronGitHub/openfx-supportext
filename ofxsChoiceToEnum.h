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
 * The value of a Choice parameter as an enum, with a range check (#327).
 */

#ifndef openfx_supportext_ofxsChoiceToEnum_h
#define openfx_supportext_ofxsChoiceToEnum_h

#include <type_traits>

namespace OFX {

// The Choice value as the enum E, whose options are 0 to last: if value is one of them, sets *out and returns
// true, else returns false and leaves *out unchanged (a corrupt project, a buggy host or a script), since casting
// an int outside an enum's range is undefined. A render that gets false fails with a persistent error message
// rather than render another option or leave its output unwritten (Transform3x3Plugin::render, #306); the
// other actions use the value *out had (a default).
//     FilterEnum filter = eFilterCubic;
//     if ( !ofxsChoiceToEnum(_filter->getValueAtTime(time), eFilterSinc4, &filter) ) { ...the render fails }
template <class E>
constexpr bool
ofxsChoiceToEnum(int value,
                 E last,
                 E* out)
{
    static_assert(std::is_enum<E>::value, "ofxsChoiceToEnum converts to an enum");
    if ( (value < 0) || ( value > static_cast<int>(last) ) ) {
        return false;
    }
    *out = static_cast<E>(value);

    return true;
}
} // namespace OFX

#endif // openfx_supportext_ofxsChoiceToEnum_h
