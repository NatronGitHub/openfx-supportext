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
 * OFX Merge helpers
 */

#ifndef Misc_Merging_helper_h
#define Misc_Merging_helper_h

#include <cassert>
#include <cmath>
#include <cfloat>
#include <algorithm>
#include <cstddef> // std::size_t
#include <cstdint>
#include <cstring> // std::memcpy
#include <limits>
#include <type_traits>

#include "ofxsImageEffect.h"
#include "ofxsMacros.h"
#include "ofxsNonFinite.h"

namespace OFX {
// References:
//
// SVG Compositing Specification:
//   http://www.w3.org/TR/SVGCompositing/
// PDF Reference v1.7:
//   http://www.adobe.com/content/dam/Adobe/en/devnet/acrobat/pdfs/pdf_reference_1-7.pdf
//   http://www.adobe.com/devnet/pdf/pdf_reference_archive.html
// Adobe photoshop blending modes:
//   http://helpx.adobe.com/en/photoshop/using/blending-modes.html
//   http://www.deepskycolors.com/archive/2010/04/21/formulas-for-Photoshop-blending-modes.html
// ImageMagick:
//   http://www.imagemagick.org/Usage/compose/
//
// Note about the Soft-Light operation:
// Soft-light as implemented in Nuke comes from the SVG 2004 specification, which is wrong.
// In SVG 2004, 'Soft_Light' did not work as expected, producing a brightening for any non-gray shade
// image overlay.
// It was fixed in the March 2009 SVG specification, which was used for this implementation.
// The formula in SVG Compositing 2015 (https://www.w3.org/TR/compositing-1/) is unchanged.

namespace MergeImages2D {
// please keep this long list sorted alphabetically
enum MergingFunctionEnum
{
    eMergeATop = 0,
    eMergeAverage,
    eMergeColor,
    eMergeColorBurn,
    eMergeColorDodge,
    eMergeConjointOver,
    eMergeCopy,
    eMergeDifference,
    eMergeDisjointOver,
    eMergeDivide,
    eMergeExclusion,
    eMergeFreeze,
    eMergeFrom,
    eMergeGeometric,
    eMergeGrainExtract,
    eMergeGrainMerge,
    eMergeHardLight,
    eMergeHue,
    eMergeHypot,
    eMergeIn,
    //eMergeInterpolated,
    eMergeLuminosity,
    eMergeMask,
    eMergeMatte,
    eMergeMax,
    eMergeMin,
    eMergeMinus,
    eMergeMultiply,
    eMergeOut,
    eMergeOver,
    eMergeOverlay,
    eMergePinLight,
    eMergePlus,
    eMergeReflect,
    eMergeSaturation,
    eMergeScreen,
    eMergeSoftLight,
    eMergeStencil,
    eMergeUnder,
    eMergeXOR,
};

inline bool
isMaskable(MergingFunctionEnum operation)
{
    switch (operation) {
    case eMergeAverage:
    case eMergeColorBurn:
    case eMergeColorDodge:
    case eMergeDifference:
    case eMergeDivide:
    case eMergeExclusion:
    case eMergeFrom:
    case eMergeFreeze:
    case eMergeGeometric:
    case eMergeGrainExtract:
    case eMergeGrainMerge:
    case eMergeHardLight:
    case eMergeHypot:
    //case eMergeInterpolated:
    case eMergeMax:
    case eMergeMin:
    case eMergeMinus:
    case eMergeMultiply:
    case eMergeOverlay:
    case eMergePinLight:
    case eMergePlus:
    case eMergeReflect:
    case eMergeSoftLight:

        return true;
    case eMergeATop:
    case eMergeConjointOver:
    case eMergeCopy:
    case eMergeDisjointOver:
    case eMergeIn:
    case eMergeMask:
    case eMergeMatte:
    case eMergeOut:
    case eMergeOver:
    case eMergeScreen:
    case eMergeStencil:
    case eMergeUnder:
    case eMergeXOR:
    case eMergeHue:
    case eMergeSaturation:
    case eMergeColor:
    case eMergeLuminosity:

        return false;
    }

    return true;
} // isMaskable

// if Aa is black and transparent, does the operator give Bb?
inline bool
isIdentityForBOnly(MergingFunctionEnum operation)
{
    switch (operation) {
    case eMergeATop: //"Ab + B(1 - a) (a.k.a. src-atop)";
    case eMergeExclusion: //"A+B-2AB";
    case eMergeMatte: //"Aa + B(1-a) (unpremultiplied over)";
    case eMergeOver: //"A+B(1-a) (a.k.a. src-over)";
    case eMergePlus: //"A+B (a.k.a. add)";
    case eMergeScreen: //"A+B-AB if A or B <= 1, otherwise max(A, B)";
    case eMergeStencil: //"B(1-a) (a.k.a. dst-out)";
    case eMergeUnder: //"A(1-b)+B (a.k.a. dst-over)";
    case eMergeXOR: //"A(1-b)+B(1-a)";

        return true;

    case eMergeAverage: // "(A + B) / 2";
    case eMergeColor: // "SetLum(A, Lum(B))";
    case eMergeColorBurn: // "darken B towards A";
    case eMergeColorDodge: // "brighten B towards A";
    case eMergeConjointOver: // "A + B(1-a/b), A if a > b";
    case eMergeCopy: // "A (a.k.a. src)";
    case eMergeDifference: // "abs(A-B) (a.k.a. absminus)";
    case eMergeDisjointOver: // "A+B(1-a)/b, A if a >= 1, A+B if a+b < 1";
    case eMergeDivide: // "A/B, 0 if B <= 0";
    case eMergeFreeze: // "max(0, 1-sqrt(1-A)/B), 0 if B <= 0";
    case eMergeFrom: // "B-A (a.k.a. subtract)";
    case eMergeGeometric: // "2AB/(A+B)";
    case eMergeGrainExtract: // "B - A + 0.5";
    case eMergeGrainMerge: // "B + A - 0.5";
    case eMergeHardLight: // "multiply(2*A, B) if A < 0.5, screen(2*A - 1, B) if A > 0.5";
    case eMergeHue: // "SetLum(SetSat(A, Sat(B)), Lum(B))";
    case eMergeHypot: // "sqrt(A*A+B*B)";
    case eMergeIn: // "Ab (a.k.a. src-in)";
    //case eMergeInterpolated: // "(like average but better and slower)";
    case eMergeLuminosity: // "SetLum(B, Lum(A))";
    case eMergeMask: // "Ba (a.k.a dst-in)";
    case eMergeMax: // "max(A, B) (a.k.a. lighten only)";
    case eMergeMin: // "min(A, B) (a.k.a. darken only)";
    case eMergeMinus: // "A-B";
    case eMergeMultiply: // "AB, A if A < 0 and B < 0";
    case eMergeOut: // "A(1-b) (a.k.a. src-out)";
    case eMergeOverlay: // "multiply(A, 2*B) if B < 0.5, screen(A, 2*B - 1) if B > 0.5";
    case eMergePinLight: // "max(B, 2*A - 1) if A >= 0.5, min(B, 2*A) otherwise";
    case eMergeReflect: // "min(1, A*A / (1 - B)), 1 if B >= 1";
    case eMergeSaturation: // "SetLum(SetSat(B, Sat(A)), Lum(B))";
    case eMergeSoftLight: // "burn-in if A < 0.5, lighten if A > 0.5";
    //default: // do not enable the default case, so that we can catch warnings when adding a new operator

        return false;
    } // switch

    // not reached for a valid operation (the switch above has no default, so that the
    // compiler warns about a new operator): a value outside the enum is a caller bug, e.g. an
    // unchecked cast of a corrupt choice value. Answer "not an identity", the cautious result.
    assert(false);

    return false;
} // isIdentityForBOnly

// is the operator separable for R,G,B components, or do they have to be processed simultaneously?
inline bool
isSeparable(MergingFunctionEnum operation)
{
    switch (operation) {
    case eMergeHue: // "SetLum(SetSat(A, Sat(B)), Lum(B))";
    case eMergeSaturation: // "SetLum(SetSat(B, Sat(A)), Lum(B))";
    case eMergeColor: // "SetLum(A, Lum(B))";
    case eMergeLuminosity: // "SetLum(B, Lum(A))";

        return false;

    case eMergeATop: //"Ab + B(1 - a) (a.k.a. src-atop)";
    case eMergeAverage: // "(A + B) / 2";
    case eMergeColorBurn: // "darken B towards A";
    case eMergeColorDodge: // "brighten B towards A";
    case eMergeConjointOver: // "A + B(1-a/b), A if a > b";
    case eMergeCopy: // "A (a.k.a. src)";
    case eMergeDifference: // "abs(A-B) (a.k.a. absminus)";
    case eMergeDisjointOver: // "A+B(1-a)/b, A if a >= 1, A+B if a+b < 1";
    case eMergeDivide: // "A/B, 0 if B <= 0";
    case eMergeExclusion: //"A+B-2AB";
    case eMergeFreeze: // "max(0, 1-sqrt(1-A)/B), 0 if B <= 0";
    case eMergeFrom: // "B-A (a.k.a. subtract)";
    case eMergeGeometric: // "2AB/(A+B)";
    case eMergeGrainExtract: // "B - A + 0.5";
    case eMergeGrainMerge: // "B + A - 0.5";
    case eMergeHardLight: // "multiply(2*A, B) if A < 0.5, screen(2*A - 1, B) if A > 0.5";
    case eMergeHypot: // "sqrt(A*A+B*B)";
    case eMergeIn: // "Ab (a.k.a. src-in)";
    case eMergeMask: // "Ba (a.k.a dst-in)";
    case eMergeMatte: //"Aa + B(1-a) (unpremultiplied over)";
    case eMergeMax: // "max(A, B) (a.k.a. lighten only)";
    case eMergeMin: // "min(A, B) (a.k.a. darken only)";
    case eMergeMinus: // "A-B";
    case eMergeMultiply: // "AB, A if A < 0 and B < 0";
    case eMergeOut: // "A(1-b) (a.k.a. src-out)";
    case eMergeOver: //"A+B(1-a) (a.k.a. src-over)";
    case eMergeOverlay: // "multiply(A, 2*B) if B < 0.5, screen(A, 2*B - 1) if B > 0.5";
    case eMergePinLight: // "max(B, 2*A - 1) if A >= 0.5, min(B, 2*A) otherwise";
    case eMergePlus: //"A+B (a.k.a. add)";
    case eMergeReflect: // "min(1, A*A / (1 - B)), 1 if B >= 1";
    case eMergeScreen: //"A+B-AB if A or B <= 1, otherwise max(A, B)";
    case eMergeSoftLight: // "burn-in if A < 0.5, lighten if A > 0.5";
    case eMergeStencil: //"B(1-a) (a.k.a. dst-out)";
    case eMergeUnder: //"A(1-b)+B (a.k.a. dst-over)";
    case eMergeXOR: //"A(1-b)+B(1-a)";
    //default: // do not enable the default case, so that we can catch warnings when adding a new operator

        return true;
    } // switch

    // not reached for a valid operation (see isIdentityForBOnly). Answer "separable": mergePixel()
    // then reaches the per-channel switch, whose default gives 0, not the HSL one, which has none.
    assert(false);

    return true;
} // isSeparable

inline std::string
getOperationString(MergingFunctionEnum operation)
{
    switch (operation) {
    case eMergeATop:

        return "atop";

    case eMergeAverage:

        return "average";

    case eMergeColor:

        return "color";

    case eMergeColorBurn:

        return "color-burn";

    case eMergeColorDodge:

        return "color-dodge";

    case eMergeConjointOver:

        return "conjoint-over";

    case eMergeCopy:

        return "copy";

    case eMergeDifference:

        return "difference";

    case eMergeDisjointOver:

        return "disjoint-over";

    case eMergeDivide:

        return "divide";

    case eMergeExclusion:

        return "exclusion";

    case eMergeFreeze:

        return "freeze";

    case eMergeFrom:

        return "from";

    case eMergeGeometric:

        return "geometric";

    case eMergeGrainExtract:

        return "grain-extract";

    case eMergeGrainMerge:

        return "grain-merge";

    case eMergeHardLight:

        return "hard-light";

    case eMergeHue:

        return "hue";

    case eMergeHypot:

        return "hypot";

    case eMergeIn:

        return "in";

    //case eMergeInterpolated:
    //    return "interpolated";

    case eMergeLuminosity:

        return "luminosity";

    case eMergeMask:

        return "mask";

    case eMergeMatte:

        return "matte";

    case eMergeMax:

        return "max";

    case eMergeMin:

        return "min";

    case eMergeMinus:

        return "minus";

    case eMergeMultiply:

        return "multiply";

    case eMergeOut:

        return "out";

    case eMergeOver:

        return "over";

    case eMergeOverlay:

        return "overlay";

    case eMergePinLight:

        return "pinlight";

    case eMergePlus:

        return "plus";

    case eMergeReflect:

        return "reflect";

    case eMergeSaturation:

        return "saturation";

    case eMergeScreen:

        return "screen";

    case eMergeSoftLight:

        return "soft-light";

    case eMergeStencil:

        return "stencil";

    case eMergeUnder:

        return "under";

    case eMergeXOR:

        return "xor";
    } // switch

    return "unknown";
} // getOperationString

inline std::string
getOperationDescription(MergingFunctionEnum operation)
{
    switch (operation) {
    case eMergeATop:

        return "Ab + B(1 - a) (a.k.a. src-atop)";

    case eMergeAverage:

        return "(A + B) / 2";

    case eMergeColor:

        return "SetLum(A, Lum(B))";

    case eMergeColorBurn:

        return "darken B towards A";

    case eMergeColorDodge:

        return "brighten B towards A";

    case eMergeConjointOver:

        return "A + B(1-a/b), A if a > b";

    case eMergeCopy:

        return "A (a.k.a. src)";

    case eMergeDifference:

        return "abs(A-B) (a.k.a. absminus)";

    case eMergeDisjointOver:

        return "A+B(1-a)/b, A if a >= 1, A+B if a+b < 1";

    case eMergeDivide:

        return "A/B, 0 if B <= 0";

    case eMergeExclusion:

        return "A+B-2AB";

    case eMergeFreeze:

        return "max(0, 1-sqrt(1-A)/B), 0 if B <= 0";

    case eMergeFrom:

        return "B-A (a.k.a. subtract)";

    case eMergeGeometric:

        return "2AB/(A+B)";

    case eMergeGrainExtract:

        return "B - A + 0.5";

    case eMergeGrainMerge:

        return "B + A - 0.5";

    case eMergeHardLight:

        return "multiply(2*A, B) if A < 0.5, screen(2*A - 1, B) if A > 0.5";

    case eMergeHue:

        return "SetLum(SetSat(A, Sat(B)), Lum(B))";

    case eMergeHypot:

        return "sqrt(A*A+B*B)";

    case eMergeIn:

        return "Ab (a.k.a. src-in)";

    //case eMergeInterpolated:
    //    return "(like average but better and slower)";

    case eMergeLuminosity:

        return "SetLum(B, Lum(A))";

    case eMergeMask:

        return "Ba (a.k.a dst-in)";

    case eMergeMatte:

        return "Aa + B(1-a) (unpremultiplied over)";

    case eMergeMax:

        return "max(A, B) (a.k.a. lighten only)";

    case eMergeMin:

        return "min(A, B) (a.k.a. darken only)";

    case eMergeMinus:

        return "A-B";

    case eMergeMultiply:

        return "AB, A if A < 0 and B < 0";

    case eMergeOut:

        return "A(1-b) (a.k.a. src-out)";

    case eMergeOver:

        return "A+B(1-a) (a.k.a. src-over)";

    case eMergeOverlay:

        return "multiply(A, 2*B) if B < 0.5, screen(A, 2*B - 1) if B > 0.5";

    case eMergePinLight:

        return "max(B, 2*A - 1) if A >= 0.5, min(B, 2*A) otherwise";

    case eMergePlus:

        return "A+B (a.k.a. add)";

    case eMergeReflect:

        return "min(1, A*A / (1 - B)), 1 if B >= 1";

    case eMergeSaturation:

        return "SetLum(SetSat(B, Sat(A)), Lum(B))";

    case eMergeScreen:

        return "A+B-AB if A or B <= 1, otherwise max(A, B)";

    case eMergeSoftLight:

        return "burn-in if A < 0.5, lighten if A > 0.5";

    case eMergeStencil:

        return "B(1-a) (a.k.a. dst-out)";

    case eMergeUnder:

        return "A(1-b)+B (a.k.a. dst-over)";

    case eMergeXOR:

        return "A(1-b)+B(1-a)";
    } // switch

    return "unknown";
} // getOperationDescription

inline std::string
getOperationHelp(MergingFunctionEnum operation, bool markdown)
{
    if (!markdown) {
        return getOperationString(operation) + ": " + getOperationDescription(operation);
    }
    std::string escaped = getOperationString(operation) + ": ";
    std::string plain = getOperationDescription(operation);
    // the following chars must be backslash-escaped in markdown:
    // \    backslash
    // `    backtick
    // *    asterisk
    // _    underscore
    // {}   curly braces
    // []   square brackets
    // ()   parentheses
    // #    hash mark
    // +    plus sign
    // -    minus sign (hyphen)
    // .    dot
    // !    exclamation mark
    for (unsigned i = 0; i < plain.size(); ++i) {
        if (plain[i] == '\\' ||
            plain[i] == '`' ||
            plain[i] == '*' ||
            plain[i] == '_' ||
            plain[i] == '{' ||
            plain[i] == '}' ||
            plain[i] == '[' ||
            plain[i] == ']' ||
            plain[i] == '(' ||
            plain[i] == ')' ||
            plain[i] == '#' ||
            plain[i] == '+' ||
            plain[i] == '-' ||
            plain[i] == '.' ||
            plain[i] == '!') {
            escaped += '\\';
        }
        escaped += plain[i];
    }
    return escaped;
}

inline std::string
getOperationGroupString(MergingFunctionEnum operation)
{
    switch (operation) {
    // Porter Duff Compositing Operators
    // missing: clear
    case eMergeCopy:     // src
    // missing: dst
    case eMergeOver:     // src-over
    case eMergeUnder:     // dst-over
    case eMergeIn:     // src-in
    case eMergeMask:     // dst-in
    case eMergeOut:     // src-out
    case eMergeStencil:     // dst-out
    case eMergeATop:     // src-atop
    case eMergeXOR:     // xor
        return "Operator";

    // Blend modes, see https://en.wikipedia.org/wiki/Blend_modes

    // Multiply and screen
    case eMergeMultiply:
    case eMergeScreen:
    case eMergeOverlay:
    case eMergeHardLight:
    case eMergeSoftLight:

        return "Multiply and Screen";

    // Dodge and burn
    case eMergeColorDodge:
    case eMergeColorBurn:
    case eMergePinLight:
    //case eMergeDifference:
    case eMergeExclusion:

        //case eMergeDivide:
        return "Dodge and Burn";

    // Simple arithmetic blend modes
    case eMergeDivide:
    case eMergePlus:
    case eMergeFrom:
    case eMergeMinus:
    case eMergeDifference:
    case eMergeMin:
    case eMergeMax:

        return "Arithmetic";

    // Hue, saturation, luminosity
    case eMergeHue:
    case eMergeSaturation:
    case eMergeColor:
    case eMergeLuminosity:

        return "HSL";

    case eMergeAverage:
    case eMergeConjointOver:
    case eMergeDisjointOver:
    case eMergeFreeze:
    case eMergeGeometric:
    case eMergeGrainExtract:
    case eMergeGrainMerge:
    case eMergeHypot:
    //case eMergeInterpolated:
    case eMergeMatte:
    case eMergeReflect:

        return "Other";
    } // switch

    return "unknown";
} // getOperationGroupString

// https://www.w3.org/TR/compositing-1/#porterduffcompositingoperators_src
// no guard: not in mergeScansInputs()
template <typename PIX>
PIX
copyFunc(PIX A,
         PIX /*B*/)
{
    return A;
}

/**
 * @brief An input (alpha or colour) made finite: for a floating-point PIX, +-inf gives +-FLT_MAX.
 * Only comparisons: a NaN falls through, and every finite input is unchanged. Integer PIX are
 * unchanged. The operators below no longer use it (they keep an infinite input and guard their own
 * NaNs, see MergeLimit), except the HSL modes in mergePixel, whose formulas need finite values.
 **/
template <typename PIX>
inline PIX
mergeFiniteInput(PIX v)
{
    if constexpr (std::numeric_limits<PIX>::is_integer) {
        return v;
    } else {
        return clampBeyondFloatRange<PIX>(v);
    }
}

/**
 * @brief The limit of a merge formula on infinite inputs, for the operators whose own computation
 * would make a NaN (inf - inf, inf * 0, inf / inf): an infinite value is a valid input, which the
 * operators keep, and the NaN is theirs to guard. Every infinite input is taken as the same huge
 * value +-M, and the result is the limit of the formula as M grows: two infinities of the same
 * weight cancel (leaving the rest of the formula), otherwise the larger weight wins; inf * 0 is 0;
 * inf / inf is the ratio of the signs. A value is a Laurent polynomial in M of degree -1 to 2
 * (at most two infinite factors, and one division by an infinite alpha), whose coefficients are
 * computed in double: the result is the limit up to the double rounding of the finite values.
 * Only used where the formula, computed as before, gave a NaN from inputs that are not NaN, so
 * every other result, finite or infinite, is unchanged.
 **/
class MergeLimit
{
public:
    MergeLimit(double v) // implicit, so that the formulas read as they do on doubles
        : _c()
    {
        assert( !std::isnan(v) ); // a NaN coefficient would read as an infinite degree
        if ( std::isinf(v) ) {
            _c[kZero + 1] = (v > 0.) ? 1. : -1.;
        } else {
            _c[kZero] = v;
        }
    }

    friend MergeLimit operator+(MergeLimit x,
                                const MergeLimit& y)
    {
        for (int i = 0; i < kSize; ++i) {
            x._c[i] += y._c[i];
        }

        return x;
    }

    friend MergeLimit operator-(MergeLimit x,
                                const MergeLimit& y)
    {
        for (int i = 0; i < kSize; ++i) {
            x._c[i] -= y._c[i];
        }

        return x;
    }

    friend MergeLimit operator*(const MergeLimit& x,
                                const MergeLimit& y)
    {
        MergeLimit r(0.);
        for (int i = 0; i < kSize; ++i) {
            for (int j = 0; j < kSize; ++j) {
                const int k = i + j - kZero; // the degree of the product, offset by kZero
                if ( (0 <= k) && (k < kSize) ) {
                    r._c[k] += x._c[i] * y._c[j];
                } else {
                    // beyond degree 2 the formulas have no term; below -1 a term vanishes
                    assert( (k < 0) || (x._c[i] * y._c[j] == 0.) );
                }
            }
        }

        return r;
    }

    // division by a constant or by an infinite input, d M^k (the only divisors in the formulas)
    friend MergeLimit operator/(const MergeLimit& x,
                                const MergeLimit& y)
    {
        int k = kSize - 1;
        while ( (k > 0) && (y._c[k] == 0.) ) {
            --k;
        }
        const double d = y._c[k];
        assert(d != 0.);
        MergeLimit r(0.);
        for (int i = 0; i < kSize; ++i) {
            const int j = i - (k - kZero);
            assert( (i == k) || (y._c[i] == 0.) );
            if ( (0 <= j) && (j < kSize) ) {
                r._c[j] = x._c[i] / d;
            }
        }

        return r;
    }

    // x < y: the limit of x - y is negative, so that std::max and OFX::luminance (its Maximum) work on a MergeLimit.
    // It orders by the limit with the weights of M (M < 2 M), whereas mergeLimitValue(x) < mergeLimitValue(y)
    // compares the values, where M and 2 M are both +inf: a formula uses one or the other, not both.
    // Precondition: no NaN coefficient (a strict weak ordering only then). The coefficients are finite for inputs
    // in the float range, as the operators' are; only double inputs near DBL_MAX could overflow them (inf - inf).
    friend bool operator<(const MergeLimit& x,
                          const MergeLimit& y)
    {
        const MergeLimit d = x - y;
        for (int i = 0; i < kSize; ++i) {
            assert( !std::isnan(d._c[i]) );
        }

        return d.value() < 0.;
    }

    // the limit: +-inf if a positive degree remains, else the constant term (negative degrees vanish)
    double value() const
    {
        for (int i = kSize - 1; i > kZero; --i) {
            if (_c[i] != 0.) {
                return (_c[i] > 0.) ? HUGE_VAL : -HUGE_VAL;
            }
        }

        return _c[kZero];
    }

private:
    static constexpr int kZero = 1; // _c[kZero + n] is the coefficient of M^n
    static constexpr int kSize = 4;
    double _c[kSize];
};

// The value of a formula that computes on T, double or MergeLimit: v itself, or the limit of the MergeLimit.
inline double
mergeLimitValue(double v)
{
    return v;
}

inline double
mergeLimitValue(const MergeLimit& v)
{
    return v.value();
}

// The limit of a matrix row applied to a pixel, m[0] p[0] + ... + m[n-1] p[n-1] (summed in this order), every
// infinite value being the same huge value (MergeLimit): a zero coefficient ignores its channel, opposite infinities
// of the same weight cancel, and otherwise the larger weight wins. For a row whose own sum made a NaN from values that
// are not NaN (mergeMadeNaN).
template <typename T, std::size_t n>
inline double
mergeLimitDot(const T (&m)[n],
              const T (&p)[n])
{
    static_assert(n > 0, "mergeLimitDot: an empty row");
    MergeLimit s = MergeLimit(m[0]) * p[0];
    for (std::size_t i = 1; i < n; ++i) {
        s = s + MergeLimit(m[i]) * p[i];
    }

    return s.value();
}

// Whether the result r of an operator is a NaN made by the operator itself, from inputs that are not NaN
template <typename... T>
inline bool
mergeMadeNaN(double r,
             T... inputs)
{
    return std::isnan(r) && !( std::isnan( (double)inputs ) || ... );
}

/**
 * @brief Convert a double result to PIX. For a floating-point PIX, a value beyond the float
 * range gives +-inf, as IEEE rounding does (roundFromDouble: the conversion is not left to the
 * compiler), e.g. the quotient of a huge colour by a tiny alpha; an infinite result stays
 * infinite and a NaN falls through. Every value in range is converted exactly as before.
 * For an integer PIX, the value is rounded to the nearest integer (halves away from zero, which
 * is up for the non-negative pixel values; it was truncated, a bias of -0.5 level), and a value
 * outside the range of PIX gives the nearest bound: converting it to PIX was undefined behaviour
 * (it wrapped in practice), e.g. an unpremultiplied 8-bit over giving 382. NaN gives the lowest
 * value (comparisons only).
 **/
template <typename PIX>
inline PIX
mergeDoubleToPIX(double v)
{
    if constexpr (std::numeric_limits<PIX>::is_integer) {
        const PIX lo = std::numeric_limits<PIX>::lowest();
        const PIX hi = (std::numeric_limits<PIX>::max)();

        // std::round, not PIX(v + 0.5): v + 0.5 rounds up in double for v just below 0.5
        return (v > lo) ? ( (v < hi) ? PIX( std::round(v) ) : hi ) : lo;
    } else {
        return roundFromDouble<PIX>(v);
    }
}

// r, the result of an operator, or the limit of its formula (limit(), a MergeLimit) if r is a NaN
// that the operator made from inputs that are not NaN. The limit is converted as mergeDoubleToPIX.
template <typename PIX, typename Limit, typename... T>
inline PIX
mergeGuarded(PIX r,
             Limit limit,
             T... inputs)
{
    return mergeMadeNaN( (double)r, inputs... ) ? mergeDoubleToPIX<PIX>( limit().value() ) : r;
}

/**
 * @brief Ordinary values, the fast path of the operators (issue #441). A value is ordinary if it is
 * neither NaN nor infinite and is below kMergeOrdinaryLimit in magnitude. On ordinary inputs, the
 * products and sums of the floating-point formulas (of two inputs, or twice an input) stay far below
 * the float range, so that none of the guards of infinite and huge values (MergeLimit, the double
 * computations near the float range) applies, and each operator is its plain formula: Natron
 * 2.5.0's, computed in float for a float PIX (see mergeUnit). An operator tests whether its inputs
 * are ordinary, branch-free, and only computes the guarded (exact) result if they are not; with
 * ordinaryInputs = true it skips the test, which the caller has made for all its inputs
 * (mergePixel(), mergePixels()), so that a loop over the plain formulas vectorizes. Integer PIX
 * always take the exact computation, which rounds and clamps (mergeDoubleToPIX).
 **/
constexpr float kMergeOrdinaryLimit = 1e18f;

// Whether the values are all ordinary (see kMergeOrdinaryLimit), with & and not && (no branch)
template <typename... T>
inline bool
mergeIsOrdinary(T... values)
{
    return ( ( std::fabs(values) < kMergeOrdinaryLimit ) & ... ); // false for NaN
}

// The bits of the largest magnitude of the n floats v, in one vectorizable scan: a magnitude orders as
// its bits do, +inf is 0x7f800000 and a NaN is above it
inline std::uint32_t
mergeLargestMagnitudeBits(const float* v,
                          std::size_t n)
{
    std::uint32_t largest = 0;
    for (std::size_t i = 0; i < n; ++i) {
        std::uint32_t bits;
        std::memcpy( &bits, &v[i], sizeof bits );
        largest = (std::max)(largest, bits & 0x7fffffffu); // the bits of |v[i]|
    }

    return largest;
}

// Whether the n floats v are all finite (see mergeLargestMagnitudeBits)
inline bool
mergeAreFinite(const float* v,
               std::size_t n)
{
    return mergeLargestMagnitudeBits(v, n) < 0x7f800000u;
}

// Whether the n values v of a floating-point PIX are all ordinary (see kMergeOrdinaryLimit), in one
// vectorizable scan (mergeLargestMagnitudeBits for a float)
template <typename PIX>
inline bool
mergeAreOrdinary(const PIX* v,
                 std::size_t n)
{
    static_assert(!std::numeric_limits<PIX>::is_integer, "mergeAreOrdinary: a floating-point PIX");
    if constexpr ( std::is_same<PIX, float>::value ) {
        std::uint32_t limit;
        std::memcpy( &limit, &kMergeOrdinaryLimit, sizeof limit );

        return mergeLargestMagnitudeBits(v, n) < limit;
    } else {
        bool ordinary = true;
        for (std::size_t i = 0; i < n; ++i) {
            ordinary &= mergeIsOrdinary(v[i]);
        }

        return ordinary;
    }
}

// Whether an operator of PIX computes its plain formula on these inputs: a floating-point PIX whose
// inputs are ordinary, or known to be (ordinaryInputs)
template <typename PIX, bool ordinaryInputs, typename... T>
inline bool
mergeTakesPlainFormula(T... inputs)
{
    if constexpr (std::numeric_limits<PIX>::is_integer) {
        return false;
    } else {
        return ordinaryInputs || mergeIsOrdinary(inputs...);
    }
}

// v, a result of the operator whose formula is f (see mergeFormula), converted as mergeDoubleToPIX, or the
// limit of f (MergeLimit) if it is a NaN made from inputs that are not NaN
template <typename PIX, typename Formula, typename... T>
inline PIX
mergeGuardedFormula(double v,
                    Formula f,
                    T... inputs)
{
    return mergeGuarded<PIX>( mergeDoubleToPIX<PIX>(v), [&] { return f( 1., MergeLimit(inputs)... ); }, inputs... );
}

/**
 * @brief The unit k, the first argument of an operator's formula (see mergeFormula), in which its
 * constants are written (k * maxValue): a float on the plain path of a float PIX, where the formula
 * is then computed in float, within a few ulp of its largest product from the double computation
 * (issue #441); a double elsewhere, which computes as Natron 2.5.0 did, with its double
 * intermediates.
 **/
template <typename PIX>
constexpr auto
mergeUnit()
{
    if constexpr ( std::is_same<PIX, float>::value ) {
        return 1.f;
    } else {
        return 1.;
    }
}

// What mergeFormula() computes where the float formula overflowed (to +-inf, or inf - inf = NaN) from
// finite inputs, i.e. huge ones: nothing (MergeKeepOverflow: the float result stands), the same formula
// on double (MergeHugeInDouble), or a lambda, a double computation that does not cancel there.
struct MergeKeepOverflow {};
struct MergeHugeInDouble {};

/**
 * @brief The result of an operator whose formula is f, a generic lambda on its unit (mergeUnit) and
 * its inputs, computed on PIX, on double for an integer PIX, and on MergeLimit for its limit:
 * - an integer PIX: f on double, rounded and clamped (mergeDoubleToPIX);
 * - ordinary inputs (kMergeOrdinaryLimit): the plain formula, in float for a float PIX, unless
 *   inFloatRange is false (a quotient by an input): then in double, converted as mergeDoubleToPIX;
 * - other inputs: f with the double unit (Natron 2.5.0's computation), or huge where f overflowed
 *   from finite inputs, converted as mergeDoubleToPIX, and where that is a NaN made from inputs that
 *   are not NaN, the limit of f (MergeLimit).
 **/
template <typename PIX, bool ordinaryInputs, bool inFloatRange = true, typename Formula, typename Huge, typename... T>
inline PIX
mergeFormula(Formula f,
             [[maybe_unused]] Huge huge,
             T... inputs)
{
    if constexpr (std::numeric_limits<PIX>::is_integer) {
        return mergeDoubleToPIX<PIX>( f( 1., (double)inputs... ) );
    } else {
        if ( mergeTakesPlainFormula<PIX, ordinaryInputs>(inputs...) ) {
            if constexpr (inFloatRange) {
                return PIX( f(mergeUnit<PIX>(), inputs...) );
            } else {
                return mergeDoubleToPIX<PIX>( f(1., inputs...) );
            }
        }
        double r = f(1., inputs...);
        if constexpr ( !std::is_same<Huge, MergeKeepOverflow>::value ) {
            if ( !std::isfinite(r) && ( std::isfinite( (double)inputs ) && ... ) ) {
                if constexpr ( std::is_same<Huge, MergeHugeInDouble>::value ) {
                    r = f( 1., (double)inputs... );
                } else {
                    r = huge();
                }
            }
        }

        return mergeGuardedFormula<PIX>(r, f, inputs...);
    }
}

// r, the value of an operator's formula, which is plain on ordinary inputs (see mergeFormula) and
// otherwise guarded (mergeGuarded())
template <typename PIX, bool ordinaryInputs, typename Limit, typename... T>
inline PIX
mergeGuardedUnlessOrdinary(PIX r,
                           Limit limit,
                           T... inputs)
{
    return mergeTakesPlainFormula<PIX, ordinaryInputs>(inputs...) ? r : mergeGuarded<PIX>(r, limit, inputs...);
}

// For an integer PIX, the operators compute in double and convert with mergeDoubleToPIX, which
// rounds and clamps: in int, the product of two 16-bit values overflows (undefined behaviour), and
// a sum or difference outside the range of PIX wrapped. On ordinary inputs, the float expressions
// are computed in float (mergeFormula).

// https://www.w3.org/TR/compositing-1/#porterduffcompositingoperators_plus
template <typename PIX, bool ordinaryInputs = false>
PIX
plusFunc(PIX A,
         PIX B)
{
    // also called directly (FrameBlend): opposite infinities cancel
    return mergeFormula<PIX, ordinaryInputs>( [](auto, auto x, auto y) { return x + y; }, MergeKeepOverflow(), A, B );
}

template <typename PIX, bool ordinaryInputs = false>
PIX
averageFunc(PIX A,
            PIX B)
{
    const auto f = [](auto, auto x, auto y) { return (x + y) / 2; };
    if constexpr (std::numeric_limits<PIX>::is_integer) {
        return PIX( f(1, A, B) ); // in int, truncated
    } else {
        // A + B overflows in float for huge finite inputs: then it is computed in double
        return mergeFormula<PIX, ordinaryInputs>( f, MergeHugeInDouble(), A, B );
    }
}

/**
 * @brief The alpha a + b - ab of the masked modes. In float, a * b overflows for huge alphas
 * (giving -inf, or inf - inf = NaN if a + b overflows too): only then, and always for an integer
 * PIX, is it computed in double. An infinite alpha gives the limit of the formula where it would
 * make a NaN (MergeLimit: inf * 0 for an alpha of 0, inf - inf), else +-inf. A NaN falls through.
 **/
template <typename PIX, int maxValue, bool ordinaryInputs = false>
inline PIX
mergeAlphaUnion(PIX a,
                PIX b)
{
    return mergeFormula<PIX, ordinaryInputs>(
        [](auto k, auto xa, auto ya) { return xa + ya - xa * ya / (k * maxValue); },
                                              MergeHugeInDouble(), a, b );
}

template <typename PIX, int maxValue, bool ordinaryInputs = false>
PIX
grainExtractFunc(PIX A,
                 PIX B)
{
    return mergeFormula<PIX, ordinaryInputs>(
        [](auto, auto x, auto y) { return y - x + (PIX)maxValue / 2; }, MergeKeepOverflow(), A, B );
}

template <typename PIX, int maxValue, bool ordinaryInputs = false>
PIX
grainMergeFunc(PIX A,
               PIX B)
{
    return mergeFormula<PIX, ordinaryInputs>(
        [](auto, auto x, auto y) { return y + x - (PIX)maxValue / 2; }, MergeKeepOverflow(), A, B );
}

// https://www.w3.org/TR/compositing-1/#blendingdifference
template <typename PIX, bool ordinaryInputs = false>
PIX
differenceFunc(PIX A,
               PIX B)
{
    return mergeGuardedUnlessOrdinary<PIX, ordinaryInputs>(
        std::abs(A - B), [&] { return MergeLimit( std::fabs( ( MergeLimit(A) - B ).value() ) ); }, A, B );
}

template <typename PIX, bool ordinaryInputs = false>
PIX
divideFunc(PIX A,
           PIX B)
{
    if (B <= 0) {
        return 0;
    }

    // the float quotient is the double one rounded to float (+-inf beyond the float range), and an
    // integer quotient is computed in double; inf / inf is the ratio of the signs (MergeLimit)
    return mergeFormula<PIX, ordinaryInputs>( [](auto, auto x, auto y) { return x / y; }, MergeKeepOverflow(), A, B );
}

// https://www.w3.org/TR/compositing-1/#blendingexclusion
template <typename PIX, int maxValue, bool ordinaryInputs = false>
PIX
exclusionFunc(PIX A,
              PIX B)
{
    // in float, A + B, 2 * A or 2 * A * B overflows for huge finite inputs (giving +-inf, or NaN for
    // A = FLT_MAX, B = 0: inf * 0): then it is computed in double
    return mergeFormula<PIX, ordinaryInputs>( [](auto k, auto x, auto y) { return x + y - 2 * x * y / (k * maxValue); },
                                              MergeHugeInDouble(), A, B );
}

template <typename PIX, bool ordinaryInputs = false>
PIX
fromFunc(PIX A,
         PIX B)
{
    return mergeFormula<PIX, ordinaryInputs>( [](auto, auto x, auto y) { return y - x; }, MergeKeepOverflow(), A, B );
}

template <typename PIX, bool ordinaryInputs = false>
PIX
geometricFunc(PIX A,
              PIX B)
{
    const double sum = (double)A + (double)B;

    if (sum == 0) {
        return 0;
    }
    // In float, 2 * A or 2 * A * B overflows for huge finite inputs (inf * 0 for B = 0): then it is
    // computed in double (an integer PIX always is). With the double unit, the sum is exact (as
    // above); in float (the plain path, mergeUnit), the quotient overflows to +-inf where the double
    // one leaves the float range. Where 2 A B is subnormal in float (tiny inputs of opposite signs,
    // whose sum cancels), the float quotient keeps fewer digits; master's 2 A B is a float product too.
    const auto f = [](auto k, auto x, auto y) { return 2 * x * y / (k * x + k * y); };
    if constexpr (std::numeric_limits<PIX>::is_integer) {
        return mergeDoubleToPIX<PIX>( f( 1., (double)A, (double)B ) );
    } else {
        if ( mergeTakesPlainFormula<PIX, ordinaryInputs>(A, B) ) {
            return PIX( f(mergeUnit<PIX>(), A, B) );
        }
        const double v = f(1., A, B);
        // the limit where the formula makes a NaN from an infinite input: 2 B for an infinite A (and
        // 2 A for an infinite B), A for two equal infinities, 0 for opposite ones (their sum is then
        // 0, as above)
        const auto limit = [&] {
            if ( std::isinf( (double)A ) && std::isinf( (double)B ) ) {
                return MergeLimit( ( (A > 0) == (B > 0) ) ? (double)A : 0. );
            }

            return MergeLimit( 2. * ( std::isinf( (double)A ) ? (double)B : (double)A ) );
        };
        const bool huge = !std::isfinite(v) && std::isfinite( (double)A ) && std::isfinite( (double)B );

        return mergeGuarded<PIX>( mergeDoubleToPIX<PIX>( huge ? f( 1., (double)A, (double)B ) : v ),
                                  limit, A, B );
    }
}

// https://www.w3.org/TR/compositing-1/#blendingmultiply
template <typename PIX, int maxValue, bool ordinaryInputs = false>
PIX
multiplyFunc(PIX A,
             PIX B)
{
    // also called directly (FrameBlend): inf * 0 is 0
    if ( (A < 0) && (B < 0) ) {
        return A;
    }

    return mergeFormula<PIX, ordinaryInputs>(
        [](auto k, auto x, auto y) { return x * y / (k * maxValue); }, MergeKeepOverflow(), A, B );
}

// https://www.w3.org/TR/compositing-1/#blendingscreen
template <typename PIX, int maxValue, bool ordinaryInputs = false>
PIX
screenFunc(PIX A,
           PIX B)
{
    // In float, A * B overflows for huge finite inputs, although A + B - A B may be in range
    // (screen(2, -3.4e38) = 3.4e38): then it is computed in double, as X (1 - Y) + Y with X the
    // input of larger magnitude, which does not cancel there.
    const auto huge = [&] {
        const bool aLarger = std::fabs( (double)A ) >= std::fabs( (double)B );
        const double X = aLarger ? A : B;
        const double Y = aLarger ? B : A;

        return X * (1. - Y / maxValue) + Y;
    };

    if ( (A <= maxValue) || (B <= maxValue) ) {
        return mergeFormula<PIX, ordinaryInputs>(
            [](auto k, auto x, auto y) { return x + y - x * y / (k * maxValue); }, huge, A, B );
    }
    if constexpr ( ordinaryInputs && std::is_floating_point<PIX>::value ) {
        // A NaN input gives a NaN, which the output check (mergeChecksOutputs()) recomputes: vectorized, the
        // test above may not see a signaling NaN (Apple clang -O2, arm64, took this branch and returned the other
        // input). (A + B) * 0 is 0 unless an input is not finite or A + B overflows, which the check recomputes too.
        // (Testing !(A > maxValue && B > maxValue) instead, so that a NaN takes the formula, is slower.)
        return (std::max)(A, B) + (A + B) * 0;
    }

    return (std::max)(A, B);
}

// https://www.w3.org/TR/compositing-1/#valdef-blend-mode-hard-light
template <typename PIX, int maxValue, bool ordinaryInputs = false>
PIX
hardLightFunc(PIX A,
              PIX B)
{
    // In float, 2 * A overflows for a huge finite A (|A| >= FLT_MAX / 2): only then (tested on the
    // exact double, as in exclusionFunc) are multiply and screen computed in double, with their own
    // guards; otherwise the original expressions are used, so every finite result is unchanged. An
    // infinite A gives 2 * A = +-inf, an infinite input of multiply and screen, which guard it, and a
    // NaN falls through them. Twice an ordinary input is still small enough for their plain formulas.
    const double A2 = 2. * (double)A; // exact
    if ( ordinaryInputs || !std::isfinite(A2) || (std::fabs(A2) < kOfxsFloatOverflow) ) {
        if ( 2 * A < maxValue ) {
            return multiplyFunc<PIX, maxValue, ordinaryInputs>(2 * A, B);
        } else {
            return screenFunc<PIX, maxValue, ordinaryInputs>(2 * A - maxValue, B);
        }
    }
    if (A2 < maxValue) {
        // multiply: B (finite or not) times a finite A2 != 0 is never a NaN
        return (B < 0) ? mergeDoubleToPIX<PIX>(A2) : mergeDoubleToPIX<PIX>(A2 * B / maxValue);
    }
    const double S = A2 - maxValue; // a finite S > maxValue: screen's formula, as B <= maxValue or not
    if (B <= maxValue) {
        // as X (1 - Y) + Y in screenFunc, with X = S: S + B - S B cancels (hardLight(3.4e38, 1) = 1)
        return mergeGuarded<PIX>( mergeDoubleToPIX<PIX>( S * (1. - B / (double)maxValue) + B ),
                                  [&] { return MergeLimit(S) + B - MergeLimit(S) * B / (double)maxValue; }, B );
    }

    return mergeDoubleToPIX<PIX>( (std::max)(S, (double)B) );
}

template <typename PIX, int maxValue>
PIX softLightFormula(double An, double Bn);

// https://www.w3.org/TR/compositing-1/#blendingsoftlight
template <typename PIX, int maxValue, bool ordinaryInputs = false>
PIX
softLightFunc(PIX A,
              PIX B)
{
    const double An = A / (double)maxValue;
    const double Bn = B / (double)maxValue;
    // The limit where the formula makes a NaN (each infinity as the same huge M, see MergeLimit):
    // for an infinite A and a finite B, the factor of 2 An - 1 is then 0, and the result is B; for
    // an infinite B, the term of highest degree in M wins: +inf where 2 An < 1 (B at An = 0.5); for
    // An > 0.5, -inf for B = -inf, and for B = +inf, Bn + (2 An - 1) (sqrt(Bn) - Bn) is
    // M (2 - 2 An): +inf up to An = 1, -inf beyond.
    const auto limit = [&] {
        if ( !std::isinf(Bn) ) {
            return MergeLimit(B);
        }
        if (2 * An <= 1) {
            return MergeLimit( (2 * An < 1) ? HUGE_VAL : Bn );
        }

        return MergeLimit( ( (Bn < 0) || (An > 1) ) ? -HUGE_VAL : HUGE_VAL );
    };

    return mergeGuardedUnlessOrdinary<PIX, ordinaryInputs>(softLightFormula<PIX, maxValue>(An, Bn), limit, A, B);
}

template <typename PIX, int maxValue>
PIX
softLightFormula(double An,
                 double Bn)
{
    // Formula from SVG Compositing (2015): https://www.w3.org/TR/compositing-1/#blendingsoftlight
    // Formula from SVG Compositing (2009): https://www.w3.org/TR/2009/WD-SVGCompositing-20090430/
    // Wrong formula, from SVG 1.2 (2004): https://www.w3.org/TR/2004/WD-SVG12-20041027/rendering.html
    // The three cases are computed and one is selected, then converted once, so that the compiler needs no
    // branch (issue #441); the square root's argument is clamped to 0, where the case is not selected (and
    // sqrt sets no errno), so that NaN still gives NaN.
    const double burn = Bn - (1 - 2 * An) * Bn * (1 - Bn); // 2 An <= 1
    // SVG Compositing 2009 version, for 4 Bn <= 1:
    //   Bn + (2 * An - 1) * (4 * Bn * (4 * Bn + 1) * (Bn - 1) + 7 * Bn)
    // SVG Compositing 2015 version (strictly equal to the SVG 2009 version, less multiplications):
    const double darkLighten = Bn + (2 * An - 1) * ( ( (16 * Bn - 12) * Bn + 4 ) * Bn - Bn );
    // Proof (enter the following code in https://sagecell.sagemath.org):
    /*
      Bn = PolynomialRing(RationalField(), 'Bn').gen()
      f = 4 * Bn * (4 * Bn + 1) * (Bn - 1) + 7 * Bn
      print(f.factor())
      g = ((16 * Bn - 12) * Bn + 4) * Bn - Bn
      print(g.factor())
      print(f-g)
     */
    const double lighten = Bn + (2 * An - 1) * ( std::sqrt( (std::max)(Bn, 0.) ) - Bn ); // 4 Bn > 1

    return mergeDoubleToPIX<PIX>( maxValue * ( (2 * An <= 1) ? burn : ( (4 * Bn <= 1) ? darkLighten : lighten ) ) );
}

template <typename PIX, bool ordinaryInputs = false>
PIX
hypotFunc(PIX A,
          PIX B)
{
    if constexpr (std::numeric_limits<PIX>::is_integer) {
        return mergeDoubleToPIX<PIX>( std::sqrt( (double)A * (double)A + (double)B * (double)B ) );
    } else {
        // In float, A * A + B * B overflows for huge finite inputs, although the result may be in
        // range (hypot(0, -1e38) = 1e38): only then is it computed in double; otherwise the
        // original expression is used, so every finite result is unchanged.
        const PIX s = A * A + B * B;
        if ( !mergeTakesPlainFormula<PIX, ordinaryInputs>(A, B) && std::isinf(s) && !std::isinf(A) && !std::isinf(B) ) {
            return mergeDoubleToPIX<PIX>( std::sqrt( (double)A * (double)A + (double)B * (double)B ) );
        }

        return std::sqrt(s); // correctly rounded: the double square root rounded to PIX
    }
}

template <typename PIX, bool ordinaryInputs = false>
PIX
minusFunc(PIX A,
          PIX B)
{
    return mergeFormula<PIX, ordinaryInputs>( [](auto, auto x, auto y) { return x - y; }, MergeKeepOverflow(), A, B );
}

// https://www.w3.org/TR/compositing-1/#blendingdarken
// no guard: not in mergeScansInputs()
template <typename PIX>
PIX
darkenFunc(PIX A,
           PIX B)
{
    return (std::min)(A, B);
}

// https://www.w3.org/TR/compositing-1/#blendinglighten
// no guard: not in mergeScansInputs()
template <typename PIX>
PIX
lightenFunc(PIX A,
            PIX B)
{
    return (std::max)(A, B);
}

// https://www.w3.org/TR/compositing-1/#blendingoverlay
template <typename PIX, int maxValue, bool ordinaryInputs = false>
PIX
overlayFunc(PIX A,
            PIX B)
{
    return hardLightFunc<PIX, maxValue, ordinaryInputs>(B, A);
}

// https://www.w3.org/TR/compositing-1/#blendingcolordodge
template <typename PIX, int maxValue, bool ordinaryInputs = false>
PIX
colorDodgeFunc(PIX A,
               PIX B)
{
    if (A >= maxValue) {
        return A;
    } else if ( !mergeTakesPlainFormula<PIX, ordinaryInputs>(A, B)
                && std::isinf( (double)A ) && std::isinf( (double)B ) ) {
        // A = -inf: B / (maxValue - A) is inf / inf (a NaN, which min() then hid as 1), whose limit
        // is the sign of B (MergeLimit)
        return mergeDoubleToPIX<PIX>( maxValue * std::copysign(1., (double)B) );
    }
    // in float on the plain path (mergeUnit), as the result is at most maxValue and the quotient doesn't cancel
    const auto f = [](auto k, auto x, auto y) { return maxValue * (std::min)( k, y / (k * maxValue - k * x) ); };

    return mergeTakesPlainFormula<PIX, ordinaryInputs>(A, B)
           ? PIX( f(mergeUnit<PIX>(), A, B) )
           : mergeDoubleToPIX<PIX>( f(1., A, B) );
}

// https://www.w3.org/TR/compositing-1/#blendingcolorburn
template <typename PIX, int maxValue, bool ordinaryInputs = false>
PIX
colorBurnFunc(PIX A,
              PIX B)
{
    if (A <= 0) {
        return A;
    } else if ( !mergeTakesPlainFormula<PIX, ordinaryInputs>(A, B)
                && std::isinf( (double)A ) && std::isinf( (double)B ) ) {
        // A = +inf: (maxValue - B) / A is inf / inf (a NaN, which min() then hid as 1), whose limit
        // is minus the sign of B (MergeLimit): 2 maxValue for B = +inf, 0 for B = -inf
        return mergeDoubleToPIX<PIX>( maxValue * ( 1. + std::copysign(1., (double)B) ) );
    } else {
        // in float on the plain path (mergeUnit): within about 1 ulp of its largest term
        const auto f = [](auto k, auto x, auto y) {
            return maxValue * ( k - (std::min)( k, (k * maxValue - y) / x ) );
        };

        return mergeTakesPlainFormula<PIX, ordinaryInputs>(A, B)
               ? PIX( f(mergeUnit<PIX>(), A, B) )
               : mergeDoubleToPIX<PIX>( f(1., A, B) );
    }
}

// no guard: not in mergeScansInputs()
template <typename PIX, int maxValue>
PIX
pinLightFunc(PIX A,
             PIX B)
{
    PIX max2 = PIX( (double)maxValue / 2. );

    if constexpr (std::numeric_limits<PIX>::is_integer) {
        // (A - max2) * 2 and A * 2 are int (std::max of PIX and int did not compile): computed in
        // double and converted by mergeDoubleToPIX, which clamps to the range of PIX
        return mergeDoubleToPIX<PIX>( A >= max2 ? (std::max)( (double)B, ( (double)A - max2 ) * 2. )
                                      : (std::min)( (double)B, (double)A * 2. ) );
    } else {
        return A >= max2 ? (std::max)(B, (A - max2) * 2) : (std::min)(B, A * 2);
    }
}

// no guard: not in mergeScansInputs()
template <typename PIX, int maxValue>
PIX
reflectFunc(PIX A,
            PIX B)
{
    if (B >= maxValue) {
        return maxValue;
    } else {
        if constexpr (std::numeric_limits<PIX>::is_integer) {
            return mergeDoubleToPIX<PIX>( (std::min)( (double)maxValue, (double)A * (double)A / (maxValue - B) ) );
        } else {
            return mergeDoubleToPIX<PIX>( (std::min)( (double)maxValue, A * A / (double)(maxValue - B) ) );
        }
    }
}

template <typename PIX, int maxValue, bool ordinaryInputs = false>
PIX
freezeFunc(PIX A,
           PIX B)
{
    if (B <= 0) {
        return 0;
    } else if ( !mergeTakesPlainFormula<PIX, ordinaryInputs>(A, B)
                && std::isinf( (double)A ) && std::isinf( (double)B ) && (A < 0) ) {
        // B = +inf, A = -inf: sqrt(1 - An) / Bn is inf / inf (a NaN, which max() then hid as 0),
        // whose limit is 0 (MergeLimit: sqrt(M) / M), as for a finite A
        return maxValue;
    } else {
        // in float on the plain path (mergeUnit): within about 1.3 ulp of its largest term
        const auto f = [](auto k, auto x, auto y) {
            return (std::max)( k * 0, maxValue * ( k - std::sqrt( (std::max)( k * 0, k - x / (k * maxValue) ) )
                                                   / ( y / (k * maxValue) ) ) );
        };

        return mergeTakesPlainFormula<PIX, ordinaryInputs>(A, B)
               ? PIX( f(mergeUnit<PIX>(), A, B) )
               : mergeDoubleToPIX<PIX>( f(1., A, B) );
    }
}

// This functions seems wrong. Is it a confusion with cosine interpolation?
// see http://paulbourke.net/miscellaneous/interpolation/
template <typename PIX, int maxValue>
PIX
interpolatedFunc(PIX A,
                 PIX B)
{
    double An = A / (double)maxValue;
    double Bn = B / (double)maxValue;

    return mergeDoubleToPIX<PIX>( maxValue * ( 0.5 - 0.25 * ( std::cos(OFXS_PI * An) - std::cos(OFXS_PI * Bn) ) ) );
}

// https://www.w3.org/TR/compositing-1/#porterduffcompositingoperators_srcatop
template <typename PIX, int maxValue, bool ordinaryInputs = false>
PIX
atopFunc(PIX A,
         PIX B,
         PIX alphaA,
         PIX alphaB)
{
    const auto f = [](auto k, auto x, auto y, auto xa, auto ya) {
        return x * ya / (k * maxValue) + y * (k - xa / (k * maxValue));
    };
    // In float, A * alphaB overflows for huge finite inputs, although the result may be in range
    // (atop(2, -3.4e38, 2, -3.4e38) = -3.4e38): only then (tested on the exact double product) is it
    // computed in double, as (A alphaB - B alphaA) + B, whose products are exact, so that it does not
    // cancel there.
    if ( !mergeTakesPlainFormula<PIX, ordinaryInputs>(A, B, alphaA, alphaB) ) {
        const double p = (double)A * (double)alphaB; // exact
        if ( (std::fabs(p) >= kOfxsFloatOverflow) && !std::isinf(p) ) {
            return mergeGuardedFormula<PIX>( (p - (double)B * (double)alphaA) / maxValue + B, f, A, B, alphaA, alphaB );
        }
    }

    return mergeFormula<PIX, ordinaryInputs>(f, MergeKeepOverflow(), A, B, alphaA, alphaB);
}

template <typename PIX, int maxValue, bool ordinaryInputs = false>
PIX
conjointOverFunc(PIX A,
                 PIX B,
                 PIX alphaA,
                 PIX alphaB)
{
    if (alphaA > alphaB) {
        return A;
    } else if (alphaB <= 0) {
        return plusFunc<PIX, ordinaryInputs>(A, B);
    }

    // a quotient by alphaB, which may be tiny: not always in the float range
    return mergeFormula<PIX, ordinaryInputs, /*inFloatRange*/ false>(
        [](auto k, auto x, auto y, auto xa, auto ya) { return x + y * ( k - (k * xa / ya) ); },
                                                     MergeKeepOverflow(), A, B, alphaA, alphaB );
}

template <typename PIX, int maxValue, bool ordinaryInputs = false>
PIX
disjointOverFunc(PIX A,
                 PIX B,
                 PIX alphaA,
                 PIX alphaB)
{
    // the formulas of the three cases where neither alpha is opaque
    const auto separate = [](auto x, auto y) { return x + y; };
    const auto unweighted = [](auto x, auto y, auto xa) { return x + y * (1 - xa / (double)maxValue); };
    const auto weighted = [](auto x, auto y, auto xa, auto ya) { return x + y * (maxValue - xa) / ya; };
    // where the formula makes a NaN, its limit (MergeLimit), with the case that the limit of
    // alphaA + alphaB picks (0 for opposite infinite alphas)
    const auto limit = [&] {
        const MergeLimit lA(A), lB(B), lAlphaA(alphaA), lAlphaB(alphaB);
        if ( ( lAlphaA + lAlphaB ).value() < maxValue ) {
            return separate(lA, lB);
        } else if (alphaB <= 0) {
            return unweighted(lA, lB, lAlphaA);
        }

        return weighted(lA, lB, lAlphaA, lAlphaB);
    };
    if (alphaA >= maxValue) {
        return A;
    } else if ( (alphaA + alphaB) < maxValue ) {
        if constexpr (std::numeric_limits<PIX>::is_integer) {
            return mergeDoubleToPIX<PIX>( separate( (double)A, (double)B ) );
        } else {
            return mergeGuardedUnlessOrdinary<PIX, ordinaryInputs>(separate(A, B), limit, A, B, alphaA, alphaB);
        }
    } else if (alphaB <= 0) {
        return mergeGuardedUnlessOrdinary<PIX, ordinaryInputs>(
            mergeDoubleToPIX<PIX>( unweighted(A, B, alphaA) ), limit, A, B, alphaA, alphaB);
    }
    // In float, B * (maxValue - alphaA) overflows for huge finite inputs, although the result may be
    // in range: only then (tested on the exact double product), as (A alphaB - B alphaA + B) / alphaB
    // (exact products, so that it does not cancel), and always for an integer PIX (whose
    // quotient was also truncated), is it computed in double; otherwise the original expression is
    // used, so every finite result is unchanged.
    if ( !mergeTakesPlainFormula<PIX, ordinaryInputs>(A, B, alphaA, alphaB) ) {
        const double p = (double)B * (double)(PIX)(maxValue - alphaA); // exact
        if ( std::numeric_limits<PIX>::is_integer || ( (std::fabs(p) >= kOfxsFloatOverflow) && !std::isinf(p) ) ) {
            return mergeGuarded<PIX>(mergeDoubleToPIX<PIX>( ( (double)A * (double)alphaB - (double)B * (double)alphaA + (double)B * maxValue ) / alphaB ),
                                     limit, A, B, alphaA, alphaB);
        }
    }

    return mergeGuardedUnlessOrdinary<PIX, ordinaryInputs>(weighted(A, B, alphaA, alphaB), limit, A, B, alphaA, alphaB);
}

// https://www.w3.org/TR/compositing-1/#porterduffcompositingoperators_srcin
template <typename PIX, int maxValue, bool ordinaryInputs = false>
PIX
inFunc(PIX A,
       PIX /*B*/,
       PIX /*alphaA*/,
       PIX alphaB)
{
    return mergeFormula<PIX, ordinaryInputs>(
        [](auto k, auto x, auto ya) { return x * ya / (k * maxValue); }, MergeKeepOverflow(), A, alphaB );
}

template <typename PIX, int maxValue, bool ordinaryInputs = false>
PIX
matteFunc(PIX A,
          PIX B,
          PIX alphaA,
          PIX /*alphaB*/)
{
    const auto f = [](auto k, auto x, auto y, auto xa) {
        return x * xa / (k * maxValue) + y * (k - xa / (k * maxValue));
    };
    // In float, A * alphaA overflows for huge finite inputs, although the result may be in range
    // (matte(-3.4e38, -3.4e38, -3.4e38) = -3.4e38): only then (tested on the exact double product) is
    // it computed in double, as (A alphaA - B alphaA) + B, whose products are exact, so that it does
    // not cancel there.
    if ( !mergeTakesPlainFormula<PIX, ordinaryInputs>(A, B, alphaA) ) {
        const double p = (double)A * (double)alphaA; // exact
        if ( (std::fabs(p) >= kOfxsFloatOverflow) && !std::isinf(p) ) {
            return mergeGuardedFormula<PIX>( (p - (double)B * (double)alphaA) / maxValue + B, f, A, B, alphaA );
        }
    }

    return mergeFormula<PIX, ordinaryInputs>(f, MergeKeepOverflow(), A, B, alphaA);
}

// https://www.w3.org/TR/compositing-1/#porterduffcompositingoperators_dstin
template <typename PIX, int maxValue, bool ordinaryInputs = false>
PIX
maskFunc(PIX /*A*/,
         PIX B,
         PIX alphaA,
         PIX /*alphaB*/)
{
    return mergeFormula<PIX, ordinaryInputs>(
        [](auto k, auto y, auto xa) { return y * xa / (k * maxValue); }, MergeKeepOverflow(), B, alphaA );
}

// https://www.w3.org/TR/compositing-1/#porterduffcompositingoperators_srcout
template <typename PIX, int maxValue, bool ordinaryInputs = false>
PIX
outFunc(PIX A,
        PIX /*B*/,
        PIX /*alphaA*/,
        PIX alphaB)
{
    return mergeFormula<PIX, ordinaryInputs>(
        [](auto k, auto x, auto ya) { return x * (k - ya / (k * maxValue)); }, MergeKeepOverflow(), A, alphaB );
}

// https://www.w3.org/TR/compositing-1/#porterduffcompositingoperators_srcover
template <typename PIX, int maxValue, bool ordinaryInputs = false>
PIX
overFunc(PIX A,
         PIX B,
         PIX alphaA,
         PIX /*alphaB*/)
{
    // also called directly (Roto, FrameBlend): inf * 0 and inf - inf give their limit (MergeLimit)
    return mergeFormula<PIX, ordinaryInputs>(
        [](auto k, auto x, auto y, auto xa) { return x + y * (1 - xa / (k * maxValue)); },
                                              MergeKeepOverflow(), A, B, alphaA );
}

template <typename PIX, int maxValue, bool ordinaryInputs = false>
PIX
stencilFunc(PIX /*A*/,
            PIX B,
            PIX alphaA,
            PIX /*alphaB*/)
{
    return mergeFormula<PIX, ordinaryInputs>(
        [](auto k, auto y, auto xa) { return y * (1 - xa / (k * maxValue)); }, MergeKeepOverflow(), B, alphaA );
}

// https://www.w3.org/TR/compositing-1/#porterduffcompositingoperators_dstover
template <typename PIX, int maxValue, bool ordinaryInputs = false>
PIX
underFunc(PIX A,
          PIX B,
          PIX /*alphaA*/,
          PIX alphaB)
{
    return mergeFormula<PIX, ordinaryInputs>(
        [](auto k, auto x, auto y, auto ya) { return x * (1 - ya / (k * maxValue)) + y; },
                                              MergeKeepOverflow(), A, B, alphaB );
}

// https://www.w3.org/TR/compositing-1/#porterduffcompositingoperators_xor
template <typename PIX, int maxValue, bool ordinaryInputs = false>
PIX
xorFunc(PIX A,
        PIX B,
        PIX alphaA,
        PIX alphaB)
{
    const auto f = [](auto k, auto x, auto y, auto xa, auto ya) {
        return x * (1 - ya / (k * maxValue)) + y * (1 - xa / (k * maxValue));
    };
    // In double, A (1 - alphaB) + B (1 - alphaA) cancels where a product is beyond the float range,
    // although the result may be in range (xor(1e10, 3.4e38, 1e10, -3.4e38) = 3.4e38): only then
    // (tested on the exact double products) is it computed as A + B - (A alphaB + B alphaA), whose
    // products are exact.
    if ( !mergeTakesPlainFormula<PIX, ordinaryInputs>(A, B, alphaA, alphaB) ) {
        const double p = (double)A * (double)alphaB; // exact
        const double q = (double)B * (double)alphaA; // exact
        if ( ( (std::fabs(p) >= kOfxsFloatOverflow) || (std::fabs(q) >= kOfxsFloatOverflow) ) && !std::isinf(p) && !std::isinf(q) ) {
            return mergeGuardedFormula<PIX>( (double)A + (double)B - (p + q) / maxValue, f, A, B, alphaA, alphaB );
        }
    }

    return mergeFormula<PIX, ordinaryInputs>(f, MergeKeepOverflow(), A, B, alphaA, alphaB);
}

///////////////////////////////////////////////////////////////////////////////
//
// Code from pixman-combine-float.c
#define OFX_PIXMAN_USE_DOUBLE
#ifdef OFX_PIXMAN_USE_DOUBLE
typedef double pixman_float_t;
#define PIXMAN_FLT_MIN DBL_MIN
#else
typedef float pixman_float_t;
#define PIXMAN_FLT_MIN FLT_MIN
#endif

// START
/*
 * Copyright © 2010, 2012 Soren Sandmann Pedersen
 * Copyright © 2010, 2012 Red Hat, Inc.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice (including the next
 * paragraph) shall be included in all copies or substantial portions of the
 * Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
 * DEALINGS IN THE SOFTWARE.
 *
 * Author: Soren Sandmann Pedersen (sandmann@cs.au.dk)
 */
/*
 * PDF nonseperable blend modes are implemented using the following functions
 * to operate in Hsl space, with Cmax, Cmid, Cmin referring to the max, mid
 * and min value of the red, green and blue components.
 *
 * LUM (C) = 0.3 × Cred + 0.59 × Cgreen + 0.11 × Cblue
 *
 * clip_color (C):
 *     l = LUM (C)
 *     min = Cmin
 *     max = Cmax
 *     if n < 0.0
 *         C = l + (((C – l) × l) ⁄ (l – min))
 *     if x > 1.0
 *         C = l + (((C – l) × (1 – l) ) ⁄ (max – l))
 *     return C
 *
 * set_lum (C, l):
 *     d = l – LUM (C)
 *     C += d
 *     return clip_color (C)
 *
 * SAT (C) = CH_MAX (C) - CH_MIN (C)
 *
 * set_sat (C, s):
 *     if Cmax > Cmin
 *         Cmid = ( ( ( Cmid – Cmin ) × s ) ⁄ ( Cmax – Cmin ) )
 *         Cmax = s
 *     else
 *         Cmid = Cmax = 0.0
 *         Cmin = 0.0
 *     return C
 */

/* For premultiplied colors, we need to know what happens when C is
 * multiplied by a real number. LUM and SAT are linear:
 *
 *     LUM (r × C) = r × LUM (C)	SAT (r * C) = r * SAT (C)
 *
 * If we extend clip_color with an extra argument a and change
 *
 *     if x >= 1.0
 *
 * into
 *
 *     if x >= a
 *
 * then clip_color is also linear:
 *
 *     r * clip_color (C, a) = clip_color (r * C, r * a);
 *
 * for positive r.
 *
 * Similarly, we can extend set_lum with an extra argument that is just passed
 * on to clip_color:
 *
 *       r * set_lum (C, l, a)
 *
 *     = r × clip_color (C + l - LUM (C), a)
 *
 *     = clip_color (r * C + r × l - r * LUM (C), r * a)
 *
 *     = set_lum (r * C, r * l, r * a)
 *
 * Finally, set_sat:
 *
 *       r * set_sat (C, s) = set_sat (x * C, r * s)
 *
 * The above holds for all non-zero x, because the x'es in the fraction for
 * C_mid cancel out. Specifically, it holds for x = r:
 *
 *       r * set_sat (C, s) = set_sat (r * C, r * s)
 *
 */
typedef struct
{
    pixman_float_t r;
    pixman_float_t g;
    pixman_float_t b;
} pixman_rgb_t;

/*
 https://cgit.freedesktop.org/pixman/commit/pixman/pixman-combine-float.c?id=4dfda2adfe2eb1130fc27b1da35df778284afd91
 float-combiner.c: Change tests for x == 0.0 tests to - FLT_MIN < x < FLT_MIN

pixman-float-combiner.c currently uses checks like these:

    if (x == 0.0f)
        ...
    else
        ... / x;

to prevent division by 0. In theory this is correct: a division-by-zero
exception is only supposed to happen when the floating point numerator is
exactly equal to a positive or negative zero.

However, in practice, the combination of x87 and gcc optimizations
causes issues. The x87 registers are 80 bits wide, which means the
initial test:

    if (x == 0.0f)

may be false when x is an 80 bit floating point number, but when x is
rounded to a 32 bit single precision number, it becomes equal to
0.0. In principle, gcc should compensate for this quirk of x87, and
there are some options such as -ffloat-store, -fexcess-precision=standard,
and -std=c99 that will make it do so, but these all have a performance
cost. It is also possible to set the FPU to a mode that makes it do
all computation with single or double precision, but that would
require pixman to save the existing mode before doing anything with
floating point and restore it afterwards.

Instead, this patch side-steps the issue by replacing exact checks for
equality with zero with a new macro that checkes whether the value is
between -FLT_MIN and FLT_MIN.

There is extensive reading material about this issue linked off the
infamous gcc bug 323:

    http://gcc.gnu.org/bugzilla/show_bug.cgi?id=323
*/
#define PIXMAN_IS_ZERO(f) (-PIXMAN_FLT_MIN < (f) && (f) < PIXMAN_FLT_MIN)

inline pixman_float_t
channel_min (const pixman_rgb_t *c)
{
    return (std::min)((std::min)(c->r, c->g), c->b);
}

inline pixman_float_t
channel_max (const pixman_rgb_t *c)
{
    return (std::max)((std::max)(c->r, c->g), c->b);
}

inline pixman_float_t
get_lum (const pixman_rgb_t *c)
{
    return c->r * 0.3f + c->g * 0.59f + c->b * 0.11f;
}

inline pixman_float_t
get_sat (const pixman_rgb_t *c)
{
    return channel_max(c) - channel_min(c);
}

inline void
clip_color (pixman_rgb_t *color,
            pixman_float_t a)
{
    pixman_float_t l = get_lum(color);
    pixman_float_t n = channel_min(color);
    pixman_float_t x = channel_max(color);
    pixman_float_t t;

    if (n < 0.0f) {
        t = l - n;
        if ( PIXMAN_IS_ZERO(t) ) {
            color->r = 0.0f;
            color->g = 0.0f;
            color->b = 0.0f;
        } else {
            color->r = l + ( ( (color->r - l) * l ) / t );
            color->g = l + ( ( (color->g - l) * l ) / t );
            color->b = l + ( ( (color->b - l) * l ) / t );
        }
    }
    if (x > a) {
        t = x - l;
        if ( PIXMAN_IS_ZERO(t) ) {
            color->r = a;
            color->g = a;
            color->b = a;
        } else {
            color->r = l + ( ( (color->r - l) * (a - l) / t ) );
            color->g = l + ( ( (color->g - l) * (a - l) / t ) );
            color->b = l + ( ( (color->b - l) * (a - l) / t ) );
        }
    }
}

inline void
set_lum (pixman_rgb_t *color,
         pixman_float_t sa,
         pixman_float_t l)
{
    pixman_float_t d = l - get_lum(color);

    color->r = color->r + d;
    color->g = color->g + d;
    color->b = color->b + d;

    clip_color(color, sa);
}

inline void
set_sat (pixman_rgb_t *src,
         pixman_float_t sat)
{
    pixman_float_t *max, *mid, *min;
    pixman_float_t t;

    if (src->r > src->g) {
        if (src->r > src->b) {
            max = &(src->r);

            if (src->g > src->b) {
                mid = &(src->g);
                min = &(src->b);
            } else {
                mid = &(src->b);
                min = &(src->g);
            }
        } else {
            max = &(src->b);
            mid = &(src->r);
            min = &(src->g);
        }
    } else {
        if (src->r > src->b) {
            max = &(src->g);
            mid = &(src->r);
            min = &(src->b);
        } else {
            min = &(src->r);

            if (src->g > src->b) {
                max = &(src->g);
                mid = &(src->b);
            } else {
                max = &(src->b);
                mid = &(src->g);
            }
        }
    }

    t = *max - *min;

    if ( PIXMAN_IS_ZERO(t) ) {
        *mid = *max = 0.0f;
    } else {
        *mid = ( (*mid - *min) * sat ) / t;
        *max = sat;
    }

    *min = 0.0f;
} // set_sat

/* Hue:
 *
 *       as * ad * B(s/as, d/as)
 *     = as * ad * set_lum (set_sat (s/as, SAT (d/ad)), LUM (d/ad), 1)
 *     = set_lum (set_sat (ad * s, as * SAT (d)), as * LUM (d), as * ad)
 *
 */
inline void
blend_hsl_hue (pixman_rgb_t *res,
               const pixman_rgb_t *dest,
               pixman_float_t da,
               const pixman_rgb_t *src,
               pixman_float_t sa)
{
    res->r = src->r * da;
    res->g = src->g * da;
    res->b = src->b * da;

    set_sat(res, get_sat(dest) * sa);
    set_lum(res, sa * da, get_lum(dest) * sa);
}

/*
 * Saturation
 *
 *     as * ad * B(s/as, d/ad)
 *   = as * ad * set_lum (set_sat (d/ad, SAT (s/as)), LUM (d/ad), 1)
 *   = set_lum (as * ad * set_sat (d/ad, SAT (s/as)),
 *                                       as * LUM (d), as * ad)
 *   = set_lum (set_sat (as * d, ad * SAT (s), as * LUM (d), as * ad))
 */
inline void
blend_hsl_saturation (pixman_rgb_t *res,
                      const pixman_rgb_t *dest,
                      pixman_float_t da,
                      const pixman_rgb_t *src,
                      pixman_float_t sa)
{
    res->r = dest->r * sa;
    res->g = dest->g * sa;
    res->b = dest->b * sa;

    set_sat(res, get_sat(src) * da);
    set_lum(res, sa * da, get_lum(dest) * sa);
}

/*
 * Color
 *
 *     as * ad * B(s/as, d/as)
 *   = as * ad * set_lum (s/as, LUM (d/ad), 1)
 *   = set_lum (s * ad, as * LUM (d), as * ad)
 */
inline void
blend_hsl_color (pixman_rgb_t *res,
                 const pixman_rgb_t *dest,
                 pixman_float_t da,
                 const pixman_rgb_t *src,
                 pixman_float_t sa)
{
    res->r = src->r * da;
    res->g = src->g * da;
    res->b = src->b * da;

    set_lum(res, sa * da, get_lum(dest) * sa);
}

/*
 * Luminosity
 *
 *     as * ad * B(s/as, d/ad)
 *   = as * ad * set_lum (d/ad, LUM (s/as), 1)
 *   = set_lum (as * d, ad * LUM (s), as * ad)
 */
inline void
blend_hsl_luminosity (pixman_rgb_t *res,
                      const pixman_rgb_t *dest,
                      pixman_float_t da,
                      const pixman_rgb_t *src,
                      pixman_float_t sa)
{
    res->r = dest->r * sa;
    res->g = dest->g * sa;
    res->b = dest->b * sa;

    set_lum (res, sa * da, get_lum (src) * da);
}

// END
// Code from pixman-combine-float.c
///////////////////////////////////////////////////////////////////////////////

// Whether mergePixel() and mergePixels() test the inputs of the operator f, so that ordinary inputs skip its guards of
// infinite and huge inputs (see kMergeOrdinaryLimit): all but those whose formula is the same on every input (copy,
// max, min, pin-light, reflect)
constexpr bool
mergeScansInputs(MergingFunctionEnum f)
{
    return (f != eMergeCopy) && (f != eMergeMax) && (f != eMergeMin) && (f != eMergePinLight) && (f != eMergeReflect);
}

// Whether the operator f takes the alphas a and b, or is not separable (the HSL modes): the others are a formula of
// the channel values A and B only, the same on every channel when the alphas are not masked
constexpr bool
mergeTakesAlphas(MergingFunctionEnum f)
{
    switch (f) {
    case eMergeATop: case eMergeColor: case eMergeConjointOver: case eMergeDisjointOver: case eMergeHue: case eMergeIn:
    case eMergeLuminosity: case eMergeMask: case eMergeMatte: case eMergeOut: case eMergeOver: case eMergeSaturation:
    case eMergeStencil: case eMergeUnder: case eMergeXOR:
        return true;
    default:
        return false;
    }
}

// Whether mergePixel() and mergePixels() check the outputs of the operator f on float pixels instead of its inputs
// (mergeScansInputs()): they compute its plain formulas (in float) on every input, and recompute exactly a pixel whose
// output is not finite (an overflow of huge inputs included). An operator is eligible when, in its plain formula, an
// infinite input gives an infinite or NaN result, a huge one either overflows or rounds as the exact formula does, and
// a NaN input reaches the result through every select: sums, differences, products and quotients of A and B (of A and b
// for in, of B and a for mask), whose exact computation in double only guards inf - inf, inf * 0 and the overflows;
// hypot, the square root of such a sum, whose exact path only recomputes in double a float A A + B B that overflows
// (then infinite); soft-light, computed in double on both paths, whose exact path only replaces a NaN that the formula
// made (of infinite inputs) by its limit. Then the plain result, where finite, is the exact one. That was checked bit
// for bit on every combination of special values (zeros, denormals, +-0.5 to 2, values around kMergeOrdinaryLimit, huge
// values up to FLT_MAX, infinities, quiet and signaling NaNs) and on random huge inputs, per pixel and through
// mergePixels(). It is not so for the others (the Porter-Duff operators but in and mask, color-burn, color-dodge,
// freeze, geometric, the HSL modes) and for the alpha of the masked modes (mergeAlphaUnion()): a term such as B (1 - a)
// or a + b - ab stays finite on huge inputs and rounds differently from the exact one, or cancels (1 + 1e18 - 1e18), or
// loses the sign of a zero; they keep the input test. Conjoint-over and disjoint-over would pass, but they are slower
// with the output check (Apple clang).
constexpr bool
mergeChecksOutputs(MergingFunctionEnum f)
{
    switch (f) {
    case eMergeAverage: case eMergeDifference: case eMergeDivide: case eMergeExclusion: case eMergeFrom:
    case eMergeGrainExtract: case eMergeGrainMerge: case eMergeHardLight: case eMergeHypot: case eMergeIn:
    case eMergeMask: case eMergeMinus: case eMergeMultiply: case eMergeOverlay: case eMergePlus: case eMergeScreen:
    case eMergeSoftLight:
        return true;
    default:
        return false;
    }
}

/**
 * @brief The separable operator f on one channel: A and B are the channel values, a and b the alphas.
 * With ordinaryInputs, the caller has checked that they are ordinary (see kMergeOrdinaryLimit).
 **/
template <MergingFunctionEnum f, typename PIX, int maxValue, bool ordinaryInputs = false>
inline PIX
mergeChannel(PIX A,
             PIX B,
             PIX a,
             PIX b)
{
    switch (f) {
    case eMergeATop: return atopFunc<PIX, maxValue, ordinaryInputs>(A, B, a, b);
    case eMergeAverage: return averageFunc<PIX, ordinaryInputs>(A, B);
    case eMergeColorBurn: return colorBurnFunc<PIX, maxValue, ordinaryInputs>(A, B);
    case eMergeColorDodge: return colorDodgeFunc<PIX, maxValue, ordinaryInputs>(A, B);
    case eMergeConjointOver: return conjointOverFunc<PIX, maxValue, ordinaryInputs>(A, B, a, b);
    case eMergeCopy: return copyFunc(A, B);
    case eMergeDifference: return differenceFunc<PIX, ordinaryInputs>(A, B);
    case eMergeDisjointOver: return disjointOverFunc<PIX, maxValue, ordinaryInputs>(A, B, a, b);
    case eMergeDivide: return divideFunc<PIX, ordinaryInputs>(A, B);
    case eMergeExclusion: return exclusionFunc<PIX, maxValue, ordinaryInputs>(A, B);
    case eMergeFreeze: return freezeFunc<PIX, maxValue, ordinaryInputs>(A, B);
    case eMergeFrom: return fromFunc<PIX, ordinaryInputs>(A, B);
    case eMergeGeometric: return geometricFunc<PIX, ordinaryInputs>(A, B);
    case eMergeGrainExtract: return grainExtractFunc<PIX, maxValue, ordinaryInputs>(A, B);
    case eMergeGrainMerge: return grainMergeFunc<PIX, maxValue, ordinaryInputs>(A, B);
    case eMergeHardLight: return hardLightFunc<PIX, maxValue, ordinaryInputs>(A, B);
    case eMergeHypot: return hypotFunc<PIX, ordinaryInputs>(A, B);
    case eMergeIn: return inFunc<PIX, maxValue, ordinaryInputs>(A, B, a, b);
    //case eMergeInterpolated: return interpolatedFunc<PIX, maxValue>(A, B);
    case eMergeMask: return maskFunc<PIX, maxValue, ordinaryInputs>(A, B, a, b);
    case eMergeMatte: return matteFunc<PIX, maxValue, ordinaryInputs>(A, B, a, b);
    case eMergeMax: return lightenFunc(A, B);
    case eMergeMin: return darkenFunc(A, B);
    case eMergeMinus: return minusFunc<PIX, ordinaryInputs>(A, B);
    case eMergeMultiply: return multiplyFunc<PIX, maxValue, ordinaryInputs>(A, B);
    case eMergeOut: return outFunc<PIX, maxValue, ordinaryInputs>(A, B, a, b);
    case eMergeOver: return overFunc<PIX, maxValue, ordinaryInputs>(A, B, a, b);
    case eMergeOverlay: return overlayFunc<PIX, maxValue, ordinaryInputs>(A, B);
    case eMergePinLight: return pinLightFunc<PIX, maxValue>(A, B);
    case eMergePlus: return plusFunc<PIX, ordinaryInputs>(A, B);
    case eMergeReflect: return reflectFunc<PIX, maxValue>(A, B);
    case eMergeScreen: return screenFunc<PIX, maxValue, ordinaryInputs>(A, B);
    case eMergeSoftLight: return softLightFunc<PIX, maxValue, ordinaryInputs>(A, B);
    case eMergeStencil: return stencilFunc<PIX, maxValue, ordinaryInputs>(A, B, a, b);
    case eMergeUnder: return underFunc<PIX, maxValue, ordinaryInputs>(A, B, a, b);
    case eMergeXOR: return xorFunc<PIX, maxValue, ordinaryInputs>(A, B, a, b);
    default: // the HSL modes are not separable (mergePixel)
        assert(false);

        return 0;
    }
} // mergeChannel

// The operators of mergePixel() on one pixel, the plain formulas with ordinaryInputs (see mergePixel). For an
// operator that checks its outputs (mergeChecksOutputs(), separable) on float pixels with ordinaryInputs, it
// returns the sum of the results times 0, which is 0 if they are all finite and NaN otherwise, computed on the
// values in registers rather than reloaded from dst (a reload of the values just stored costs GCC a
// store-forwarding stall); else 0.
template <MergingFunctionEnum f, typename PIX, int nComponents, int maxValue, bool ordinaryInputs>
inline PIX
mergePixelOperators(bool doAlphaMasking,
                    const PIX *A,
                    PIX a,
                    const PIX *B,
                    PIX b,
                    PIX* dst)
{
    // an infinite input is kept: each operator guards the NaNs its own formula would make
    doAlphaMasking = (f == eMergeMatte) || (doAlphaMasking && isMaskable(f));

    ///When doAlphaMasking is enabled and we're in RGBA the output alpha is set to alphaA+alphaB-alphaA*alphaB
    if ( !isSeparable(f) ) {
        // HSL modes. Their formulas (Lum, Sat, ClipColor, and the unpremultiplied colours) need
        // finite values (inf - inf in SetSat, ClipColor and Lum): there, an infinite input is
        // taken as +-FLT_MAX, the largest finite value. The result, computed in double, is then
        // rounded to float (+-inf beyond its range); the output alpha keeps the infinite alphas.
        // (Ordinary inputs are finite already.)
        const PIX aIn = a;
        const PIX bIn = b;
        PIX Af[4], Bf[4];
        if constexpr (!ordinaryInputs) {
            for (int i = 0; i < nComponents; ++i) {
                Af[i] = mergeFiniteInput<PIX>(A[i]);
                Bf[i] = mergeFiniteInput<PIX>(B[i]);
            }
            A = Af;
            B = Bf;
            a = mergeFiniteInput<PIX>(a);
            b = mergeFiniteInput<PIX>(b);
        }
        pixman_rgb_t src, dest, res;
        if (PIXMAN_IS_ZERO(a) || nComponents < 3) {
            src.r = src.g = src.b = 0;
        } else {
            src.r = A[0] / (pixman_float_t)a;
            src.g = A[1] / (pixman_float_t)a;
            src.b = A[2] / (pixman_float_t)a;
        }
        if (PIXMAN_IS_ZERO(b) || nComponents < 3) {
            dest.r = dest.g = dest.b = 0;
        } else {
            dest.r = B[0] / (pixman_float_t)b;
            dest.g = B[1] / (pixman_float_t)b;
            dest.b = B[2] / (pixman_float_t)b;
        }
        pixman_float_t sa = a / (pixman_float_t)maxValue;
        pixman_float_t da = b / (pixman_float_t)maxValue;

        switch (f) {
        case eMergeHue: // "SetLum(SetSat(A, Sat(B)), Lum(B))";
            blend_hsl_hue(&res, &dest, da, &src, sa);
            break;

        case eMergeSaturation: // "SetLum(SetSat(B, Sat(A)), Lum(B))";
            blend_hsl_saturation(&res, &dest, da, &src, sa);
            break;

        case eMergeColor: // "SetLum(A, Lum(B))";
            blend_hsl_color(&res, &dest, da, &src, sa);
            break;

        case eMergeLuminosity: // "SetLum(B, Lum(A))";
            blend_hsl_luminosity(&res, &dest, da, &src, sa);
            break;

        case eMergeATop: //"Ab + B(1 - a) (a.k.a. src-atop)";
        case eMergeAverage: // "(A + B) / 2";
        case eMergeColorBurn: // "darken B towards A";
        case eMergeColorDodge: // "brighten B towards A";
        case eMergeConjointOver: // "A + B(1-a/b), A if a > b";
        case eMergeCopy: // "A (a.k.a. src)";
        case eMergeDifference: // "abs(A-B) (a.k.a. absminus)";
        case eMergeDisjointOver: // "A+B(1-a)/b, A if a >= 1, A+B if a+b < 1";
        case eMergeDivide: // "A/B, 0 if B <= 0";
        case eMergeExclusion: //"A+B-2AB";
        case eMergeFreeze: // "max(0, 1-sqrt(1-A)/B), 0 if B <= 0";
        case eMergeFrom: // "B-A (a.k.a. subtract)";
        case eMergeGeometric: // "2AB/(A+B)";
        case eMergeGrainExtract: // "B - A + 0.5";
        case eMergeGrainMerge: // "B + A - 0.5";
        case eMergeHardLight: // "multiply(2*A, B) if A < 0.5, screen(2*A - 1, B) if A > 0.5";
        case eMergeHypot: // "sqrt(A*A+B*B)";
        case eMergeIn: // "Ab (a.k.a. src-in)";
        case eMergeMask: // "Ba (a.k.a dst-in)";
        case eMergeMatte: //"Aa + B(1-a) (unpremultiplied over)";
        case eMergeMax: // "max(A, B) (a.k.a. lighten only)";
        case eMergeMin: // "min(A, B) (a.k.a. darken only)";
        case eMergeMinus: // "A-B";
        case eMergeMultiply: // "AB, A if A < 0 and B < 0";
        case eMergeOut: // "A(1-b) (a.k.a. src-out)";
        case eMergeOver: //"A+B(1-a) (a.k.a. src-over)";
        case eMergeOverlay: // "multiply(A, 2*B) if B < 0.5, screen(A, 2*B - 1) if B > 0.5";
        case eMergePinLight: // "max(B, 2*A - 1) if A >= 0.5, min(B, 2*A) otherwise";
        case eMergePlus: //"A+B (a.k.a. add)";
        case eMergeReflect: // "min(1, A*A / (1 - B)), 1 if B >= 1";
        case eMergeScreen: //"A+B-AB if A or B <= 1, otherwise max(A, B)";
        case eMergeSoftLight: // "burn-in if A < 0.5, lighten if A > 0.5";
        case eMergeStencil: //"B(1-a) (a.k.a. dst-out)";
        case eMergeUnder: //"A(1-b)+B (a.k.a. dst-over)";
        case eMergeXOR: //"A(1-b)+B(1-a)";
        //default: // do not enable the default case, so that we can catch warnings when adding a new operator
            res.r = res.g = res.b = 0;
            assert(false);
            break;
        }
        if (nComponents == 1) {
            // an Alpha image: its only component is the alpha, a + b - ab as in RGBA (the colour
            // formula below gave a + b - 2ab, e.g. 0 for two opaque inputs)
            dst[0] = mergeAlphaUnion<PIX, maxValue, ordinaryInputs>(aIn, bIn);

            return 0;
        }
        pixman_float_t R[3] = { res.r, res.g, res.b };
        for (int i = 0; i < (std::min)(nComponents, 3); ++i) {
            dst[i] = mergeDoubleToPIX<PIX>( (1 - sa) * B[i] + (1 - da) * A[i] + R[i] * maxValue );
        }
        if (nComponents == 4) {
            dst[3] = mergeAlphaUnion<PIX, maxValue, ordinaryInputs>(aIn, bIn);
        }

        return 0;
    }

    // separable modes
    PIX zero = 0;
    const auto store = [&](int i, PIX v) {
        dst[i] = v;
        if constexpr ( ordinaryInputs && std::is_same<PIX, float>::value && mergeChecksOutputs(f) ) {
            zero += v * 0; // NaN for inf and NaN
        }
    };
    int maxComp = nComponents;
    if ( doAlphaMasking && (nComponents == 4) ) {
        maxComp = 3;
        store( 3, mergeAlphaUnion<PIX, maxValue, ordinaryInputs>(a, b) );
    }
    for (int i = 0; i < maxComp; ++i) {
        store( i, mergeChannel<f, PIX, maxValue, ordinaryInputs>(A[i], B[i], a, b) );
    }

    return zero;
} // mergePixelOperators

#if defined(__GNUC__) || defined(__clang__)
#define OFXS_MERGE_COLD __attribute__( (__cold__) )
#else
#define OFXS_MERGE_COLD
#endif

// The exact operators on a pixel whose inputs are not all ordinary, out of line, so that the caller's
// ordinary path stays short (no register saves for this one, issue #441)
template <MergingFunctionEnum f, typename PIX, int nComponents, int maxValue>
NEVER_INLINE OFXS_MERGE_COLD void
mergePixelGuarded(bool doAlphaMasking,
                  const PIX *A,
                  PIX a,
                  const PIX *B,
                  PIX b,
                  PIX* dst)
{
    // the exact operators: their return value (always 0 without ordinaryInputs) is ignored
    mergePixelOperators<f, PIX, nComponents, maxValue, false>(doAlphaMasking, A, a, B, b, dst);
}

#undef OFXS_MERGE_COLD

/**
 * @brief Global wrapper templated by the blending operator.
 * A and B are respectively the color of the image A and B and is assumed to be of size nComponents,
 * nComponents being at most 4. dst may be A or B.
 * For a floating-point PIX, a pixel whose inputs are all ordinary (see kMergeOrdinaryLimit) takes the
 * plain formulas, inline, and the others the exact operators (mergePixelGuarded(), out of line), each
 * exact on its own inputs; ordinaryInputs skips that test, which the caller has made (mergePixels()).
 * For the operators that check their outputs on float pixels (mergeChecksOutputs()), the plain formulas
 * are computed on every pixel (with ordinary alphas where they are masked), and a pixel whose result is
 * not finite takes the exact operators.
 **/
template <MergingFunctionEnum f, typename PIX, int nComponents, int maxValue, bool ordinaryInputs = false>
void
mergePixel(bool doAlphaMasking,
           const PIX *A,
           PIX a,
           const PIX *B,
           PIX b,
           PIX* dst)
{
    if constexpr ( !ordinaryInputs && std::is_same<PIX, float>::value && mergeChecksOutputs(f) ) {
        // the masked alpha keeps the input test (mergeChecksOutputs)
        if ( !( doAlphaMasking && (nComponents == 4) ) || mergeIsOrdinary(a, b) ) {
            // the results in r, which the compiler keeps in registers: dst may be A or B, which the exact
            // operators may still need
            PIX r[nComponents];
            // the operators that check their outputs are separable: 0 if the results are all finite
            if (mergePixelOperators<f, PIX, nComponents, maxValue, true>(doAlphaMasking, A, a, B, b, r) == 0) {
                std::copy(r, r + nComponents, dst);

                return;
            }
        }
        mergePixelGuarded<f, PIX, nComponents, maxValue>(doAlphaMasking, A, a, B, b, dst);
    } else if constexpr ( !ordinaryInputs && !std::numeric_limits<PIX>::is_integer && mergeScansInputs(f) ) {
        bool ordinary = mergeIsOrdinary(a, b);
        ordinary &= mergeAreOrdinary(A, nComponents);
        ordinary &= mergeAreOrdinary(B, nComponents);
        if (ordinary) {
            // these operators keep the input test: their return value is 0, ignored
            mergePixelOperators<f, PIX, nComponents, maxValue, true>(doAlphaMasking, A, a, B, b, dst);
        } else {
            mergePixelGuarded<f, PIX, nComponents, maxValue>(doAlphaMasking, A, a, B, b, dst);
        }
    } else {
        // the return value is ignored: the caller with ordinaryInputs (mergePixels()) tests the results itself
        mergePixelOperators<f, PIX, nComponents, maxValue, ordinaryInputs>(doAlphaMasking, A, a, B, b, dst);
    }
} // mergePixel

/**
 * @brief mergePixel() on n pixels: A, B and dst hold n pixels of nComponents values each, and a and b
 * their n alphas; dst may be A or B. Partial overlaps (dst shifted from A or B, or overlapping a or b) are not
 * supported: their result is unspecified. For a floating-point PIX, the pixels are processed in blocks of
 * kBlock, which run the plain formulas with no test in the loop, so that the compiler can vectorize it,
 * where they give mergePixel()'s result:
 * - for the operators that check their outputs (mergeChecksOutputs(), float), on every block (whose
 *   masked alphas are ordinary), then a pixel whose result is not finite takes the exact operators
 *   (mergePixelGuarded()); where dst
 *   is an input, the block is computed in a buffer, so that its inputs stay for those pixels;
 * - for the others, on a block whose inputs are all ordinary (mergeAreOrdinary()), and the other blocks
 *   run mergePixel() pixel by pixel.
 **/
template <MergingFunctionEnum f, typename PIX, int nComponents, int maxValue>
void
mergePixels(bool doAlphaMasking,
            const PIX *A,
            const PIX *a,
            const PIX *B,
            const PIX *b,
            PIX* dst,
            std::size_t n)
{
    constexpr std::size_t kBlock = 64; // small enough that a non-finite value slows down few pixels
    // static: MSVC 19.44 reads a non-static constexpr local in a lambda's if constexpr through the closure (C2131)
    static constexpr bool checksOutputs = std::is_same<PIX, float>::value && mergeChecksOutputs(f);
    // whether dst overlaps an input, compared as integers (pointers into different arrays do not compare). It tells
    // dst == A or dst == B from disjoint buffers, the only cases supported: a partial overlap is also seen, but the
    // buffered block reads all its inputs before it writes, which a pixel-by-pixel loop would not
    const auto overlaps = [dst, n](const PIX* in, std::size_t size) {
        const std::uintptr_t d = reinterpret_cast<std::uintptr_t>(dst), i = reinterpret_cast<std::uintptr_t>(in);

        return ( d < i + size * sizeof(PIX) ) && ( i < d + n * nComponents * sizeof(PIX) );
    };
    const bool inPlace = checksOutputs && ( overlaps(A, n * nComponents) || overlaps(B, n * nComponents) ||
                                            overlaps(a, n) || overlaps(b, n) );
    PIX buffer[checksOutputs ? kBlock * nComponents : 1];
    for (std::size_t first = 0; first < n; first += kBlock) {
        const std::size_t end = (std::min)(n, first + kBlock);
        const std::size_t m = end - first;
        // whether the block takes the plain formulas: with the output check, unless a masked alpha is not ordinary
        // (mergeChecksOutputs); else if its inputs are all ordinary
        bool ordinary = false;
        if constexpr (checksOutputs) {
            ordinary = !( doAlphaMasking && (nComponents == 4) ) ||
                       ( mergeAreOrdinary(a + first, m) && mergeAreOrdinary(b + first, m) );
        } else if constexpr (!std::numeric_limits<PIX>::is_integer) {
            // the other operators take their exact path, which costs no more than their plain one,
            // unless the alpha is the union of the alphas (masking, mergeAlphaUnion())
            const bool scan = mergeScansInputs(f) || ( doAlphaMasking && (nComponents == 4) );
            if (scan) {
                ordinary = mergeAreOrdinary(A + first * nComponents, m * nComponents);
                ordinary &= mergeAreOrdinary(B + first * nComponents, m * nComponents);
                ordinary &= mergeAreOrdinary(a + first, m);
                ordinary &= mergeAreOrdinary(b + first, m);
            }
        }
        // the block's results: in a buffer where the output check needs the inputs that dst overwrites
        PIX* const out = (checksOutputs && ordinary && inPlace) ? buffer : dst + first * nComponents;
        // The block's results, in loops where ordinaryInputs and the masking are constants, so that they have no
        // test. With check, in out, and it returns the bits of their largest magnitude (mergeLargestMagnitudeBits(),
        // after the loop: in the loop, it keeps GCC from vectorizing the formulas that select); else in dst (indexed
        // from dst, which the compiler optimizes better than from out), and it returns 0.
        const auto mergeAll = [&](auto ordinaryInputs, auto masking, auto check) {
            if constexpr ( decltype(check)::value && !decltype(masking)::value && !mergeTakesAlphas(f) ) {
                // each value is the same formula of A and B: one loop over the values, which vectorizes better
                // than a loop over the pixels
                for (std::size_t j = first * nComponents; j < end * nComponents; ++j) {
                    out[j - first * nComponents] = mergeChannel<f, PIX, maxValue, true>( A[j], B[j], PIX(), PIX() );
                }
            } else {
                for (std::size_t i = first; i < end; ++i) {
                    mergePixel<f, PIX, nComponents, maxValue, decltype(ordinaryInputs)::value>(
                        decltype(masking)::value, A + i * nComponents, a[i], B + i * nComponents, b[i],
                        decltype(check)::value ? out + (i - first) * nComponents : dst + i * nComponents);
                }
            }
            // nested: the inner condition depends on the lambda's parameter, so its branch is checked when
            // mergePixels() is instantiated, unless the outer one discards it (out is a float* only with checksOutputs)
            if constexpr (checksOutputs) {
                if constexpr (decltype(check)::value) {
                    return mergeLargestMagnitudeBits(out, m * nComponents);
                }
            }

            return std::uint32_t(0);
        };
        const auto merge = [&](auto ordinaryInputs, auto check) {
            return doAlphaMasking ? mergeAll(ordinaryInputs, std::true_type(), check) :
                   mergeAll(ordinaryInputs, std::false_type(), check);
        };
        if constexpr (checksOutputs) {
            if (ordinary) {
                if ( merge( std::true_type(), std::true_type() ) >= 0x7f800000u ) { // a result is not finite
                    for (std::size_t i = first; i < end; ++i) {
                        PIX* o = out + (i - first) * nComponents;
                        if ( !mergeAreFinite(o, nComponents) ) {
                            mergePixelGuarded<f, PIX, nComponents, maxValue>(doAlphaMasking, A + i * nComponents, a[i],
                                                                             B + i * nComponents, b[i], o);
                        }
                    }
                }
                if (out != dst + first * nComponents) {
                    std::copy(buffer, buffer + m * nComponents, dst + first * nComponents);
                }
                continue;
            }
        }
        // without the check, merge() returns 0, ignored
        if (ordinary) {
            merge( std::true_type(), std::false_type() );
        } else {
            merge( std::false_type(), std::false_type() );
        }
    }
} // mergePixels
} // MergeImages2D

// How the merging plug-ins read inputs whose components differ from the Output's: the clip
// preference that keeps an input's own components (setClipOwnComponents()), the identity guard that goes with it
// (inputComponentsDifferFromOutput()), and the conversion of an input pixel to the Output's components
// (pixelInComponents()). In their own namespace, not MergeImages2D, which Merge brings in with a using-directive.
namespace MergeComponents {

// In getClipPreferences: ask the host to keep the components of a connected input (RGB, RGBA or Alpha) rather than
// map it to the Output's components (HostSupport's setDefaultClipPreferences maps the optional inputs to the
// Output's by default), so that the plug-in reads it itself (pixelInComponents): an Alpha input is then (0, 0, 0, a)
// on every host, instead of the host's conversion, which may copy the alpha into the colours (openfx-misc#627).
// Only for a clip that may be remapped: an optional clip, or any clip in the general context
// (ofxClipPreferences.rst).
inline void
setClipOwnComponents(OFX::ClipPreferencesSetter& clipPreferences,
                     OFX::Clip& clip)
{
    const OFX::PixelComponentEnum comps = clip.isConnected() ? clip.getUnmappedPixelComponents() : OFX::ePixelComponentNone;
    if ( (comps == OFX::ePixelComponentRGBA) || (comps == OFX::ePixelComponentRGB) || (comps == OFX::ePixelComponentAlpha) ) {
        clipPreferences.setClipComponents(clip, comps);
    }
}

// In isIdentity: true if the connected input clip has other components than the Output. An identity on it must then
// be refused: the host would convert it to the Output's components itself (an Alpha input to (a, a, a, a) on some
// hosts), where the render reads it in the Output's components (pixelInComponents).
inline bool
inputComponentsDifferFromOutput(const OFX::Clip& clip,
                                const OFX::Clip& dstClip)
{
    return clip.isConnected() && (clip.getPixelComponents() != dstClip.getPixelComponents());
}

// Return the input pixel srcPix, which has srcNComponents components, in the Output's components
// (nComponents): srcPix itself if they are the same, else its conversion, written to buf. An input image
// may have other components than the Output image (each image has its own kOfxImageEffectPropComponents,
// "the current component type in a clip or image (after any mapping)", ofxImageEffect.h): from a host that
// keeps an RGBA Output when Merge requests Alpha, or that doesn't remap an input (openfx-misc's README-hosts.txt,
// openfx-misc#487).
// An Alpha pixel is (0, 0, 0, a), as in ofxsUnPremult (ofxsMaskMix.h); RGB and XY pixels are opaque; an Alpha
// Output gets the alpha.
template <class PIX, int nComponents, int maxValue>
const PIX*
pixelInComponents(const PIX* srcPix,
                  int srcNComponents,
                  PIX (&buf)[nComponents])
{
    if ( !srcPix || (srcNComponents == nComponents) ) {
        return srcPix;
    }
    for (int c = 0; c < nComponents; ++c) {
        const int k = (nComponents == 1) ? 3 : c; // the RGBA channel of component c
        if (srcNComponents == 4) {
            buf[c] = srcPix[k];
        } else if (k == 3) {
            buf[c] = (srcNComponents == 1) ? srcPix[0] : PIX(maxValue);
        } else {
            buf[c] = ( (srcNComponents > 1) && (k < srcNComponents) ) ? srcPix[k] : PIX(0);
        }
    }

    return buf;
}
} // MergeComponents
} // OFX


#endif // Misc_Merging_helper_h
