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
 * OFX Filter/Interpolation help functions
 */

#ifndef openfx_supportext_ofxsFilter_h
#define openfx_supportext_ofxsFilter_h

#include <cmath>
#include <cassert>
#include <cfloat> // FLT_MAX
#include <algorithm>
#include <cstddef> // std::ptrdiff_t
#include <climits> // INT_MIN, INT_MAX
#include <limits> // std::numeric_limits
#include <type_traits> // std::integral_constant
#include <utility> // std::index_sequence
#include <cstring> // std::memmove
#include <optional>
#include <vector>

#include "ofxsImageEffect.h"
#include "ofxsParamHelpers.h"
#include "ofxsMacros.h" // OFXS_PI
#include "ofxsMatrix2D.h" // Matrix3x3

namespace OFX {
// GENERIC
#define kParamFilterType "filter"
#define kParamFilterTypeLabel "Filter"
#define kParamFilterTypeHint "Filtering algorithm - some filters may produce values outside of the initial range (*) or modify the values even if there is no movement (+)."
#define kParamFilterClamp "clamp"
#define kParamFilterClampLabel "Clamp"
// The hints of Clamp and Deringing, by FilterClampEnum (ofxsFilterDescribeParamsInterpolate2D). Clamp in the
// released versions (eFilterClampSourceRange) is the 2D range clamp; in the new ones (eFilterClampNegative) it sets
// negative values to 0, and Deringing is the range clamp per pass. Each hint is its ...Base, the whole text for a
// plug-in without Downscale Filtering (eFilterSetCubic), followed by its ...Downscale part with eFilterSetSinc.
#define kParamFilterClampHintBase "Set negative output values to 0 - useful to avoid negative values in mattes. " \
    "Values above 0 are kept, including the ringing above 0 of the sharp filters (see Deringing)."
#define kParamFilterClampHintDownscale " With Downscale Filtering Rows, the result of the first filtering pass is " \
    "also set to 0 where negative."
#define kParamFilterClampHint kParamFilterClampHintBase kParamFilterClampHintDownscale
#define kParamFilterClampSourceRangeHintBase "Clamp the output of the filters marked (*) to the range of the nearby " \
    "source values - useful to avoid negative values in mattes. The range is that of the 2x2 source pixels nearest " \
    "the sample."
#define kParamFilterClampSourceRangeHintDownscale " Where the image is scaled down, with Downscale Filtering Exact or " \
    "Rows, it is the range of all the source pixels under the filter (Rows also where the image is not scaled " \
    "down); with Feline, each probe's 2x2 nearest values of the prefiltered source."
#define kParamFilterClampSourceRangeHint kParamFilterClampSourceRangeHintBase kParamFilterClampSourceRangeHintDownscale
#define kParamFilterDeringing "deringing"
#define kParamFilterDeringingLabel "Deringing"
#define kParamFilterDeringingHintBase "Limit the ringing of the filters marked (*) (the halos that sharp filters " \
    "such as Lanczos add at edges) to the range of the nearby source values, one filtering pass at a time: the " \
    "filter along the rows of the source is limited to the range of the 2 values nearest the sample in its row, " \
    "then the filter along the columns to the range of the 2 row results nearest it. Source values outside 0-1 are " \
    "kept (see Clamp)."
#define kParamFilterDeringingHintDownscale " Where the image is scaled down, with Downscale Filtering Exact, each pass " \
    "is limited to all the values it read instead; with Feline, each probe as above, on the prefiltered source. " \
    "Rows filters across the output row, then along it, each pass limited to all the values it read."
#define kParamFilterDeringingHint kParamFilterDeringingHintBase kParamFilterDeringingHintDownscale
#define kParamFilterBlackOutside "black_outside"
#define kParamFilterBlackOutsideLabel "Black outside"
#define kParamFilterBlackOutsideHint "Fill the area outside the source image with black, transparent (alpha 0) when " \
    "the output has alpha. An RGB output has no alpha, so the black area is then opaque, with no transparency to " \
    "composite over."
#define kParamFilterDownscale "downscaleFiltering"
#define kParamFilterDownscaleLabel "Downscale Filtering"
#define kParamFilterDownscaleHint "How the image is filtered where the transform scales it down: the details too small for " \
    "the output are averaged (blurred) instead of aliasing, or, with None, skipped (aliased). Where the image is not " \
    "scaled down, Supersampling, Exact, Feline and None give the same image, except None with Box. Box averages the " \
    "source under each output pixel, except with None, where it takes the nearest pixel, as Impulse does. Impulse takes " \
    "the nearest pixel with every option; with Rows, the nearest pixel along the row, then the nearest one in its " \
    "column. Draft renders use Supersampling with Impulse: the nearest pixel."
#define kParamFilterDownscaleOptionSupersampling "Supersampling", "Average a regular grid of samples over the area of the " \
    "source that each output pixel covers. Along each axis of the output, the grid has 1 sample where the output pixel " \
    "spans up to 1.73 source pixels (a scale of 0.577 or more: as with None, except with Box), 3 up to 5.2, 9 up to " \
    "15.6, 27 up to 46.8, and 81 beyond. The centre sample uses the chosen filter, the others the bilinear filter. The " \
    "cost grows with the downscale, up to 81 x 81 samples per pixel. This is the filtering of the plug-in versions that " \
    "came before this parameter.", "supersampling"
#define kParamFilterDownscaleOptionExact "Exact", "Widen the filter by the inverse of the scale (up to 1/64) in each direction " \
    "of the source image. Slow when the scale is small, and with motion blur, whose cost is multiplied by the number of " \
    "samples.", "exact"
#define kParamFilterDownscaleOptionFeline "Feline", "Filter the footprint of each output pixel in the source, an ellipse, with an " \
    "elliptical Gaussian (EWA), approximated by Gaussian samples along its long axis (Feline, McCormack et al. 1999): " \
    "skews, rotations and perspectives are filtered along the directions they stretch and shrink the image. Where the " \
    "image is not scaled down, the filter interpolates it.", "feline"
#define kParamFilterDownscaleOptionRows "Rows", "Filter along the rows of the output and across them, as the reference " \
    "host's Transform does. Where a rotation, or a skew that tilts the rows, scales the image down, it aliases more " \
    "than Exact: choose Exact there. Unlike Exact and Feline, this option changes the image even where it is not " \
    "scaled down.", "rows"
#define kParamFilterDownscaleOptionRowsCompat "Rows (compat)", "As Rows, but with the reference host's own roundings, " \
    "edge cut, repeated edge and widths in perspective too, so that renders match its Transform, CornerPin and Card3D: " \
    "within rounding on most pixels, but a few percent of the pixels in perspective differ. Choose Rows otherwise: it " \
    "is the better filter.", "rowsCompat"
#define kParamFilterDownscaleOptionNone "None", "One sample per output pixel, at its centre, with the chosen filter, whatever " \
    "the scale: the fastest option. Where the image is scaled down, the details smaller than an output pixel are skipped " \
    "instead of averaged: expect aliasing (jagged edges, moire on fine patterns, flickering in motion). Use it where the " \
    "source has no such details, or for speed. With Box, it takes the nearest pixel, as Impulse does.", "none"

// The options of Downscale Filtering (kParamFilterDownscale), in their order in the Choice of all the options
// (eFilterDownscaleSetAll): the best compromise between speed and correctness first, then the others by decreasing
// correctness, and None, the fastest, last (doc/filtering.md, "Choosing an option").
enum FilterDownscaleEnum
{
    eFilterDownscaleExact = 0, // the per-pixel prefilter of the filter (ofxsFilterInterpolate2DPrefilter)
    eFilterDownscaleRows, // along the rows of the output, the reference's Transform's design (ofxsFilterInterpolate2DRows)
    eFilterDownscaleRowsCompat, // Rows with the reference's defects (OfxsFilterRowsCompatTraits)
    eFilterDownscaleFeline, // EWA by Feline (ofxsFilterInterpolate2DFeline)
    eFilterDownscaleSupersampling, // supersampling (ofxsFilterInterpolate2DSuper)
    eFilterDownscaleNone, // one sample per output pixel, whatever the scale (ofxsFilterInterpolate2D)
};

// Whether a Downscale Filtering value renders along the rows of the output: Rows or Rows (compat)
constexpr bool
ofxsFilterDownscaleIsRows(FilterDownscaleEnum downscale)
{
    return (downscale == eFilterDownscaleRows) || (downscale == eFilterDownscaleRowsCompat);
}

// The options a plug-in describes: all of them (FilterDownscaleEnum, in its order), or only Exact and Supersampling, in
// that order (Reformat, whose transform is a scale, a translation, flips and a quarter turn, where Exact is exact)
enum FilterDownscaleSetEnum
{
    eFilterDownscaleSetAll = 0,
    eFilterDownscaleSetExactSupersampling,
};

// The number of options of the set
constexpr int
ofxsFilterDownscaleNOptions(FilterDownscaleSetEnum options)
{
    return (options == eFilterDownscaleSetExactSupersampling) ? 2 : static_cast<int>(eFilterDownscaleNone) + 1;
}

// The FilterDownscaleEnum of a Downscale Filtering value (kParamFilterDownscale, an option index) of the options set
// (with eFilterDownscaleSetExactSupersampling, 1 is Supersampling); nothing if the value is not one of the options (a
// corrupt project, a buggy host, an option of a later version): check it before using it, as ofxsFilterIsValid.
constexpr std::optional<FilterDownscaleEnum>
ofxsFilterDownscaleFromIndex(int value,
                             FilterDownscaleSetEnum options = eFilterDownscaleSetAll)
{
    if (options == eFilterDownscaleSetExactSupersampling) {
        return (value == 0) ? std::optional<FilterDownscaleEnum>(eFilterDownscaleExact)
               : (value == 1) ? std::optional<FilterDownscaleEnum>(eFilterDownscaleSupersampling) : std::nullopt;
    }

    return ofxsChoiceToEnum(value, eFilterDownscaleNone);
}

// Whether a Downscale Filtering value (kParamFilterDownscale) is one of the options of the set
constexpr bool
ofxsFilterDownscaleIsValid(int value,
                           FilterDownscaleSetEnum options = eFilterDownscaleSetAll)
{
    return ofxsFilterDownscaleFromIndex(value, options).has_value();
}

// The option index of a FilterDownscaleEnum in the options of the set: with eFilterDownscaleSetExactSupersampling,
// Rows, Rows (compat), Feline and None are Exact's (0)
constexpr int
ofxsFilterDownscaleIndex(FilterDownscaleEnum downscale,
                         FilterDownscaleSetEnum options = eFilterDownscaleSetAll)
{
    if (options == eFilterDownscaleSetExactSupersampling) {
        return (downscale == eFilterDownscaleSupersampling) ? 1 : 0;
    }

    return static_cast<int>(downscale);
}

enum FilterEnum
{
    eFilterImpulse,
    eFilterBox,
    eFilterBilinear,
    eFilterCubic,
    eFilterKeys,
    eFilterSimon,
    eFilterRifman,
    eFilterMitchell,
    eFilterParzen,
    eFilterNotch,
    eFilterLanczos4, // appended: Lanczos, 4 taps (a = 2)
    eFilterLanczos6, // Lanczos, 6 taps (a = 3)
    eFilterSinc4, // sinc, 4 taps
};

// Whether a Filter parameter's value (kParamFilterType) is a FilterEnum: check it before the cast, since
// casting an int outside the enum's range to FilterEnum is undefined (a corrupt project, a buggy host, #306).
// ofxsChoiceToEnum(value, eFilterSinc4) checks and converts in one call.
constexpr bool
ofxsFilterIsValid(int filter)
{
    return ofxsChoiceToEnum(filter, eFilterSinc4).has_value();
}

// Whether a filter is a kernel filter (Bilinear and the ones after it): Impulse and Box are not, and every
// kernel or prefilter path sends them to ofxsFilterInterpolate2DSuper() or gives them no taps. A constant
// expression (if constexpr).
constexpr bool
ofxsFilterIsKernel(FilterEnum filter)
{
    return (filter != eFilterImpulse) && (filter != eFilterBox);
}

// Which filters a Filter parameter lists (ofxsFilterDescribeParamsInterpolate2D): the sinc-based ones
// are appended to the list of the plug-ins that render them.
enum FilterSetEnum
{
    eFilterSetCubic = 0, // Impulse to Notch
    eFilterSetSinc, // Impulse to Notch, then Lanczos4, Lanczos6 and Sinc4
};

// Clamp (kParamFilterClamp) and Deringing (kParamFilterDeringing). They change the rendered output, so a plug-in
// chooses them by its version, as the mask clamp (MaskClampEnum, ofxsMaskMix.h): its released versions describe
// eFilterClampSourceRange (the default everywhere), its new versions eFilterClampNegative (ofxsFilterClampFromMajor),
// with which ofxsFilterDescribeParamsInterpolate2D also describes Deringing. An instance knows its mode from the
// presence of the Deringing param (Transform3x3Plugin), so that its describe is the plug-in's only switch.
// - eFilterClampSourceRange, the released versions: Clamp is the range clamp, and there is no Deringing. Every stage
//   of a render whose kernel has negative weights clamps its result, and a stage whose kernel is nonnegative, which
//   cannot overshoot, is not clamped (#304). The range is local, per component: the source values near the sample
//   point, never the whole source's range. With Black Outside, a black pixel counts as 0: per pixel and in the
//   unscaled two-pass render, any pixel outside the bounds; in the tap-based stages (Exact, Rows, Feline), a pixel
//   beyond the RoD (between the bounds and the RoD the edge pixel is repeated).
//   - Per pixel (ofxsFilterInterpolate2D, and each pass of the unscaled two-pass render): separably. Each 1D
//     interpolation along x is clamped to the two values whose pixel centres bracket the sample, then the one along
//     y, of those row results, to the two rows that bracket it. So the result lies in the range of the 2x2 pixels
//     nearest the sample, although the kernel reads 2R x 2R of them.
//   - Exact, where the transform scales down: to the range of every source pixel under the widened kernel (all its
//     taps along x times all its taps along y).
//   - Rows, at every scale: to the range of every source pixel it reads with a nonzero weight (its taps along the
//     row, and for each the taps across it, which follow the row's slope).
//   - Feline: each probe as per pixel, on the Gaussian-filtered source (its 2x2 nearest filtered values); the
//     probes are then averaged along the line, so the result is not bounded by the 2x2 nearest source pixels.
//   - Supersampling, where the transform scales down (ofxsFilterInterpolate2DSuper): only the centre sample is clamped,
//     as per pixel; the bilinear supersamples, which cannot overshoot, are not.
//   It removes the undershoot and the overshoot of any step, and keeps negative source values.
// - eFilterClampNegative, the new versions: Clamp and Deringing are independent, both off by default.
//   - Clamp, as the reference host's Transform "clamp", with every filter: the output is the render without Clamp,
//     set to 0 where it is negative (ofxsFilterClipNegative), by the render (Transform3x3Processor clips its output
//     rows), before the mask and Mix. Rows (ofxsFilterInterpolate2DRows with that mode) also sets to 0 the result of
//     its first pass (across the row of the output), as the reference host does; the source is not clipped. With
//     motion blur, the average of the samples is clipped. Nothing above 0 is clamped: the overshoot above 1, and the
//     ringing of a step from 2 to 3, stay. Alpha is clamped as the other components; Mix is not.
//   - Deringing, the range clamp per pass: in a stage whose kernel has negative weights, each 1D pass is clamped to
//     the minimum and maximum of the values that the pass read, tracked in its tap loop. Each row result lies in its
//     row's range, so the range of the second pass lies within the 2D range of eFilterClampSourceRange: Deringing
//     lets less ringing through. Each path clamps in the order it filters, where Clamp clips Rows' first pass:
//     - per pixel, the unscaled two-pass render (transform3x3RenderTwoPass, axis-aligned, scaling nothing down),
//       Supersampling where the transform scales down (its centre sample) and Feline (each probe): as
//       eFilterClampSourceRange, which is already separable there, along the source rows (x) first, then the
//       columns (y), each 1D interpolation to the two values that bracket the sample;
//     - Exact, where the transform scales down: along the source rows first, each row's sum to the range of the taps
//       it read in that row, then along the columns, the sum of those row results to the range of the row results
//       (ofxsFilterPrefilterSum). Exact's axis-aligned two-pass render (OfxsFilterPrefilterSeparable) does the
//       same, in that order;
//     - Rows, at every scale: across the output row first, each column's (or row's) sum to the range of the source
//       pixels it read with a nonzero weight, then along the row, to the range of those first-pass results.
//     A black tap (Black Outside) is a zero sample of its pass's range, and a row (Rows: a column) with no tap in the
//     bounds a zero result of the first pass. The two orders give different results at a corner or a diagonal edge:
//     functional_transform3x3_clamp measures the difference. Deringing alone renders as eFilterClampSourceRange's
//     Clamp, on every value that is not NaN, except in Exact where the transform scales down and in Rows.
//     A NaN result stays NaN on every path: in Exact and Rows, the range is empty (no clamp) where the pass read only
//     NaNs (ofxsFilterClampToPass); per pixel (None too), in the unscaled two-pass render and in Supersampling, the
//     bracketing clamp (ofxsFilterClampVal) keeps a NaN; Feline's probes keep it (ofxsFilterFelineInterpolate with
//     keepNaN), where eFilterClampSourceRange gives it the smaller of the two values.
//   - Both: each pass clamps its range, then (Rows' first pass) clips; the output is clipped last.
//   - At the identity, where the plug-in sees one (isIdentity's criterion, without motion blur, between clips of the
//     same PAR, at every render scale), the source passes through, whatever the filter, Clamp and Deringing, as the
//     reference host's Transform does: Clamp only sets its negative values to 0 (Transform3x3Processor::passesThrough).
//     eFilterClampSourceRange's Clamp filters there.
//   - A host that folds a chain of transforms: the effect that renders the folded transform applies its own Clamp and
//     Deringing, as its own Filter.
// A class enum, as MaskClampEnum (Enum.3), so that it doesn't convert to the bools Clamp and Deringing beside it.
enum class FilterClampEnum
{
    eFilterClampSourceRange = 0, // the released versions: Clamp is the 2D range clamp, no Deringing
    eFilterClampNegative, // the new versions: Clamp sets negative values to 0, Deringing is the range clamp per pass
};

// The mode of a plug-in instance whose major version is major, for a plug-in whose first major version with
// eFilterClampNegative is firstMajor, as ofxsMaskClampFromMajor (whose comment gives the rule): a plug-in whose
// major version was released (in Natron 2.5.0) takes it in a new major version, and keeps the released one, with
// ofxsFilterClampFromMajor(majorVersion, kNewMajor) in its describe. A plug-in whose current major is unreleased
// bumps its minor, and still calls ofxsFilterClampFromMajor if its binary also registers released majors
// (LensDistortion, whose binary registers majors 2 to 4: ofxsFilterClampFromMajor(majorVersion, 5)); only a binary
// that registers no released major passes eFilterClampNegative.
constexpr FilterClampEnum
ofxsFilterClampFromMajor(unsigned int major,
                         unsigned int firstMajor)
{
    return (major >= firstMajor) ? FilterClampEnum::eFilterClampNegative : FilterClampEnum::eFilterClampSourceRange;
}

// Whether a render sets its negative values to 0: Clamp with eFilterClampNegative
constexpr bool
ofxsFilterClipsNegative(bool clamp,
                        FilterClampEnum clampMode)
{
    return clamp && (clampMode == FilterClampEnum::eFilterClampNegative);
}

// Whether a render clamps to the range of its sources (the interpolations' template argument clamp, or
// OfxsFilterPrefilterSeparable's and OfxsFilterFelineLazy's): Clamp with eFilterClampSourceRange, Deringing with
// eFilterClampNegative (per pass in Exact and Rows: their clampMode argument)
constexpr bool
ofxsFilterClampsRange(bool clamp,
                      bool deringing,
                      FilterClampEnum clampMode)
{
    return (clampMode == FilterClampEnum::eFilterClampSourceRange) ? clamp : deringing;
}

// eFilterClampNegative's clip of a value: 0 where v is negative, else v (NaN and -0 unchanged)
inline double
ofxsFilterClipNegative(double v)
{
    return (v < 0.) ? 0. : v;
}

// ofxsFilterClipNegative of the n values of pix: the output of a render with eFilterClampNegative's Clamp
inline void
ofxsFilterClipNegative(float* pix,
                       int n)
{
    for (int c = 0; c < n; ++c) {
        if (pix[c] < 0.f) {
            pix[c] = 0.f;
        }
    }
}

// ofxsFilterUsesClamp: whether the filter's kernel has negative weights, so that the stages that use it (per
// pixel, prefiltered) clamp to their range (eFilterClampSourceRange's Clamp, eFilterClampNegative's Deringing); the
// filters marked (*) in the Filter list. eFilterClampNegative's Clamp clips with every filter.
constexpr bool
ofxsFilterUsesClamp(FilterEnum filter)
{
    return filter == eFilterKeys || filter == eFilterSimon || filter == eFilterRifman || filter == eFilterMitchell ||
           filter == eFilterLanczos4 || filter == eFilterLanczos6 || filter == eFilterSinc4;
}

// Calls fn; returns true (for ofxsFilterDispatch's result).
template <FilterEnum filter, class Fn>
bool
ofxsFilterDispatchClamp(bool clamp,
                        Fn& fn)
{
    if constexpr ( ofxsFilterUsesClamp(filter) ) {
        if (clamp) {
            fn( std::integral_constant<FilterEnum, filter>(), std::true_type() );

            return true;
        }
    }
    fn( std::integral_constant<FilterEnum, filter>(), std::false_type() );

    return true;
}

// Run a render templated on the filter and Clamp, chosen at run time from the plug-in's Filter and Clamp
// parameters: calls fn(std::integral_constant<FilterEnum, F>(), std::integral_constant<bool, C>()), e.g. a
// generic lambda [&](auto f, auto c) { MyProcessor<PIX, nComponents, maxValue, decltype(f)::value,
// decltype(c)::value> p(*this); ... }, so that each (F, C) is instantiated once:
// - C is the Clamp of the filter's own kernel: clamp if it has negative weights (ofxsFilterUsesClamp), else
//   false;
// - filterSet is the plug-in's Filter list (ofxsFilterDescribeParamsInterpolate2D): with eFilterSetCubic,
//   the sinc-based filters, which it doesn't list, render as Cubic and are not instantiated;
// - a value outside FilterEnum calls nothing.
// Returns whether fn was called: if not, the render must fail with an error message rather than leave its
// output unwritten (Transform3x3Plugin::render, #306). The caller converts the param's int to
// FilterEnum with ofxsChoiceToEnum, or checks it with ofxsFilterIsValid before the cast.
template <FilterSetEnum filterSet, class Fn>
[[nodiscard]] bool
ofxsFilterDispatch(FilterEnum filter,
                   bool clamp,
                   Fn&& fn)
{
    switch (filter) {
    case eFilterImpulse:
        return ofxsFilterDispatchClamp<eFilterImpulse>(clamp, fn);
    case eFilterBox:
        return ofxsFilterDispatchClamp<eFilterBox>(clamp, fn);
    case eFilterBilinear:
        return ofxsFilterDispatchClamp<eFilterBilinear>(clamp, fn);
    case eFilterCubic:
        return ofxsFilterDispatchClamp<eFilterCubic>(clamp, fn);
    case eFilterKeys:
        return ofxsFilterDispatchClamp<eFilterKeys>(clamp, fn);
    case eFilterSimon:
        return ofxsFilterDispatchClamp<eFilterSimon>(clamp, fn);
    case eFilterRifman:
        return ofxsFilterDispatchClamp<eFilterRifman>(clamp, fn);
    case eFilterMitchell:
        return ofxsFilterDispatchClamp<eFilterMitchell>(clamp, fn);
    case eFilterParzen:
        return ofxsFilterDispatchClamp<eFilterParzen>(clamp, fn);
    case eFilterNotch:
        return ofxsFilterDispatchClamp<eFilterNotch>(clamp, fn);
    case eFilterLanczos4:
    case eFilterLanczos6:
    case eFilterSinc4:
        if constexpr (filterSet == eFilterSetCubic) {
            return ofxsFilterDispatchClamp<eFilterCubic>(clamp, fn);
        } else {
            switch (filter) {
            case eFilterLanczos4:
                return ofxsFilterDispatchClamp<eFilterLanczos4>(clamp, fn);
            case eFilterLanczos6:
                return ofxsFilterDispatchClamp<eFilterLanczos6>(clamp, fn);
            default:
                return ofxsFilterDispatchClamp<eFilterSinc4>(clamp, fn);
            }
        }
    }

    return false;
}

#define kFilterImpulse "Impulse", "(nearest neighbor) Takes the value of the nearest source pixel, without interpolation.", "impulse"
#define kFilterBox "Box", "Integrates the source image over the bounding box of the back-transformed pixel.", "box"
#define kFilterBilinear "Bilinear", "(tent / triangle) Linear interpolation between the 2 x 2 nearest source pixels.", "bilinear"
#define kFilterCubic "Cubic", "(cubic spline) Smooth interpolation between the 2 x 2 nearest source pixels, flatter at the pixel centres than Bilinear.", "cubic"
#define kFilterKeys "Keys", "(Catmull-Rom / Hermite spline) Smooth, with slight sharpening (*).", "keys"
#define kFilterSimon "Simon", "Smooth, with moderate sharpening (*).", "simon"
#define kFilterRifman "Rifman", "Smooth, with strong sharpening (*).", "rifman"
#define kFilterMitchell "Mitchell", "Smooth and slightly blurry, which hides the pixel edges (*)(+).", "mitchell"
#define kFilterParzen "Parzen", "(cubic B-spline) Very soft (+).", "parzen"
#define kFilterNotch "Notch", "The softest of the filters, which tends to hide moire patterns (+).", "notch"
#define kFilterLanczos4 "Lanczos4", "(Lanczos, 4 taps) Slight sharpening; good for downscaling (*).", "lanczos4"
#define kFilterLanczos6 "Lanczos6", "(Lanczos, 6 taps) Sharper than Lanczos4; good for downscaling (*).", "lanczos6"
#define kFilterSinc4 "Sinc4", "(sinc, 4 taps) The sharpest of the filters; good for downscaling (*).", "sinc4"

// The Filter, Clamp and Black Outside params, and with filterClamp eFilterClampNegative (the plug-in's new versions:
// ofxsFilterClampFromMajor) also Deringing, right after Clamp; Clamp's hint is that of the mode (FilterClampEnum)
inline
void
ofxsFilterDescribeParamsInterpolate2D(OFX::ImageEffectDescriptor &desc,
                                      OFX::PageParamDescriptor *page,
                                      bool blackOutsideDefault = true,
                                      FilterSetEnum filterSet = eFilterSetCubic,
                                      FilterClampEnum filterClamp = FilterClampEnum::eFilterClampSourceRange)
{
    // GENERIC PARAMETERS
    //
    {
        OFX::ChoiceParamDescriptor* param = desc.defineChoiceParamByID(kParamFilterType, OFX::eChoiceAnimationYes);

        param->setLabel(kParamFilterTypeLabel);
        param->setHint(kParamFilterTypeHint);
        assert(param->getNOptions() == eFilterImpulse);
        param->appendOption(kFilterImpulse);
        assert(param->getNOptions() == eFilterBox);
        param->appendOption(kFilterBox);
        assert(param->getNOptions() == eFilterBilinear);
        param->appendOption(kFilterBilinear);
        assert(param->getNOptions() == eFilterCubic);
        param->appendOption(kFilterCubic);
        assert(param->getNOptions() == eFilterKeys);
        param->appendOption(kFilterKeys);
        assert(param->getNOptions() == eFilterSimon);
        param->appendOption(kFilterSimon);
        assert(param->getNOptions() == eFilterRifman);
        param->appendOption(kFilterRifman);
        assert(param->getNOptions() == eFilterMitchell);
        param->appendOption(kFilterMitchell);
        assert(param->getNOptions() == eFilterParzen);
        param->appendOption(kFilterParzen);
        assert(param->getNOptions() == eFilterNotch);
        param->appendOption(kFilterNotch);
        if (filterSet == eFilterSetSinc) {
            assert(param->getNOptions() == eFilterLanczos4);
            param->appendOption(kFilterLanczos4);
            assert(param->getNOptions() == eFilterLanczos6);
            param->appendOption(kFilterLanczos6);
            assert(param->getNOptions() == eFilterSinc4);
            param->appendOption(kFilterSinc4);
        }
        param->setDefault(eFilterCubic);
#ifdef OFX_EXTENSIONS_NUKE
        param->setLayoutHint(OFX::eLayoutHintNoNewLine, 1);
#endif
        if (page) {
            page->addChild(*param);
        }
    }

    // clamp, and deringing (eFilterClampNegative only: the released versions have none, see FilterClampEnum)
    const bool negative = (filterClamp == FilterClampEnum::eFilterClampNegative);
    const bool downscale = (filterSet == eFilterSetSinc); // the plug-in has Downscale Filtering
    auto defineCheckbox = [&](const char* name, const char* label, const char* hint) {
        OFX::BooleanParamDescriptor* param = desc.defineBooleanParam(name);
        param->setLabel(label);
        param->setHint(hint);
        param->setDefault(false);
        param->setAnimates(true);
#ifdef OFX_EXTENSIONS_NUKE
        param->setLayoutHint(OFX::eLayoutHintNoNewLine, 1);
#endif
        if (page) {
            page->addChild(*param);
        }
    };
    if (negative) {
        defineCheckbox(kParamFilterClamp, kParamFilterClampLabel, downscale ? kParamFilterClampHint : kParamFilterClampHintBase);
        defineCheckbox(kParamFilterDeringing, kParamFilterDeringingLabel, downscale ? kParamFilterDeringingHint : kParamFilterDeringingHintBase);
    } else {
        defineCheckbox(kParamFilterClamp, kParamFilterClampLabel,
                       downscale ? kParamFilterClampSourceRangeHint : kParamFilterClampSourceRangeHintBase);
    }

    // blackOutside
    {
        OFX::BooleanParamDescriptor* param = desc.defineBooleanParam(kParamFilterBlackOutside);
        param->setLabel(kParamFilterBlackOutsideLabel);
        param->setHint(kParamFilterBlackOutsideHint);
        param->setDefault(blackOutsideDefault);
        param->setAnimates(true);
        if (page) {
            page->addChild(*param);
        }
    }
} // ofxsFilterDescribeParamsInterpolate2D

// The Black Outside of a render of src, whose effect's own Black Outside is blackOutside. A host that folds transforms
// into the source image (kFnOfxPropMatrix2D) and their edge handling (kNatronOfxImageEffectHostPropSupportsTransformEdges)
// gives the setting of the folded effect closest to the source that has Black Outside or Extend Edges on, which
// replaces blackOutside; Extend Edges is Black Outside off (the filters repeat the source's edge pixels). None (nothing
// folded, no src, or another host): blackOutside.
inline bool
ofxsFoldedBlackOutside(const OFX::Image* src,
                       bool blackOutside)
{
    // OFXS_SUPPORT_HAS_TRANSFORM_EDGES: openfx defines it with the Natron and Nuke extensions; without them, nothing is
    // folded
#ifdef OFXS_SUPPORT_HAS_TRANSFORM_EDGES
    if ( src && OFX::getImageEffectHostDescription()->supportsTransformEdges ) {
        const OFX::TransformEdgesEnum folded = src->getTransformEdges();
        if (folded != OFX::eTransformEdgesNone) {
            return folded == OFX::eTransformEdgesBlackOutside;
        }
    }
#else
    (void)src;
#endif

    return blackOutside;
}

// The Downscale Filtering choice (kParamFilterDownscale), for the plug-ins whose render uses
// ofxsFilterInterpolate2DPrefilter(): define it right after ofxsFilterDescribeParamsInterpolate2D() (after
// Black Outside), so that the parameters that Nuke also has keep its order (Nuke has no such knob).
// options is eFilterDownscaleSetAll (Exact, Rows, Rows (compat), Feline, Supersampling, None: the option indices are
// FilterDownscaleEnum) or eFilterDownscaleSetExactSupersampling (Exact and Supersampling, indices 0 and 1: a Rows,
// Rows (compat), Feline or None default is Exact; Transform3x3Plugin reads the index by the number of options,
// ofxsFilterDownscaleFromIndex).
// defaultValue is Exact unless given, the best compromise between speed and correctness; a released plug-in version,
// which filtered with supersampling before this parameter, passes Supersampling, so that its projects render as before.
// It animates, on purpose: a quality and speed switch can change along a shot.
inline
void
ofxsFilterDescribeParamDownscale(OFX::ImageEffectDescriptor &desc,
                                 OFX::PageParamDescriptor *page,
                                 FilterDownscaleEnum defaultValue = eFilterDownscaleExact,
                                 FilterDownscaleSetEnum options = eFilterDownscaleSetAll)
{
    OFX::ChoiceParamDescriptor* param = desc.defineChoiceParamByID(kParamFilterDownscale, OFX::eChoiceAnimationYes);
    param->setLabel(kParamFilterDownscaleLabel);
    param->setHint(kParamFilterDownscaleHint);
    if (options == eFilterDownscaleSetExactSupersampling) {
        assert(param->getNOptions() == ofxsFilterDownscaleIndex(eFilterDownscaleExact, options));
        param->appendOption(kParamFilterDownscaleOptionExact);
        assert(param->getNOptions() == ofxsFilterDownscaleIndex(eFilterDownscaleSupersampling, options));
        param->appendOption(kParamFilterDownscaleOptionSupersampling);
    } else {
        assert(param->getNOptions() == eFilterDownscaleExact);
        param->appendOption(kParamFilterDownscaleOptionExact);
        assert(param->getNOptions() == eFilterDownscaleRows);
        param->appendOption(kParamFilterDownscaleOptionRows);
        assert(param->getNOptions() == eFilterDownscaleRowsCompat);
        param->appendOption(kParamFilterDownscaleOptionRowsCompat);
        assert(param->getNOptions() == eFilterDownscaleFeline);
        param->appendOption(kParamFilterDownscaleOptionFeline);
        assert(param->getNOptions() == eFilterDownscaleSupersampling);
        param->appendOption(kParamFilterDownscaleOptionSupersampling);
        assert(param->getNOptions() == eFilterDownscaleNone);
        param->appendOption(kParamFilterDownscaleOptionNone);
    }
    assert( param->getNOptions() == ofxsFilterDownscaleNOptions(options) );
    // (with Exact and Supersampling, a Rows, Rows (compat), Feline or None default is Exact)
    param->setDefault( ofxsFilterDownscaleIndex(defaultValue, options) );
    if (page) {
        page->addChild(*param);
    }
}

/*
   Maple code to compute the filters.

 # Mitchell, D. and A. Netravali, "Reconstruction Filters in Computer Graphics."
 # http://www.cs.utexas.edu/users/fussell/courses/cs384g/lectures/mitchell/Mitchell.pdf
 # Computer Graphics, Vol. 22, No. 4, pp. 221-228.
 # (B, C)
 # (1/3, 1/3) - Defaults recommended by Mitchell and Netravali
 # (1, 0) - Equivalent to the Cubic B-Spline
 # (0, 0.5) - Equivalent to the Catmull-Rom Spline
 # (0, C) - The family of Cardinal Cubic Splines
 # (B, 0) - Duff's tensioned B-Splines.
   unassign('Ip'):unassign('Ic'):unassign('In'):unassign('Ia'):
   unassign('Jp'):unassign('Jc'):unassign('Jn'):unassign('Ja'):
   P:= x -> ((12-9*B-6*C)*x**3 + (-18+12*B+6*C)*x**2+(6-2*B))/6;
   Q:= x -> ((-B-6*C)*x**3 + (6*B+30*C)*x**2 + (-12*B-48*C)*x + (8*B+24*C))/6;

   R := d -> Q(d+1)*Ip + P(d)*Ic + P(1-d) * In + Q(2-d)*Ia;

 # how does it perform on a linear function?
   R0 :=  d -> Q(d+1)*(Ic-1) + P(d)*Ic + P(1-d) * (Ic+1) + Q(2-d)*(Ic+2);

 # Cubic (cubic splines - depends only on In and Ic, derivatives are 0 at the center of each sample)
   collect(subs({B=0,C=0},R(d)),d);
   collect(subs({B=0,C=0},R0(d)),d);

 # Catmull-Rom / Keys / Hermite spline - gives linear func if input is linear
   collect(subs({B=0,C=0.5},R(d)),d);
   collect(subs({B=0,C=0.5},R0(d)),d);

 # Simon
   collect(subs({B=0,C=0.75},R(d)),d);
   collect(subs({B=0,C=0.75},R0(d)),d);

 # Rifman
   collect(subs({B=0,C=1.},R(d)),d);
   collect(subs({B=0,C=1.},R0(d)),d);

 # Mitchell - gives linear func if input is linear
   collect(subs({B=1/3, C=1/3},R(d)),d);
   collect(subs({B=1/3, C=1/3},R0(d)),d);

 # Parzen (Cubic B-spline) - gives linear func if input is linear
   collect(subs({B=1,C=0},R(d)),d);
   collect(subs({B=1,C=0},R0(d)),d);

 # Notch - gives linear func if input is linear
   collect(subs({B=3/2,C=-1/4},R(d)),d);
   collect(subs({B=3/2,C=-1/4},R0(d)),d);
 */
// Four doubles in one vector, for the 4 channels of a float RGBA pixel in ofxsFilterInterpolate2D: the 1D filters
// below take it as their sample type, and compute each lane with the same expression as a double (#303 stage 3).
// The compiler may fuse the multiply-adds of the vector and of the per-channel doubles differently, so the two agree
// within a few units in the last place, not bit for bit: functional_vector_identity compares them, with the
// compiler's default contraction and with -ffp-contract=fast. Enabled with clang, and
// with GCC on aarch64 and on x86 with AVX (without AVX, GCC passes these 32-byte vectors differently and notes it,
// -Wpsabi), but not on Windows (MinGW, Cygwin), whose GCC doesn't align the stack for 32-byte vectors (GCC bug
// 54412). MSVC, which has no vector extensions, GCC on Windows and GCC on x86 without AVX keep the per-channel
// doubles, as does any build with OFXS_FILTER_NO_D4 defined (functional_vector_identity's scalar build).
#if !defined(OFXS_FILTER_NO_D4) && \
    ( defined(__clang__) || \
      ( defined(__GNUC__) && !defined(_WIN32) && !defined(__CYGWIN__) && ( defined(__aarch64__) || defined(__AVX__) ) ) )
#define OFXS_FILTER_HAS_D4 1
typedef double OfxsFilterD4 __attribute__( (vector_size(4 * sizeof(double))) );
#endif

inline double
ofxsFilterClampVal(double I,
                   double Ic,
                   double In)
{
    double Imin = (std::min)(Ic, In);

    if (I < Imin) {
        return Imin;
    }
    double Imax = (std::max)(Ic, In);
    if (I > Imax) {
        return Imax;
    }

    return I;
}

// The sample types of the 1D filters below (and their 2D versions): double, and OfxsFilterD4 where it exists. A
// float or integer sample is not converted to double by a template, so it is refused instead of computed in
// its own type.
template <class T>
struct OfxsFilterSample : std::false_type {};
template <>
struct OfxsFilterSample<double> : std::true_type {};
#ifdef OFXS_FILTER_HAS_D4
template <>
struct OfxsFilterSample<OfxsFilterD4> : std::true_type {};
#endif

#ifdef OFXS_FILTER_HAS_D4
// ofxsFilterClampVal per lane
inline OfxsFilterD4
ofxsFilterClampVal(OfxsFilterD4 I,
                   OfxsFilterD4 Ic,
                   OfxsFilterD4 In)
{
    for (int c = 0; c < 4; ++c) {
        I[c] = ofxsFilterClampVal(I[c], Ic[c], In[c]);
    }

    return I;
}
#endif

// The limit of a linear formula of the samples (a weighted sum, a filter's interpolation, its clamps), every infinite
// sample being the same huge value M: f + m M, so that 0 x inf and inf - inf, which make a NaN in double, cancel
// as their limit does (a zero weight ignores its sample, opposite infinities of exactly equal weights cancel,
// otherwise the larger weight wins: weights that differ by a rounding leave the sign of that rounding), the
// convention of ofxsNonFinite.h's MergeLimit, restricted to degree 1 (the filters multiply samples by constants only).
// Unlike MergeLimit, a NaN sample is a valid input, which stays NaN. The filters compute on double and, only where
// that gave a NaN, again on OfxsFilterLimit (the cold path of their NaN tests).
class OfxsFilterLimit
{
public:
    OfxsFilterLimit(double v = 0.) // implicit, so that the formulas read as they do on doubles
        : _f( std::isinf(v) ? 0. : v )
        , _m( std::isinf(v) ? ( (v > 0.) ? 1. : -1. ) : 0. )
    {
    }

    OfxsFilterLimit& operator+=(const OfxsFilterLimit& y)
    {
        _f += y._f;
        _m += y._m;

        return *this;
    }

    friend OfxsFilterLimit operator+(OfxsFilterLimit x,
                                     const OfxsFilterLimit& y)
    {
        return x += y;
    }

    OfxsFilterLimit& operator-=(const OfxsFilterLimit& y)
    {
        _f -= y._f;
        _m -= y._m;

        return *this;
    }

    friend OfxsFilterLimit operator-(const OfxsFilterLimit& x,
                                     const OfxsFilterLimit& y)
    {
        return OfxsFilterLimit(x._f - y._f, x._m - y._m);
    }

    friend OfxsFilterLimit operator*(double k,
                                     const OfxsFilterLimit& x)
    {
        return OfxsFilterLimit(k * x._f, k * x._m);
    }

    friend OfxsFilterLimit operator*(const OfxsFilterLimit& x,
                                     double k)
    {
        return k * x;
    }

    friend OfxsFilterLimit operator/(const OfxsFilterLimit& x,
                                     double k)
    {
        return OfxsFilterLimit(x._f / k, x._m / k);
    }

    // the order of the limits (M before the finite part), false with a NaN, as on doubles, for std::min and std::max
    friend bool operator<(const OfxsFilterLimit& x,
                          const OfxsFilterLimit& y)
    {
        return !x.isNaN() && !y.isNaN() && ( (x._m < y._m) || ( (x._m == y._m) && (x._f < y._f) ) );
    }

    friend bool operator<=(const OfxsFilterLimit& x,
                           const OfxsFilterLimit& y)
    {
        return !(y < x) && !x.isNaN() && !y.isNaN();
    }

    bool isNaN() const
    {
        return std::isnan(_f) || std::isnan(_m);
    }

    // the limit: NaN from a NaN sample, +-inf where M remains, else the finite part
    double value() const
    {
        return isNaN() ? (_f + _m) : (_m > 0.) ? HUGE_VAL : (_m < 0.) ? -HUGE_VAL : _f;
    }

private:
    OfxsFilterLimit(double f,
                    double m)
        : _f(f)
        , _m(m)
    {
    }

    double _f; // the finite part
    double _m; // the coefficient of M
};

// The value of a sum computed on double or on OfxsFilterLimit
inline double
ofxsFilterLimitValue(double v)
{
    return v;
}

inline double
ofxsFilterLimitValue(const OfxsFilterLimit& v)
{
    return v.value();
}

inline bool
ofxsFilterIsNaN(double v)
{
    return std::isnan(v);
}

inline bool
ofxsFilterIsNaN(const OfxsFilterLimit& v)
{
    return v.isNaN();
}

// The n values from a set to v, without a loop: Apple clang turns a loop that stores a constant into a call to
// memset_pattern16, a call at every pixel of the Rows kernels (a fifth of their time with Clamp, measured)
template <class A, std::size_t... I>
ALWAYS_INLINE
void
ofxsFilterFillOf(A* a,
                 const A& v,
                 std::index_sequence<I...>)
{
    ( (a[I] = v), ... );
}

template <int n, class A>
ALWAYS_INLINE
void
ofxsFilterFill(A* a,
               const A& v)
{
    ofxsFilterFillOf( a, v, std::make_index_sequence<n>() );
}

// Whether one of the n values v (double or float) is NaN, in one test: their sum is NaN if one of them is, or if they
// hold opposite infinities, a false alarm after which the cold path finds no NaN value to replace. The sum adds the
// channels c and c + 2, the lanes of the vectors in which the loops keep them, so that the test doesn't make the
// compiler permute those lanes (testing each value lets it pair them into unordered comparisons, 0 with 3 and 1 with 2,
// and gather every load of the loop into that order)
template <int n, class T>
inline bool
ofxsFilterAnyNaN(const T* v)
{
    static_assert(std::is_floating_point<T>::value, "double or float");
    if constexpr (n == 4) {
        return std::isnan( (v[0] + v[2]) + (v[1] + v[3]) );
    } else {
        T s = v[0];
        for (int c = 1; c < n; ++c) {
            s += v[c];
        }

        return std::isnan(s);
    }
}

// Whether one of the n values v of a row (or of a run of pixels) is NaN: one scan, which vectorizes. Clang vectorizes
// the plain loop of bools and is fastest with it. GCC (13, -O3, x86-64) doesn't vectorize that loop, only an "or" of
// integer flags over independent lanes (8 here), which is 3 to 6 times as fast on a row of floats or doubles.
template <class T>
inline bool
ofxsFilterAnyNaN(const T* v,
                 size_t n)
{
#if defined(__clang__)
    bool nan = false;
    for (size_t i = 0; i < n; ++i) {
        nan |= std::isnan(v[i]);
    }

    return nan;
#else
    constexpr int kLanes = 8;
    int lane[kLanes] = {};
    size_t i = 0;
    for (; i + kLanes <= n; i += kLanes) {
        for (int j = 0; j < kLanes; ++j) {
            lane[j] |= (int)std::isnan(v[i + j]);
        }
    }
    int nan = 0;
    for (; i < n; ++i) {
        nan |= (int)std::isnan(v[i]);
    }
    for (int j = 0; j < kLanes; ++j) {
        nan |= lane[j];
    }

    return nan != 0;
#endif
}

template <int n>
inline bool
ofxsFilterAnyNaN(const OfxsFilterLimit* v)
{
    bool nan = false;
    for (int c = 0; c < n; ++c) {
        nan |= v[c].isNaN();
    }

    return nan;
}

// A sample x (a pixel value, a double, or already a limit) as a term of a sum of type A (double or OfxsFilterLimit)
template <class A, class T>
inline A
ofxsFilterAcc(const T& x)
{
    if constexpr ( std::is_same<T, OfxsFilterLimit>::value ) {
        return x;
    } else {
        return A( (double)x );
    }
}

// The result of a pass, given to the next pass as a sample: on doubles itself, on limits its limit (+-inf or finite), so
// that each pass of a separable render takes its own limit, whether it stores its results (two passes, the row buffer,
// Feline's lazy render) or not (per pixel)
inline double
ofxsFilterPassLimit(double v)
{
    return v;
}

inline OfxsFilterLimit
ofxsFilterPassLimit(const OfxsFilterLimit& v)
{
    return OfxsFilterLimit( v.value() );
}

// sums(OfxsFilterLimit(), args...), out of line: the cold path of a sum written once as a generic lambda on its type A
// (double, or OfxsFilterLimit), so that the hot function inlines only its double form
template <class F, class... Args>
NEVER_INLINE void
ofxsFilterLimitCall(const F& sums,
                    Args... args)
{
    sums(OfxsFilterLimit(), args...);
}

// ofxsFilterClampVal on the limits: a NaN stays NaN
inline OfxsFilterLimit
ofxsFilterClampVal(const OfxsFilterLimit& I,
                   const OfxsFilterLimit& Ic,
                   const OfxsFilterLimit& In)
{
    const OfxsFilterLimit Imin = (std::min)(Ic, In);
    if (I < Imin) {
        return Imin;
    }
    const OfxsFilterLimit Imax = (std::max)(Ic, In);
    if (Imax < I) {
        return Imax;
    }

    return I;
}

template <>
struct OfxsFilterSample<OfxsFilterLimit> : std::true_type {};

// ofxsFilterClipNegative on a limit
inline OfxsFilterLimit
ofxsFilterClipNegative(const OfxsFilterLimit& v)
{
    return (v < OfxsFilterLimit(0.)) ? OfxsFilterLimit(0.) : v;
}

// Bilinear and Cubic between the samples Ic and In at d. With limit (on double), where the formula gives a NaN, its
// limit on the samples' (OfxsFilterLimit): an infinite sample gives +-inf or a finite value, a NaN sample NaN. The
// renders compute without it, and test their pixel or row once (ofxsFilterInterpolate2D, Transform3x3TwoPassSteps).
template <class T, bool limit = true>
inline
T
ofxsFilterLinear(T Ic,
                 T In,
                 double d)
{
    static_assert(OfxsFilterSample<T>::value, "the samples are double, OfxsFilterD4 or OfxsFilterLimit");
    T I = Ic + d * (In - Ic);
    if constexpr ( limit && std::is_same<T, double>::value ) {
        if ( UNLIKELY( std::isnan(I) ) ) {
            I = ofxsFilterLinear<OfxsFilterLimit, false>(Ic, In, d).value();
        }
    }

    return I;
}

template <class T, bool limit = true>
inline
T
ofxsFilterCubic(T Ic,
                T In,
                double d,
                bool clamp)
{
    static_assert(OfxsFilterSample<T>::value, "the samples are double, OfxsFilterD4 or OfxsFilterLimit");
    T I = Ic + d * d * ( (-3 * Ic + 3 * In ) + d * (2 * Ic - 2 * In ) );
    if constexpr ( limit && std::is_same<T, double>::value ) {
        if ( UNLIKELY( std::isnan(I) ) ) {
            I = ofxsFilterCubic<OfxsFilterLimit, false>(Ic, In, d, false).value();
        }
    }

    if (clamp) {
        I = ofxsFilterClampVal(I, Ic, In);
    }

    return I;
}

// The cubic filters of Mitchell and Netravali, of 4 taps: Keys, Simon, Rifman, Mitchell, Parzen and Notch
constexpr bool
ofxsFilterIsBC(FilterEnum filter)
{
    return filter == eFilterKeys || filter == eFilterSimon || filter == eFilterRifman || filter == eFilterMitchell ||
           filter == eFilterParzen || filter == eFilterNotch;
}

// Their (B, C) parameters (the Maple code above): Keys (0, 1/2),
// Simon (0, 3/4), Rifman (0, 1), Mitchell (1/3, 1/3), Parzen (1, 0) and Notch (3/2, -1/4).
constexpr double
ofxsFilterBCParamB(FilterEnum filter)
{
    return (filter == eFilterMitchell) ? 1. / 3. : (filter == eFilterParzen) ? 1. : (filter == eFilterNotch) ? 1.5 : 0.;
}

constexpr double
ofxsFilterBCParamC(FilterEnum filter)
{
    return (filter == eFilterKeys) ? 0.5 : (filter == eFilterSimon) ? 0.75 : (filter == eFilterRifman) ? 1. :
           (filter == eFilterMitchell) ? 1. / 3. : (filter == eFilterNotch) ? -0.25 : 0.;
}

// The kernel of Mitchell and Netravali, its coefficients times 6: P(x) = (p3 x^3 + p2 x^2 + p0) / 6 for |x| < 1 and
// Q(x) = (q3 x^3 + q2 x^2 + q1 x + q0) / 6 for 1 <= |x| < 2 (ofxsFilterBCKernel).
struct OfxsFilterBCKernelCoefficients
{
    double p3, p2, p0, q3, q2, q1, q0;
};

constexpr OfxsFilterBCKernelCoefficients
ofxsFilterBCKernelCoefficientsOf(double B,
                                 double C)
{
    return { 12. - 9. * B - 6. * C, -18. + 12. * B + 6. * C, 6. - 2. * B,
             -B - 6. * C, 6. * B + 30. * C, -12. * B - 48. * C, 8. * B + 24. * C };
}

// The weights of the 4 taps of a (B, C) cubic filter as polynomials in the position d (t = 0 ... 3: the taps c - 1,
// c, c + 1 and c + 2, d the position from the tap c), the kernel at the distances 1 + d, d, 1 - d and 2 - d:
// - the taps c and c + 1, P(d) and P(1 - d): c[t][0] + c[t][1] d + c[t][2] d^2 + c[t][3] d^3;
// - the taps c - 1 and c + 2, Q(1 + d) and Q(2 - d), with Q(x) = (2 - x) (a x^2 + b x + e) since Q(2) = 0:
//   (1 - d) (c[0][0] + c[0][1] d + c[0][2] d^2) and d (c[3][0] + c[3][1] d + c[3][2] d^2), exactly 0 at d = 1 and
//   d = 0, as the kernel at the distance 2.
// With B = 0 (Keys, Simon, Rifman) every coefficient is exact, so that the weights are exactly 0, 1, 0, 0 at d = 0
// and 0, 0, 1, 0 at d = 1.
struct OfxsFilterBCPolynomials
{
    double c[4][4];
};

constexpr OfxsFilterBCPolynomials
ofxsFilterBCPolynomialsOf(double B,
                          double C)
{
    const OfxsFilterBCKernelCoefficients k = ofxsFilterBCKernelCoefficientsOf(B, C);
    const double p3 = k.p3 / 6., p2 = k.p2 / 6., p0 = k.p0 / 6.;
    const double a = -k.q3 / 6., b = 2. * a - k.q2 / 6., e = k.q0 / 12.;

    return { { { a + b + e, 2. * a + b, a, 0. }, // Q(1 + d) / (1 - d)
               { p0, 0., p2, p3 }, // P(d)
               { p3 + p2 + p0, -3. * p3 - 2. * p2, 3. * p3 + p2, -p3 }, // P(1 - d)
               { 4. * a + 2. * b + e, -4. * a - b, a, 0. } } }; // Q(2 - d) / d
}

// The weights w[0 ... 3] of the 4 taps c - 1, c, c + 1, c + 2 of a (B, C) cubic filter (Keys ... Notch) at the
// position d in [0, 1] from the tap c (w may have room for more taps: Transform3x3Axis). Every interpolation with
// these filters weighs its samples with them: the 1D filters below, the per-pixel interpolation
// (ofxsFilterInterpolate2D) and the two-pass render (Transform3x3AxisOf, in ofxsTransform3x3Processor.h), so that
// the paths agree within a few units in the last place.
template <FilterEnum filter, int N>
inline void
ofxsFilterBCWeights(double d,
                    double (&w)[N])
{
    static_assert(ofxsFilterIsBC(filter), "a (B, C) cubic filter, Keys ... Notch");
    static_assert(N >= 4, "room for the 4 taps");
    constexpr OfxsFilterBCPolynomials k =
        ofxsFilterBCPolynomialsOf( ofxsFilterBCParamB(filter), ofxsFilterBCParamC(filter) );
    w[0] = (1. - d) * ( k.c[0][0] + d * ( k.c[0][1] + d * k.c[0][2] ) );
    for (int t = 1; t < 3; ++t) {
        w[t] = k.c[t][0] + d * ( k.c[t][1] + d * ( k.c[t][2] + d * k.c[t][3] ) );
    }
    w[3] = d * ( k.c[3][0] + d * ( k.c[3][1] + d * k.c[3][2] ) );
}

// The weighted sum I of the N samples v with the weights w where it is NaN: if a sample is NaN, I; else its limit
// (OfxsFilterLimit: a zero weight ignores its sample, opposite infinities of exactly equal weights cancel, otherwise
// the larger weight wins), so that 0 x inf and inf - inf don't make a NaN: an infinite sample gives +-inf or a finite
// value, and only a NaN sample gives NaN. Never inlined: only non-finite data call it, and the interpolation's sums
// stay small.
template <int N>
NEVER_INLINE
double
ofxsFilterWeightedSumLimit(const double* w,
                           const double (&v)[N],
                           double I)
{
    OfxsFilterLimit s;
    for (int i = 0; i < N; ++i) {
        if ( std::isnan(v[i]) ) {
            return I;
        }
        s += w[i] * OfxsFilterLimit(v[i]);
    }

    return s.value();
}

#ifdef OFXS_FILTER_HAS_D4
// ofxsFilterWeightedSumLimit per lane of the vector kernel's sum I
template <int N>
NEVER_INLINE
OfxsFilterD4
ofxsFilterWeightedSumLimitD4(const double* w,
                             const OfxsFilterD4 (&v)[N],
                             OfxsFilterD4 I)
{
    for (int c = 0; c < 4; ++c) {
        if ( std::isnan(I[c]) ) {
            double vc[N];
            for (int i = 0; i < N; ++i) {
                vc[i] = v[i][c];
            }
            I[c] = ofxsFilterWeightedSumLimit<N>(w, vc, I[c]);
        }
    }

    return I;
}
#endif

// The weighted sum of the N samples v with the weights w (at least N of them), and with clamp, clamped to the range
// of the two nearest samples (v[N / 2 - 1] and v[N / 2]): each 1D interpolation of the (B, C) cubic and the
// sinc-based filters. With limit, where the sum is NaN, its limit (ofxsFilterWeightedSumLimit). The renders sum
// without limit, test their result once, and sum again with limit where it is NaN (ofxsFilterSeparable2D,
// Transform3x3TwoPassSteps), so that the test stays out of their inner loops.
template <int N, bool clamp, bool limit, class T>
ALWAYS_INLINE
T
ofxsFilterWeightedSum(const double* w,
                      const T (&v)[N])
{
    T I = w[0] * v[0];
    for (int i = 1; i < N; ++i) {
        I += w[i] * v[i];
    }
    if constexpr (limit) {
        if constexpr ( std::is_same<T, double>::value ) {
            if ( UNLIKELY( std::isnan(I) ) ) {
                I = ofxsFilterWeightedSumLimit<N>(w, v, I);
            }
        }
#ifdef OFXS_FILTER_HAS_D4
        else {
            // OfxsFilterD4: the sum of the lanes is NaN if one of them is (or if they hold opposite infinities)
            const double lanes = (I[0] + I[1]) + (I[2] + I[3]);
            if ( UNLIKELY( std::isnan(lanes) ) ) {
                I = ofxsFilterWeightedSumLimitD4<N>(w, v, I);
            }
        }
#endif
    }
    if constexpr (clamp) {
        I = ofxsFilterClampVal(I, v[N / 2 - 1], v[N / 2]);
    }

    return I;
}

// The (B, C) cubic filter on the samples Ip, Ic, In, Ia (the taps c - 1 ... c + 2) at the position d from Ic. With
// clamp, the filters that have negative weights (ofxsFilterUsesClamp: not Parzen and Notch) are clamped to the
// range of Ic and In.
template <FilterEnum filter, class T>
inline
T
ofxsFilterBC(T Ip,
             T Ic,
             T In,
             T Ia,
             double d,
             bool clamp)
{
    static_assert(OfxsFilterSample<T>::value, "the samples are double or OfxsFilterD4");
    double w[4];
    ofxsFilterBCWeights<filter>(d, w);
    const T v[4] = { Ip, Ic, In, Ia };

    return ( ofxsFilterUsesClamp(filter) && clamp ) ? ofxsFilterWeightedSum<4, true, true>(w, v) :
           ofxsFilterWeightedSum<4, false, true>(w, v);
}

// The (B, C) cubic filters by name (public since Natron 2.5.0)
template <class T>
inline T
ofxsFilterKeys(T Ip,
               T Ic,
               T In,
               T Ia,
               double d,
               bool clamp)
{
    return ofxsFilterBC<eFilterKeys>(Ip, Ic, In, Ia, d, clamp);
}

template <class T>
inline T
ofxsFilterSimon(T Ip,
                T Ic,
                T In,
                T Ia,
                double d,
                bool clamp)
{
    return ofxsFilterBC<eFilterSimon>(Ip, Ic, In, Ia, d, clamp);
}

template <class T>
inline T
ofxsFilterRifman(T Ip,
                 T Ic,
                 T In,
                 T Ia,
                 double d,
                 bool clamp)
{
    return ofxsFilterBC<eFilterRifman>(Ip, Ic, In, Ia, d, clamp);
}

template <class T>
inline T
ofxsFilterMitchell(T Ip,
                   T Ic,
                   T In,
                   T Ia,
                   double d,
                   bool clamp)
{
    return ofxsFilterBC<eFilterMitchell>(Ip, Ic, In, Ia, d, clamp);
}

template <class T>
inline T
ofxsFilterParzen(T Ip,
                 T Ic,
                 T In,
                 T Ia,
                 double d,
                 bool clamp)
{
    return ofxsFilterBC<eFilterParzen>(Ip, Ic, In, Ia, d, clamp);
}

template <class T>
inline T
ofxsFilterNotch(T Ip,
                T Ic,
                T In,
                T Ia,
                double d,
                bool clamp)
{
    return ofxsFilterBC<eFilterNotch>(Ip, Ic, In, Ia, d, clamp);
}

/////////////////////////////////////////////////
// 1D KERNELS
/////////////////////////////////////////////////

// The radius of the sinc-based filters, as a constant expression (array sizes); ofxsFilterRadius()
// gives the same for them.
constexpr int
ofxsFilterSincRadius(FilterEnum filter)
{
    return (filter == eFilterLanczos6) ? 3 : 2;
}

// The radius of the 1D kernel of a filter (its support is (-radius, radius)), in pixels, at scale 1.
// Impulse and Box are not kernel filters (0). A constant expression (the tap arrays of Rows).
constexpr int
ofxsFilterRadius(FilterEnum filter)
{
    switch (filter) {
    case eFilterImpulse:
    case eFilterBox:
        return 0;
    case eFilterBilinear:
    case eFilterCubic:
        return 1;
    case eFilterKeys:
    case eFilterSimon:
    case eFilterRifman:
    case eFilterMitchell:
    case eFilterParzen:
    case eFilterNotch:
        return 2;
    case eFilterLanczos4:
    case eFilterLanczos6:
    case eFilterSinc4:
        return ofxsFilterSincRadius(filter);
    }

    return 0;
}

// How far beyond the edge of a source image surrounded by black the filter is non-zero, in source
// pixels (it reads R pixel centres on either side of the sample position). 0 for Impulse and Box, 0.5 for
// Bilinear and Cubic (2 taps), 1.5 for the bicubic filters (4 taps), R - 0.5 for the sinc filters
// (2R taps), as ofxsFilterExpandRoI expands the source RoI. Used by the Black Outside RoD of Transform3x3.
inline double
ofxsFilterSupport(FilterEnum filter)
{
    const int radius = ofxsFilterRadius(filter);

    return (radius > 0) ? (radius - 0.5) : 0.;
}

// sin(pi x) / (pi x): exactly 1 at 0 and 0 at the other integers. In double, sin(pi k) is about 1.2e-16 k,
// not 0, which gave the neighbours of an integer position weights of about 1e-17 (#317).
inline double
ofxsFilterSinc(double x)
{
    if (x == 0.) {
        return 1.;
    }
    if ( x == std::floor(x) ) {
        return 0.;
    }
    const double px = OFXS_PI * x;

    return std::sin(px) / px;
}

// The Mitchell-Netravali (B, C) cubic, of radius 2 (see the Maple code above).
inline double
ofxsFilterBCKernel(double B,
                   double C,
                   double x)
{
    const OfxsFilterBCKernelCoefficients k = ofxsFilterBCKernelCoefficientsOf(B, C);
    const double ax = std::abs(x);

    if (ax < 1.) {
        return (k.p3 * ax * ax * ax + k.p2 * ax * ax + k.p0) / 6.;
    }
    if (ax < 2.) {
        return (k.q3 * ax * ax * ax + k.q2 * ax * ax + k.q1 * ax + k.q0) / 6.;
    }

    return 0.;
}

// The weight of a filter's 1D kernel at the distance x (in pixels, at scale 1) from the sample position:
// the same weights as the interpolation formulas above (ofxsFilterLinear() to ofxsFilterNotch()), and
// the sinc-based filters.
inline double
ofxsFilterKernel(FilterEnum filter,
                 double x)
{
    const double ax = std::abs(x);

    switch (filter) {
    case eFilterImpulse:
    case eFilterBox:
        return (ax < 0.5) ? 1. : 0.;
    case eFilterBilinear:
        return (ax < 1.) ? 1. - ax : 0.;
    case eFilterCubic:
        return (ax < 1.) ? 1. + ax * ax * (-3. + 2. * ax) : 0.;
    case eFilterKeys:
    case eFilterSimon:
    case eFilterRifman:
    case eFilterMitchell:
    case eFilterParzen:
    case eFilterNotch:
        return ofxsFilterBCKernel(ofxsFilterBCParamB(filter), ofxsFilterBCParamC(filter), ax);
    case eFilterLanczos4:
        return (ax < 2.) ? ofxsFilterSinc(ax) * ofxsFilterSinc(ax / 2.) : 0.;
    case eFilterLanczos6:
        return (ax < 3.) ? ofxsFilterSinc(ax) * ofxsFilterSinc(ax / 3.) : 0.;
    case eFilterSinc4:
        return (ax < 2.) ? ofxsFilterSinc(ax) : 0.;
    }

    return 0.;
}

// The rotation of the unit vector (c, s) = (cos a, sin a) by the angle of (dc, ds): (cos(a + d), sin(a + d)), the
// angle-addition formulas
inline void
ofxsFilterRotate(double dc,
                 double ds,
                 double* c,
                 double* s)
{
    const double s1 = *s * dc + *c * ds;
    *c = *c * dc - *s * ds;
    *s = s1;
}

// cos(m pi / R) and sin(m pi / R) for the radii R = 2 and 3 of the sinc-based filters and any integer m: exact
// constants, so that the window's sine at each tap adds one rounding, not those of a cos and sin of m pi / R
constexpr double
ofxsFilterCosPiOver(int m,
                    int R)
{
    constexpr double kCos2[4] = { 1., 0., -1., 0. };
    constexpr double kCos3[6] = { 1., 0.5, -0.5, -1., -0.5, 0.5 };
    const int i = ( (m % (2 * R)) + 2 * R ) % (2 * R);

    return (R == 2) ? kCos2[i] : kCos3[i];
}

constexpr double
ofxsFilterSinPiOver(int m,
                    int R)
{
    constexpr double h = 0.86602540378443864676; // sqrt(3) / 2
    constexpr double kSin2[4] = { 0., 1., 0., -1. };
    constexpr double kSin3[6] = { 0., h, h, 0., -h, -h };
    const int i = ( (m % (2 * R)) + 2 * R ) % (2 * R);

    return (R == 2) ? kSin2[i] : kSin3[i];
}

// The 2R weights of a sinc-based filter (R = ofxsFilterSincRadius(filter)) at the taps c-R+1 ... c+R,
// for a sample at c + d (0 <= d <= 1, in pixels from the centre of the tap c). The truncated kernels do
// not sum to 1: the weights are divided by their sum, as in ofxsFilterInterpolate2DPrefilter(), so that a
// constant image is unchanged. This is continuous and symmetric in d, and at an integer position (d = 0 or
// 1) the weights are exactly 1 and 0 (no change without movement, as ofxsFilterSinc).
// The weights at 1 - d are those at d in the reverse order: they are computed at e = min(d, 1 - d), where the taps
// are at the distances x = e + m, m = R - 1 - k, from the sample. Their sines follow from those of e (#427): sin(pi x)
// is (-1)^m sin(pi e), and the Lanczos window's sin(pi x / R) is sin(pi e / R + m pi / R), so that an axis costs one
// sine and cosine instead of 2R or 4R sines; the tap at x = e, where the kernel divides the sines by x, gets them
// directly.
template <FilterEnum filter>
void
ofxsFilterSincWeights(double d,
                      double w[2 * ofxsFilterSincRadius(filter)])
{
    constexpr int R = ofxsFilterSincRadius(filter);
    static_assert( (R == 2) || (R == 3), "ofxsFilterCosPiOver and ofxsFilterSinPiOver know the radii 2 and 3" );
    constexpr bool lanczos = (filter != eFilterSinc4);
    // the weights at d > 1/2 are those at 1 - d reversed: at e <= 1/2 the tap nearest the sample is at x = e, where
    // the kernel divides its sines by x and they are computed directly, not stepped to
    const bool mirror = (d > 0.5);
    const double e = mirror ? 1. - d : d;
    if (e == 0.) {
        // at a tap
        for (int k = 0; k < 2 * R; ++k) {
            w[k] = 0.;
        }
        w[mirror ? R : R - 1] = 1.;

        return;
    }
    // sin(pi e), and with Lanczos the window's angle a = pi e / R: sin(pi e) = sin(R a)
    double ca = 1.;
    double sa = 0.;
    double s = 0.;
    if (lanczos) {
        ca = std::cos(OFXS_PI * e / R);
        sa = std::sin(OFXS_PI * e / R);
        double c = ca;
        s = sa;
        for (int r = 1; r < R; ++r) {
            ofxsFilterRotate(ca, sa, &c, &s);
        }
    } else {
        s = std::sin(OFXS_PI * e);
    }
    double sum = 0.;
    for (int k = 0; k < 2 * R; ++k) {
        const int m = R - 1 - k;
        const double x = e + m;
        const double px = OFXS_PI * x;
        const double sx = (m % 2 == 0) ? s : -s; // sin(pi x)
        double v = 0.;
        if (lanczos) {
            const double sxR = sa * ofxsFilterCosPiOver(m, R) + ca * ofxsFilterSinPiOver(m, R); // sin(pi x / R)
            // px * px doesn't underflow: e is 0 (above) or a pixel coordinate's fraction, at least 2^-53
            v = (R * sx * sxR) / (px * px);
        } else {
            v = sx / px;
        }
        w[mirror ? 2 * R - 1 - k : k] = v;
        sum += v;
    }
    // sum > 0: the two nearest taps have weights > 0.6 and the others sum to more than -0.4
    for (int k = 0; k < 2 * R; ++k) {
        w[k] /= sum;
    }
}


/////////////////////////////////////////////////
// BOX FILTER START
/////////////////////////////////////////////////

/// @brief Add to vector v the integral of the signal contained in l, seen as piecewise constant, from x1 to x2.
/// x = 0 corresponds to the left of the first pixel, x = 1 corresponds to the right of the first pixel / left of the second pixel
/// V is float, or OfxsFilterLimit on the cold path of a NaN made from infinite samples (ofxsFilterIntegrate2dLimit).
///
template <class PIX, class V = float>
void
ofxsFilterIntegrate1d(const PIX* l, // pointer to data start
                      const size_t nsamples,  // number of samples in the line
                      const size_t stride, // increment from one data point to the next
                      const size_t depth, // dimension of each sample, also the dimension of result vector v
                      const double x1,
                      const double x2,
                      const bool zeroOutside, // if true, outside of the data is zero. If false, use Neumann boundary conditions (outside is the closest data point)
                      V *v) // vector of dimension depth containing the result
{
    assert(x2 >= x1);
    assert(stride >= depth);
    // an interval wholly outside the data: zero, or the closest data point times its length
    // (the code below would add a whole edge pixel, and the Neumann border from the data's end)
    if ( (x2 < 0.) || (nsamples <= x1) ) {
        if (!zeroOutside) {
            const PIX* edge = (x2 < 0.) ? l : &l[(nsamples - 1) * stride];
            for (size_t j = 0; j < depth; ++j) {
                v[j] += ofxsFilterAcc<V>(edge[j]) * static_cast<float>(x2 - x1);
            }
        }

        return;
    }
    size_t ifirst, ilast; // index of the first/last pixel
    double fracfirst, fraclast; // fraction to remove from the first/last pixel
    if (x1 < 0.) {
        ifirst = 0;
        fracfirst = 0.;
    } else if (nsamples <= x1) {
        ifirst = nsamples - 1;
        fracfirst = 0.;
    } else {
        ifirst = (size_t)floor(x1);
        fracfirst = x1 - ifirst;
    }
    if (x2 < 0.) {
        ilast = 0;
        fraclast = 0.;
    } else if (nsamples <= x2) {
        ilast = nsamples - 1;
        fraclast = 0.;
    } else {
        ilast =  (size_t)floor(x2);
        fraclast = ilast + 1 - x2;
    }
    // start border condition
    if (x1 < ifirst && !zeroOutside) {
        for (size_t j = 0; j < depth; ++j) {
            v[j] += ofxsFilterAcc<V>(l[ifirst * stride + j]) * (float)(ifirst-x1);
        }
    }
    // pre-subtract partial first pixel
    if (fracfirst > 0.) {
        for (size_t j = 0; j < depth; ++j) {
            v[j] -= ofxsFilterAcc<V>(l[ifirst * stride + j]) * (float)fracfirst;
        }
    }
    // sum all covered pixels
    for (size_t i = ifirst; i <= ilast; ++i) {
        for (size_t j = 0; j < depth; ++j) {
            v[j] += ofxsFilterAcc<V>(l[i * stride + j]);
        }
    }
    // subtract partial last pixel
    if (fraclast > 0.) {
        for (size_t j = 0; j < depth; ++j) {
            v[j] -= ofxsFilterAcc<V>(l[ilast * stride + j]) * (float)fraclast;
        }
    }
    // end border condition
    if (x2 > nsamples && !zeroOutside) {
        for (size_t j = 0; j < depth; ++j) {
            v[j] += ofxsFilterAcc<V>(l[ilast * stride + j]) * (float)(x2 - nsamples);
        }
    }
}

/// @brief Compute the mean of the signal contained in l, seen as piecewise constant, in the rectangular area delimited by x1, x2, y1, y2.
/// x = 0 corresponds to the left of the first pixel, x = 1 corresponds to the right of the first pixel / left of the second pixel
///
/// Strides are in PIX units. The x stride is positive (OFX pixel bytes are); the y stride is signed, since OFX row
/// bytes may be negative (kOfxImagePropRowBytes), and must not be 0 unless there is a single line.
///
template <class PIX, class V = float>
void
ofxsFilterIntegrate2d(const PIX* a, // pointer to the first sample of line 0 (not the lowest address if aystride < 0)
                      const size_t awidth,  // width of the array
                      const size_t aheight,  // height of the array
                      const size_t axstride, // increment from one data point to the next (must be >= depth)
                      const std::ptrdiff_t aystride, // increment from one data line to the next (usually awidth * axstride; may be negative, as kOfxImagePropRowBytes, but not 0 unless aheight == 1)
                      const size_t depth, // dimension of each sample, also the dimension of result vector v
                      const OfxRectD& area,
                      const bool zeroOutside, // if true, outside of the data is zero. If false, use Neumann boundary conditions (outside is the closest data point)
                      V *p, // temporary storage of size depth
                      V *v) // vector of dimension depth containing the result
{
    double x1 = area.x1;
    double y1 = area.y1;
    double x2 = area.x2;
    double y2 = area.y2;
    assert(y2 >= y1);
    // an area wholly above or below the data: zero, or the closest line times its height
    if ( (y2 < 0.) || (aheight <= y1) ) {
        if (!zeroOutside) {
            const size_t iedge = (y2 < 0.) ? 0 : aheight - 1;
            for (size_t j = 0; j < depth; ++j) {
                p[j] = 0.;
            }
            ofxsFilterIntegrate1d(&a[static_cast<std::ptrdiff_t>(iedge) * aystride], awidth, axstride, depth, x1, x2, zeroOutside, p);
            for (size_t j = 0; j < depth; ++j) {
                v[j] += p[j] * static_cast<float>(y2 - y1);
            }
        }

        return;
    }
    size_t ifirst, ilast; // index of the first/last line
    double fracfirst, fraclast; // fraction to remove from the first/last line
    if (y1 < 0.) {
        ifirst = 0;
        fracfirst = 0.;
    } else if (aheight <= y1) {
        ifirst = aheight - 1;
        fracfirst = 0.;
    } else {
        ifirst = (size_t)floor(y1);
        fracfirst = y1 - ifirst;
    }
    if (y2 < 0.) {
        ilast = 0;
        fraclast = 0.;
    } else if (aheight <= y2) {
        ilast = aheight - 1;
        fraclast = 0.;
    } else {
        ilast =  (size_t)floor(y2);
        fraclast = ilast + 1 - y2;
    }

    // compute result for first line
    for (size_t j = 0; j < depth; ++j) {
        p[j] = 0.;
    }
    ofxsFilterIntegrate1d(&a[static_cast<std::ptrdiff_t>(ifirst) * aystride], awidth, axstride, depth, x1, x2, zeroOutside, p);
    // start border condition
    if (y1 < ifirst && !zeroOutside) {
        for (size_t j = 0; j < depth; ++j) {
            v[j] += p[j] * (float)(ifirst - y1);
        }
    }
    // subtract partial first line
    if (fracfirst > 0.) {
        for (size_t j = 0; j < depth; ++j) {
            v[j] -= p[j] * (float)fracfirst;
        }
    }
    // sum all covered lines
    // first line
    for (size_t j = 0; j < depth; ++j) {
        v[j] += p[j];
    }
    // all lines except first and last
    for (size_t i = ifirst + 1; i < ilast; ++i) {
        // (results accumulates in v)
        ofxsFilterIntegrate1d(&a[static_cast<std::ptrdiff_t>(i) * aystride], awidth, axstride, depth, x1, x2, zeroOutside, v);
    }
    // last line
    if (ilast > ifirst) { // (if equal, the result is already in p)
        for (size_t j = 0; j < depth; ++j) {
            p[j] = 0.;
        }
        ofxsFilterIntegrate1d(&a[static_cast<std::ptrdiff_t>(ilast) * aystride], awidth, axstride, depth, x1, x2, zeroOutside, p);
        for (size_t j = 0; j < depth; ++j) {
            v[j] += p[j];
        }
    }
    // subtract partial last pixel
    if (fraclast > 0.) {
        for (size_t j = 0; j < depth; ++j) {
            v[j] -= p[j] * (float)fraclast;
        }
    }
    // end border condition
    if (y2 > aheight && !zeroOutside) {
        for (size_t j = 0; j < depth; ++j) {
            v[j] += p[j] * (float)(y2 - aheight);
        }
    }
}

// The cold path of a NaN mean over area (ofxsFilterIntegrate2d divided by s), made from infinite samples (whole pixels
// added, partial ones subtracted: inf - inf): the integral again on the limits (OfxsFilterLimit), and only the NaN
// values of v replaced by their limit. A NaN sample stays NaN.
template <class PIX>
NEVER_INLINE
void
ofxsFilterIntegrate2dLimit(const PIX* a,
                           const size_t awidth,
                           const size_t aheight,
                           const size_t axstride,
                           const std::ptrdiff_t aystride,
                           const size_t depth,
                           const OfxRectD& area,
                           const bool zeroOutside,
                           const double s, // the normalisation
                           float *v)
{
    std::vector<OfxsFilterLimit> p(depth), w(depth);
    ofxsFilterIntegrate2d(a, awidth, aheight, axstride, aystride, depth, area, zeroOutside, p.data(), w.data());
    for (size_t k = 0; k < depth; ++k) {
        if ( std::isnan(v[k]) ) {
            v[k] = static_cast<float>( (w[k] / s).value() );
        }
    }
}

/// @brief resize the area from image a indicated by from and put it in image b at to.
/// If @param from is partially outside of a, pixels are considered to be black and transparent if zeroOutside is true,
/// else they take the value of the closest pixel in a.
/// The @param to may be partially or wholly outside of b (nothing is drawn outside b).
template <class PIX>
void
ofxsFilterResize2d(const PIX* a, // pointer to the first sample of line 0 (not the lowest address if aystride < 0)
                   const size_t awidth,  // number of samples in the line
                   const size_t aheight,  // number of samples in the line
                   const size_t axstride, // increment from one data point to the next (must be >= depth)
                   const std::ptrdiff_t aystride, // increment from one data line to the next (usually awidth * axstride; may be negative, as kOfxImagePropRowBytes, but not 0 unless aheight == 1)
                   const size_t depth, // dimension of each sample, also the dimension of result vector v
                   const OfxRectD& from,
                   const bool zeroOutside, // if true, outside of the data is zero (Dirichlet boundary conditions). If false, outside is the closest data point (Neumann boundary conditions).
                   float* b, // pointer to the first sample of output line 0 (not the lowest address if bystride < 0)
                   const size_t bwidth,  // number of samples in the line
                   const size_t bheight,  // number of samples in the line
                   const size_t bxstride, // increment from one data point to the next (must be >= depth)
                   const std::ptrdiff_t bystride, // increment from one output line to the next (may be negative, but not 0 unless bheight == 1)
                   const OfxRectI& to)

{
    if ( (awidth == 0) || (aheight == 0) || (bwidth == 0) || (bheight == 0) ||
         !(from.x2 > from.x1) || !(from.y2 > from.y1) || !std::isfinite(from.x2 - from.x1) || !std::isfinite(from.y2 - from.y1) ||
         (to.x2 <= to.x1) || (to.y2 <= to.y1) ) {
        // nothing to draw: an empty source or destination (e.g. an image with empty bounds) would
        // give 0/0 below, and out-of-bounds reads; and a source area that is not finite (NaN or infinite) can't be
        // indexed
        return;
    }
    assert(axstride > 0 && (aystride != 0 || aheight == 1) && depth > 0);
    assert(bxstride > 0 && (bystride != 0 || bheight == 1));
    double x1 = from.x1;
    double y1 = from.y1;
    double x2 = from.x2;
    double y2 = from.y2;
    assert(x2 >= x1);
    assert(y2 >= y1);
    int ox1 = to.x1;
    int oy1 = to.y1;
    int ox2 = to.x2;
    int oy2 = to.y2;
    assert(ox2 > ox1);
    assert(oy2 > oy1);
    // pixel factor
    double vwidth = (x2 - x1) / (ox2 - ox1);
    double vheight = (y2 - y1) / (oy2 - oy1);

    // adjust output to valid areas of b
    if (ox1 < 0) {
        x1 -= vwidth * ox1;
        ox1 = 0;
    }
    if (ox2 > (int)bwidth) {
        ox2 = (int)bwidth;
    }
    if (ox2 <= ox1) {
        // nothing to draw: the target is wholly outside b
        return;
    }
    if (oy1 < 0) {
        y1 -= vheight * oy1;
        oy1 = 0;
    }
    if (oy2 > (int)bheight) {
        oy2 = (int)bheight;
    }
    if (oy2 <= oy1) {
        // nothing to draw: the target is wholly outside b
        return;
    }

    float *p = new float[depth];
    // #pragma parallel for
    for (int j = oy1; j < oy2; ++j) {
        OfxRectD area;
        area.y1 = y1 + (j - oy1) * vheight;
        area.y2 = area.y1 + vheight;
        for (int i = ox1; i < ox2; ++i) {
            area.x1 = x1 + (i - ox1) * vwidth;
            area.x2 = area.x1 + vwidth;
            // compute one pixel of the resized image
            float *v = &b[j * bystride + i * static_cast<std::ptrdiff_t>(bxstride)]; // signed: bystride may be negative
            // zero the result, since integrate_2d accumulates
            for (size_t k = 0; k < depth; ++k) {
                v[k] = 0.;
            }
            ofxsFilterIntegrate2d(a, awidth, aheight, axstride, aystride, depth,
                                  area,
                                  zeroOutside,
                                  p,
                                  v);
            // normalize by the surface of the pixel
            bool nan = false;
            for (size_t k = 0; k < depth; ++k) {
                v[k] = static_cast<float>( v[k] / (vwidth * vheight) ); // (the division in double)
                nan |= std::isnan(v[k]);
            }
            if ( UNLIKELY(nan) ) {
                ofxsFilterIntegrate2dLimit(a, awidth, aheight, axstride, aystride, depth, area, zeroOutside, vwidth * vheight, v);
            }
        }
    }
    delete [] p;
}

/////////////////////////////////////////////////
// BOX FILTER END
/////////////////////////////////////////////////


#define OFXS_APPLY4(f, j) T I ## j = f(Ip ## j, Ic ## j, In ## j, Ia ## j, dx, clamp)

#define OFXS_CUBIC2D(f)                                      \
    template <class T>                                      \
    inline                                           \
    T                                                       \
    f ## 2D (T Ipp, T Icp, T Inp, T Iap, \
             T Ipc, T Icc, T Inc, T Iac, \
             T Ipn, T Icn, T Inn, T Ian, \
             T Ipa, T Ica, T Ina, T Iaa, \
             double dx, double dy, bool clamp)               \
    {                                                       \
        OFXS_APPLY4(f, p); OFXS_APPLY4(f, c); OFXS_APPLY4(f, n); OFXS_APPLY4(f, a); \
        return f(Ip, Ic, In, Ia, dy, clamp);            \
    }

OFXS_CUBIC2D(ofxsFilterKeys);
OFXS_CUBIC2D(ofxsFilterSimon);
OFXS_CUBIC2D(ofxsFilterRifman);
OFXS_CUBIC2D(ofxsFilterMitchell);
OFXS_CUBIC2D(ofxsFilterParzen);
OFXS_CUBIC2D(ofxsFilterNotch);

#undef OFXS_CUBIC2D
#undef OFXS_APPLY4

#ifdef OFXS_FILTER_HAS_D4
// The 4 samples of a float RGBA pixel as one vector
inline OfxsFilterD4
ofxsFilterLoadD4(const float* p)
{
    return OfxsFilterD4{ p[0], p[1], p[2], p[3] };
}
#endif

// Component c of p, or 0 if p is NULL (public since Natron 2.5.0; no longer used here)
template <class PIX>
PIX
ofxsGetPixComp(const PIX* p,
               int c)
{
    return p ? p[c] : PIX();
}

// Macros used in ofxsFilterInterpolate2D
// floor(v) as an int, for a source pixel coordinate, clamped to [INT_MIN + 1, INT_MAX - 2] so
// that the neighbours used by the filters (-1, +1, +2) stay defined: unchanged wherever the old
// conversion was defined. Beyond (e.g. near the horizon of a strong perspective, where the old
// conversion was undefined and x86 and arm64 picked different pixels) and for NaN, the value is
// clamped, which is outside any image: black, or the edge pixel with Black Outside off.
inline int
ofxsFloorToPixel(double v)
{
    const double f = std::floor(v);

    if ( (f > -2147483647.) && (f < 2147483645.) ) {
        return (int)f;
    }

    return (f >= 2147483645.) ? 2147483645 : -2147483647;
}

// The pixel that contains the source position v, for the nearest-pixel filters (Impulse, and Box where it
// magnifies): pixel i covers [i, i+1). A position within 1e-9 pixel of a pixel edge is taken as on the
// edge: the rounding of the transform (e.g. a pixel aspect ratio of 16/15 that is not exact in a double)
// would otherwise put an exact tie on either side, e.g. 23.999999999999996 instead of 24 for a rotation
// by 90 degrees (openfx-misc#492). The tolerance is absolute, in pixels: the spacing of doubles is below it
// up to |v| = 2^23 (about 8e6), which covers image coordinates; don't reuse it for larger values, where it
// would snap nothing but exact integers.
inline int
ofxsNearestPixel(double v)
{
    const double r = std::round(v);

    return ofxsFloorToPixel( (std::abs(v - r) < 1e-9) ? r : v ); // NaN and infinities: unchanged
}

#define OFXS_CLAMPXY(m) \
    m ## x = (std::max)( srcImg->getBounds().x1, (std::min)(m ## x, srcImg->getBounds().x2 - 1) ); \
    m ## y = (std::max)( srcImg->getBounds().y1, (std::min)(m ## y, srcImg->getBounds().y2 - 1) )

// The addresses P[j][i] of the N x N taps (tx[i], ty[j]) of srcImg, whose pixels are nComponents PIX; tx and ty each go
// up by 1 from tap to tap, or stay where they are clamped to the bounds. False if no tap is inside the image. A tap
// outside the image (or in an image without pixels) points to a black pixel, so that none is NULL; taps all inside
// follow from the first, without a bounds check per tap. Inlined (as are ofxsFilterLinearCubic2D() and
// ofxsFilterSeparable2D(), so that the taps stay in registers), getPixelAddress() first and the taps compared as int:
// each was measured faster with clang.
template <class PIX, int nComponents, int N>
ALWAYS_INLINE
bool
ofxsFilterTapAddresses(const OFX::Image* srcImg,
                       const int (&tx)[N],
                       const int (&ty)[N],
                       const PIX* (&P)[N][N])
{
    assert(srcImg->getPixelComponentCount() == nComponents);
    for (int i = 0; i + 1 < N; ++i) {
        assert(tx[i + 1] - tx[i] == 0 || tx[i + 1] - tx[i] == 1);
        assert(ty[i + 1] - ty[i] == 0 || ty[i + 1] - ty[i] == 1);
    }
    static constexpr PIX black[nComponents] = {};
    const PIX* first = (const PIX*)srcImg->getPixelAddress(tx[0], ty[0]); // NULL outside the bounds or without pixels
    const OfxRectI& b = srcImg->getBounds();

    // (the first and the last taps inside: their differences don't overflow)
    if ( first && (tx[N - 1] < b.x2) && (ty[N - 1] < b.y2) &&
         (tx[N - 1] - tx[0] == N - 1) && (ty[N - 1] - ty[0] == N - 1) ) {
        for (int j = 0; j < N; ++j) {
            // (row bytes may be negative)
            const PIX* r = (const PIX*)( (const char*)first + j * (std::ptrdiff_t)srcImg->getRowBytes() );
            for (int i = 0; i < N; ++i) {
                P[j][i] = r + i * nComponents;
            }
        }

        return true;
    }
    bool any = false;
    for (int j = 0; j < N; ++j) {
        for (int i = 0; i < N; ++i) {
            const PIX* p = (const PIX*)srcImg->getPixelAddress(tx[i], ty[j]);
            any = any || p;
            P[j][i] = p ? p : black;
        }
    }

    return any;
}

// Component c of the tap p as a double; with T = OfxsFilterD4, the 4 components of a float RGBA tap at once
template <class T, class PIX>
inline T
ofxsFilterTap(const PIX* p,
              int c)
{
#ifdef OFXS_FILTER_HAS_D4
    if constexpr ( std::is_same<T, OfxsFilterD4>::value ) {
        return ofxsFilterLoadD4(p);
    } else
#endif
    {
        return p[c];
    }
}

// Bilinear or Cubic on the 2 x 2 taps P of ofxsFilterTapAddresses(), at (dx, dy) from the first: component c, or with
// T = OfxsFilterD4 the 4 components at once
template <FilterEnum filter, class T, class PIX>
ALWAYS_INLINE
T
ofxsFilterLinearCubic2D(const PIX* const (&P)[2][2],
                        int c,
                        double dx,
                        double dy,
                        bool clamp)
{
    const T Icc = ofxsFilterTap<T>(P[0][0], c);
    const T Inc = ofxsFilterTap<T>(P[0][1], c);
    const T Icn = ofxsFilterTap<T>(P[1][0], c);
    const T Inn = ofxsFilterTap<T>(P[1][1], c);

    // on limits (OfxsFilterLimit), each row's result its limit before the column (ofxsFilterPassLimit), as in two passes
    const auto pass = [](const T& v) -> T {
        if constexpr ( std::is_same<T, OfxsFilterLimit>::value ) {
            return ofxsFilterPassLimit(v);
        } else {
            return v;
        }
    };
    if constexpr (filter == eFilterBilinear) {
        return ofxsFilterLinear<T, false>( pass( ofxsFilterLinear<T, false>(Icc, Inc, dx) ), pass( ofxsFilterLinear<T, false>(Icn, Inn, dx) ), dy );
    } else if constexpr (filter == eFilterCubic) {
        return ofxsFilterCubic<T, false>( pass( ofxsFilterCubic<T, false>(Icc, Inc, dx, clamp) ), pass( ofxsFilterCubic<T, false>(Icn, Inn, dx, clamp) ),
                                          dy, clamp );
    } else {
        assert(false); // ofxsFilterInterpolate2D() instantiates it for every filter, but calls it for these only

        return T();
    }
}

// ofxsFilterLinearCubic2D on the limits of the samples (OfxsFilterLimit), into the channels of tmpPix that the
// double computation made NaN: infinite samples give their limit, a NaN sample NaN
template <FilterEnum filter, class PIX, int nComponents>
NEVER_INLINE
void
ofxsFilterLinearCubic2DLimit(const PIX* const (&P)[2][2],
                             double dx,
                             double dy,
                             bool clamp,
                             float* tmpPix)
{
    for (int c = 0; c < nComponents; ++c) {
        if ( std::isnan(tmpPix[c]) ) {
            tmpPix[c] = (float)ofxsFilterLinearCubic2D<filter, OfxsFilterLimit>(P, c, dx, dy, clamp).value();
        }
    }
}

// One axis of ofxsFilterInterpolate2DSinc() at the source coordinate f, on an axis of the bounds [lo, hi): the
// 2R taps (c - R + 1 ... c + R, c the pixel whose centre is at or before f), clamped to the bounds without Black
// Outside, and the weights w; returns the position d of f between the taps c and c + 1. tap and w have room for
// 2R values (R = ofxsFilterSincRadius(filter)). Transform3x3AxisOf (ofxsTransform3x3Processor.h) uses it too,
// for the two-pass render. ofxsFloorToPixel() only leaves room for the taps -1 ... +2 in int, so the taps are
// computed in 64 bits (ES.103) and clamped to the bounds (no Black Outside) or to the int range (outside any
// image: black).
template <FilterEnum filter>
double
ofxsFilterSincAxis(double f,
                   int lo,
                   int hi,
                   bool blackOutside,
                   int* tap,
                   double* w)
{
    constexpr int R = ofxsFilterSincRadius(filter);
    const int c = ofxsFloorToPixel(f - 0.5);
    const double d = (std::max)( 0., (std::min)(f - 0.5 - c, 1.) );

    ofxsFilterSincWeights<filter>(d, w);
    for (int k = 0; k < 2 * R; ++k) {
        long long t = (long long)c + k - (R - 1);
        if (!blackOutside) {
            t = (std::max)( (long long)lo, (std::min)(t, (long long)hi - 1) );
        }
        tap[k] = (int)(std::max)( (long long)INT_MIN, (std::min)(t, (long long)INT_MAX) );
    }

    return d;
}

// The separable interpolation of the N x N taps P of ofxsFilterTapAddresses() with the weights wx along x and wy along
// y, into tmpPix: each row of taps along x, then the rows along y. With clamp, each 1D interpolation is clamped to
// its two nearest values (the taps N / 2 - 1 and N / 2). The (B, C) cubic filters (N = 4, ofxsFilterBCWeights) and the
// sinc-based filters (N = 2R, ofxsFilterSincWeights) share it.
template <class PIX, int nComponents, int N, bool clamp, bool limit>
ALWAYS_INLINE
void
ofxsFilterSeparable2DSums(const PIX* const (&P)[N][N],
                          const double (&wx)[N],
                          const double (&wy)[N],
                          float* tmpPix)
{
#ifdef OFXS_FILTER_HAS_D4
    if constexpr ( std::is_same<PIX, float>::value && (nComponents == 4) ) {
        // float RGBA: the 4 channels at once (OfxsFilterD4), the same arithmetic per channel
        OfxsFilterD4 row[N];
        for (int j = 0; j < N; ++j) {
            OfxsFilterD4 v[N];
            for (int i = 0; i < N; ++i) {
                v[i] = ofxsFilterLoadD4(P[j][i]);
            }
            row[j] = ofxsFilterWeightedSum<N, clamp, limit>(wx, v);
        }
        const OfxsFilterD4 I = ofxsFilterWeightedSum<N, clamp, limit>(wy, row);
        for (int c = 0; c < 4; ++c) {
            tmpPix[c] = (float)I[c];
        }

        return;
    }
#endif
    for (int c = 0; c < nComponents; ++c) {
        double row[N];
        for (int j = 0; j < N; ++j) {
            double v[N];
            for (int i = 0; i < N; ++i) {
                v[i] = P[j][i][c];
            }
            row[j] = ofxsFilterWeightedSum<N, clamp, limit>(wx, v);
        }
        tmpPix[c] = (float)ofxsFilterWeightedSum<N, clamp, limit>(wy, row);
    }
}

// ofxsFilterSeparable2DSums with the limits of the sums (ofxsFilterWeightedSumLimit), where the plain sums made a NaN
template <class PIX, int nComponents, int N, bool clamp>
NEVER_INLINE
void
ofxsFilterSeparable2DLimit(const PIX* const (&P)[N][N],
                           const double (&wx)[N],
                           const double (&wy)[N],
                           float* tmpPix)
{
    ofxsFilterSeparable2DSums<PIX, nComponents, N, clamp, true>(P, wx, wy, tmpPix);
}

// The separable interpolation (ofxsFilterSeparable2DSums), whose sums never make a NaN from infinite samples: summed
// plainly, then, where the result is NaN, again with their limits
template <class PIX, int nComponents, int N, bool clamp>
ALWAYS_INLINE
void
ofxsFilterSeparable2D(const PIX* const (&P)[N][N],
                      const double (&wx)[N],
                      const double (&wy)[N],
                      float* tmpPix)
{
    ofxsFilterSeparable2DSums<PIX, nComponents, N, clamp, false>(P, wx, wy, tmpPix);
    const bool nan = ofxsFilterAnyNaN<nComponents>(tmpPix);
    if ( UNLIKELY(nan) ) {
        ofxsFilterSeparable2DLimit<PIX, nComponents, N, clamp>(P, wx, wy, tmpPix);
    }
}

// The sinc-based filters (Lanczos4, Lanczos6, Sinc4), separable, on 2R x 2R pixels
// (R = ofxsFilterSincRadius(filter)). With clamp, each 1D interpolation is clamped to the two nearest
// values, as for the cubic filters.
// note that the center of pixel (0,0) has pixel coordinates (0.5,0.5)
template <class PIX, int nComponents, FilterEnum filter, bool clamp>
bool
ofxsFilterInterpolate2DSinc(double fx,
                            double fy,            //!< coordinates of the pixel to be interpolated in srcImg in pixel coordinates
                            const OFX::Image *srcImg, //!< image to be transformed (not NULL)
                            bool blackOutside,
                            float *tmpPix) //!< destination pixel in float format
{
    constexpr int R = ofxsFilterSincRadius(filter);
    constexpr int N = 2 * R;
    const OfxRectI& bounds = srcImg->getBounds();
    int tx[N];
    int ty[N];
    double wx[N];
    double wy[N];

    // (the position between the taps that it returns is used here only through the weights)
    ofxsFilterSincAxis<filter>(fx, bounds.x1, bounds.x2, blackOutside, tx, wx);
    ofxsFilterSincAxis<filter>(fy, bounds.y1, bounds.y2, blackOutside, ty, wy);
    const PIX* P[N][N];
    const bool any = ofxsFilterTapAddresses<PIX, nComponents>(srcImg, tx, ty, P);
    if (!any) {
        for (int c = 0; c < nComponents; ++c) {
            tmpPix[c] = 0;
        }

        return false;
    }
    ofxsFilterSeparable2D<PIX, nComponents, N, clamp>(P, wx, wy, tmpPix);

    return true;
} // ofxsFilterInterpolate2DSinc

// note that the center of pixel (0,0) has pixel coordinates (0.5,0.5)
// Transform3x3AxisOf (ofxsTransform3x3Processor.h) computes the same taps and positions, along x then y, for the
// two-pass render of the axis-aligned transforms (#314), and shares the weights (ofxsFilterBCWeights,
// ofxsFilterSincAxis) and the 1D formulas of Bilinear and Cubic: the two renders agree within a few units in the last
// place, as the compiler may contract their multiply-adds differently (functional_transform3x3_paths checks it).
// Without limit, Bilinear and Cubic don't test their pixel for a NaN made from infinite samples: the caller tests its
// pixels and calls it again with limit where one is NaN (transform3x3InterpolateRowOf tests a row at a time).
template <class PIX, int nComponents, FilterEnum filter, bool clamp, bool limit = true>
bool
ofxsFilterInterpolate2D(double fx,
                        double fy,            //!< coordinates of the pixel to be interpolated in srcImg in pixel coordinates
                        const OFX::Image *srcImg, //!< image to be transformed
                        bool blackOutside,
                        float *tmpPix) //!< destination pixel in float format
{
    if (!srcImg) {
        for (int c = 0; c < nComponents; ++c) {
            tmpPix[c] = 0;
        }

        return false;
    }
    bool inside = true; // return true, except if outside and black
    // GENERIC TRANSFORM
    // from here on, everything is generic, and should be moved to a generic transform class
    // Important: (0,0) is the *corner*, not the *center* of the first pixel (see OpenFX specs)
    switch (filter) {
    case eFilterImpulse:
    case eFilterBox: {
        ///nearest neighboor
        // the center of pixel (0,0) has coordinates (0.5,0.5)
        int mx = ofxsNearestPixel(fx);     // don't add 0.5
        int my = ofxsNearestPixel(fy);     // don't add 0.5

        if (!blackOutside) {
            OFXS_CLAMPXY(m);
        }
        const PIX* Pmm = (const PIX*)srcImg->getPixelAddress(mx, my);
        if (Pmm) {
            for (int c = 0; c < nComponents; ++c) {
                tmpPix[c] = Pmm[c];
            }
        } else {
            for (int c = 0; c < nComponents; ++c) {
                tmpPix[c] = 0;
            }
            inside = false;
        }
        break;
    }
    case eFilterBilinear:
    case eFilterCubic: {
        // bilinear or cubic
        // the center of pixel (0,0) has coordinates (0.5,0.5)
        int cx = ofxsFloorToPixel(fx - 0.5);
        int cy = ofxsFloorToPixel(fy - 0.5);
        int nx = cx + 1;
        int ny = cy + 1;
        if (!blackOutside) {
            OFXS_CLAMPXY(c);
            OFXS_CLAMPXY(n);
        }

        const double dx = (std::max)( 0., (std::min)(fx - 0.5 - cx, 1.) );
        const double dy = (std::max)( 0., (std::min)(fy - 0.5 - cy, 1.) );

        const PIX* P[2][2];
        if ( !ofxsFilterTapAddresses<PIX, nComponents>(srcImg, { cx, nx }, { cy, ny }, P) ) {
            for (int c = 0; c < nComponents; ++c) {
                tmpPix[c] = 0;
            }
            inside = false;
            break;
        }
#ifdef OFXS_FILTER_HAS_D4
        if constexpr ( std::is_same<PIX, float>::value && (nComponents == 4) ) {
            // float RGBA: the 4 channels at once (OfxsFilterD4), the same arithmetic per channel
            const OfxsFilterD4 I = ofxsFilterLinearCubic2D<filter, OfxsFilterD4>(P, 0, dx, dy, clamp);
            for (int c = 0; c < 4; ++c) {
                tmpPix[c] = (float)I[c];
            }
            // infinite samples: the limits where the doubles made a NaN, one test of the pixel (the sum of the
            // lanes is NaN if one of them is, or if they hold opposite infinities)
            if constexpr (limit) {
                const double lanes = (I[0] + I[1]) + (I[2] + I[3]);
                if ( UNLIKELY( std::isnan(lanes) ) ) {
                    ofxsFilterLinearCubic2DLimit<filter, PIX, nComponents>(P, dx, dy, clamp, tmpPix);
                }
            }
            break;
        }
#endif
        for (int c = 0; c < nComponents; ++c) {
            tmpPix[c] = (float)ofxsFilterLinearCubic2D<filter, double>(P, c, dx, dy, clamp);
        }
        // infinite samples: the limits where the doubles made a NaN, one test of the pixel
        if ( limit && UNLIKELY( ofxsFilterAnyNaN<nComponents>(tmpPix) ) ) {
            ofxsFilterLinearCubic2DLimit<filter, PIX, nComponents>(P, dx, dy, clamp, tmpPix);
        }
        break;
    }

    // (B,C) cubic filters
    case eFilterKeys:
    case eFilterSimon:
    case eFilterRifman:
    case eFilterMitchell:
    case eFilterParzen:
    case eFilterNotch: {
        // the center of pixel (0,0) has coordinates (0.5,0.5)
        int cx = ofxsFloorToPixel(fx - 0.5);
        int cy = ofxsFloorToPixel(fy - 0.5);
        int px = cx - 1;
        int py = cy - 1;
        int nx = cx + 1;
        int ny = cy + 1;
        int ax = cx + 2;
        int ay = cy + 2;
        if (!blackOutside) {
            OFXS_CLAMPXY(c);
            OFXS_CLAMPXY(p);
            OFXS_CLAMPXY(n);
            OFXS_CLAMPXY(a);
        }
        const double dx = (std::max)( 0., (std::min)(fx - 0.5 - cx, 1.) );
        const double dy = (std::max)( 0., (std::min)(fy - 0.5 - cy, 1.) );

        const PIX* P[4][4];
        if ( !ofxsFilterTapAddresses<PIX, nComponents>(srcImg, { px, cx, nx, ax }, { py, cy, ny, ay }, P) ) {
            for (int c = 0; c < nComponents; ++c) {
                tmpPix[c] = 0;
            }
            inside = false;
            break;
        }
        if constexpr ( ofxsFilterIsBC(filter) ) {
            double wx[4], wy[4];
            ofxsFilterBCWeights<filter>(dx, wx);
            ofxsFilterBCWeights<filter>(dy, wy);
            // Parzen and Notch, whose weights are not negative, are never clamped, even where a caller asks for
            // Clamp (openfx-io's SeExpr instantiates every filter with Clamp)
            ofxsFilterSeparable2D<PIX, nComponents, 4, clamp && ofxsFilterUsesClamp(filter)>(P, wx, wy, tmpPix);
        }
        break;
    }

    // sinc-based filters
    case eFilterLanczos4:
    case eFilterLanczos6:
    case eFilterSinc4:
        inside = ofxsFilterInterpolate2DSinc<PIX, nComponents, filter, clamp>(fx, fy, srcImg, blackOutside, tmpPix);
        break;

    default:
        assert(0);
        break;
    } // switch

    return inside;
} // ofxsFilterInterpolate2D

/*
 * Interpolation with SuperSampling, to avoid moire artifacts when minimizing.
 *

   ofxsFilterInterpolate2D() does not take into account scaling or distortion effects.
   A consequence is that the transform nodes may produce aliasing artifacts when downscaling by a factor of 2 or more.

   There are several solutions to this problem is the case where the same texture has to be mapped *several times*:

 * Trilinear mipmapping (as implemented by OpenGL) still produces artifacts when scaling is anisotropic (i.e. the scaling factor is different along two directions)
 * [Feline (McCormack, 1999)](http://www.hpl.hp.com/techreports/Compaq-DEC/WRL-99-1.pdf), which is close to what is proposed in [OpenGL's anisotropic texture filter](http://www.opengl.org/registry/specs/EXT/texture_filter_anisotropic.txt) is probably 4-5 times slower than mipmapping, but produces less artifacts
 * [EWA (Heckbert 1989)](https://www.cs.cmu.edu/~ph/texfund/texfund.pdf) would give the highest quality, but is probably 20 times slower than mipmapping.

   A sample implementation of the three methods is given in [Mesa 3D](http://mesa3d.org/)'s [software rasterizer, src/mesa/swrast/s_texfilter.c](http://cgit.freedesktop.org/mesa/mesa/tree/src/mesa/swrast/s_texfilter.c).

 * However*, in our case, the texture usually has to be mapped only once. Thus it is more appropriate to use one of the techniques described in this document: <http://people.cs.clemson.edu/~dhouse/courses/405/notes/antialiasing.pdf>.

 # Our implementation:

   We chose to use a standard supersampling method without jitter (to avoid randomness in rendered images).

   The first implementation was interpolating across scales between supersampled pixels (trilinear, which produced artifacts; removed), but we noticed that using the highest scale produces less moire, and it even costs a bit less (less tests in the processing).

   We also noticed that supersampled pixels don't need to use anything better than bilinear filter. The impulse filter still produces moire, and other filters are overkill or may even produce more moire.

 */

// Supersampling's samples (ofxsFilterInterpolate2DSuperInternal): the grid of nisx x nisy samples over the footprint
// (the derivatives J) but its centre, interpolated with filter (with its pixel test if limit), added to acc (float, or
// OfxsFilterLimit for their limits)
template <class PIX, int nComponents, FilterEnum filter, bool limit, class A>
inline void
ofxsFilterSuperSamples(double fx,
                       double fy,
                       double Jxx,
                       double Jxy,
                       double Jyx,
                       double Jyy,
                       int nisx,
                       int nisy,
                       const OFX::Image *srcImg,
                       bool blackOutside,
                       A* acc)
{
    for (int y = -nisy / 2; y <= nisy / 2; ++y) {
        for (int x = -nisx / 2; x <= nisx / 2; ++x) {
            if ( (x != 0) || (y != 0) ) { // center pixel was already accumulated
                // subsample position
                const double sfx = fx + (Jxx * x) / nisx + (Jxy * y) / nisy;
                const double sfy = fy + (Jyx * x) / nisx + (Jyy * y) / nisy;
                float tmp[nComponents];
                ofxsFilterInterpolate2D<PIX, nComponents, filter, false, limit>(sfx, sfy, srcImg, blackOutside, tmp);
                for (int c = 0; c < nComponents; ++c) {
                    acc[c] += tmp[c];
                }
            }
        }
    }
}

// The cold path of Supersampling's NaN mean in tmpPix (opposite infinite samples, +inf + -inf): the mean of the
// limits of centre and of the samples, for the NaN values (a NaN sample stays NaN)
template <class PIX, int nComponents, FilterEnum filter>
NEVER_INLINE
void
ofxsFilterSuperLimit(double fx,
                     double fy,
                     double Jxx,
                     double Jxy,
                     double Jyx,
                     double Jyy,
                     int nisx,
                     int nisy,
                     const OFX::Image *srcImg,
                     bool blackOutside,
                     const float* centre,
                     float* tmpPix)
{
    // the centre sample as the caller computed it: with Bilinear and Cubic, whose row test (transform3x3InterpolateRowOf)
    // replaces their pixel test, a NaN there stays NaN, and the row test renders the pixel again on the limits
    OfxsFilterLimit acc[nComponents];
    std::copy(centre, centre + nComponents, acc);
    ofxsFilterSuperSamples<PIX, nComponents, filter, true>(fx, fy, Jxx, Jxy, Jyx, Jyy, nisx, nisy, srcImg, blackOutside, acc);
    for (int c = 0; c < nComponents; ++c) {
        if ( std::isnan(tmpPix[c]) ) {
            tmpPix[c] = static_cast<float>( (acc[c] / (nisx * nisy)).value() );
        }
    }
}

// Internal function for supersampling (should never be called by the user): the mean of a grid of 3^isx x 3^isy
// samples over the footprint (the derivatives J), interpolated with filter (Bilinear, from ofxsFilterInterpolate2DSuper),
// and of the centre sample, which the caller passes in tmpPix (interpolated with the user's filter).
// note that the center of pixel (0,0) has pixel coordinates (0.5,0.5)
template <class PIX, int nComponents, FilterEnum filter>
void
ofxsFilterInterpolate2DSuperInternal(double fx,
                                     double fy,            //!< coordinates of the pixel to be interpolated in srcImg in pixel coordinates
                                     double Jxx, //!< derivative of fx over x
                                     double Jxy, //!< derivative of fx over y
                                     double Jyx, //!< derivative of fy over x
                                     double Jyy, //!< derivative of fy over y
                                     int isx, //!< the supersampling level over x (ofxsFilterSuperLevel)
                                     int isy, //!< the supersampling level over y
                                     const OFX::Image *srcImg, //!< image to be transformed
                                     bool blackOutside,
                                     float *tmpPix) //!< input: interpolated center filter. output: destination pixel in float format
{
    // compute number of samples over each dimension, i.e. pow(nis*,3)
    // see http://stackoverflow.com/a/101613/2607517
    int nisx;
    {
        int base = 3;
        int exp = isx;
        int result = 1;
        while (exp) {
            if (exp & 1) {
                result *= base;
            }
            exp >>= 1;
            base *= base;
        }
        nisx = result;
    }
    int nisy;
    {
        int base = 3;
        int exp = isy;
        int result = 1;
        while (exp) {
            if (exp & 1) {
                result *= base;
            }
            exp >>= 1;
            base *= base;
        }
        nisy = result;
    }
    assert( nisx == std::pow( (double)3, (double)isx ) && nisy == std::pow( (double)3, (double)isy ) );

    // accumulate, from the value of the center pixel, the samples without their pixel test (the mean tests itself)
    float centre[nComponents];
    std::copy(tmpPix, tmpPix + nComponents, centre);
    ofxsFilterSuperSamples<PIX, nComponents, filter, false>(fx, fy, Jxx, Jxy, Jyx, Jyy, nisx, nisy, srcImg, blackOutside, tmpPix);

    // divide by number of values
    const int insamples = nisx * nisy;
    for (int c = 0; c < nComponents; ++c) {
        tmpPix[c] /= insamples;
    }
    // a NaN from opposite infinite samples (+inf + -inf): the mean of their limits (a NaN sample stays NaN)
    if ( UNLIKELY( ofxsFilterAnyNaN<nComponents>(tmpPix) ) ) {
        ofxsFilterSuperLimit<PIX, nComponents, filter>(fx, fy, Jxx, Jxy, Jyx, Jyy, nisx, nisy, srcImg, blackOutside, centre, tmpPix);
    }
} // ofxsFilterInterpolate2DSuperInternal

inline bool
ofxsFilterOutside(double x,
                  double y,
                  const OfxRectI &bounds)
{
    return x < bounds.x1 || bounds.x2 <= x || y < bounds.y1 || bounds.y2 <= y;
}

// Box: the mean of srcImg over box (in its pixel coordinates), integrated as piecewise constant
// (ofxsFilterIntegrate2d), into tmpPix. False, with tmpPix 0, where box is empty or not finite (a NaN or infinite
// position or derivative, a NaN UV in a distortion; std::min and std::max keep a NaN corner only when it comes first,
// and infinite derivatives give an infinite box, or NaN corners), which ofxsFilterIntegrate2d can't index, or where
// its side or area overflows the float integral and its normalisation (sides of about 1.8e19, near a projective
// horizon): the caller then takes the plain filter, which handles them. The bound assumes samples of order 1: HDR
// values can still overflow the float integral of a smaller box. A NaN mean made from infinite samples is their limit
// instead (ofxsFilterIntegrate2dLimit).
template <class PIX, int nComponents>
bool
ofxsFilterIntegrateBox(const OfxRectD& box,
                       const OFX::Image *srcImg,
                       bool blackOutside,
                       float *tmpPix)
{
    for (int c = 0; c < nComponents; ++c) {
        tmpPix[c] = 0.;
    }
    double x1 = box.x1, y1 = box.y1, x2 = box.x2, y2 = box.y2;
    if ( !(x2 > x1) || !(y2 > y1) || !(x2 - x1 <= (double)FLT_MAX) || !(y2 - y1 <= (double)FLT_MAX) ||
         !( (x2 - x1) * (y2 - y1) <= (double)FLT_MAX ) ) {
        return false;
    }

    PIX* a = (PIX*)srcImg->getPixelData();
    const OfxRectI& srcBounds = srcImg->getBounds();
    const size_t awidth = srcBounds.x2 - srcBounds.x1;
    const size_t aheight = srcBounds.y2 - srcBounds.y1;
    x1 -= srcBounds.x1;
    y1 -= srcBounds.y1;
    x2 -= srcBounds.x1;
    y2 -= srcBounds.y1;
    const size_t axstride = srcImg->getPixelBytes() / sizeof(PIX);
    const std::ptrdiff_t aystride = srcImg->getRowBytes() / static_cast<std::ptrdiff_t>( sizeof(PIX) ); // signed: row bytes may be negative
    float p[nComponents];
    OfxRectD area = { x1, y1, x2, y2 };
    ofxsFilterIntegrate2d(a, awidth, aheight, axstride, aystride, nComponents,
                          area,
                          blackOutside,
                          p,
                          tmpPix);
    // normalize by the surface of the pixel
    float s = (float)((x2 - x1) * (y2 - y1));
    if (s != 0.f) {
        for (int c = 0; c < nComponents; ++c) {
            tmpPix[c] /= s;
        }
    }
    if ( UNLIKELY( ofxsFilterAnyNaN<nComponents>(tmpPix) ) ) {
        ofxsFilterIntegrate2dLimit(a, awidth, aheight, axstride, aystride, nComponents, area, blackOutside, (s != 0.f) ? s : 1., tmpPix);
    }

    return true;
}

// The bounding box, in source pixels, of the image by the inverse transform H (in pixel coordinates) of the square
// of the output pixel (x, y), [x, x + 1] x [y, y + 1]: its four corners projected. Under a perspective, it is the
// footprint that Box integrates (transform3x3InterpolateRow): a projective map of the square that doesn't cross the
// horizon lies within it, while the footprint linearized at the pixel's centre (ofxsFilterInterpolate2DSuper) reaches
// beyond the image of the pixel where the source is compressed, and beyond the source region that a host fetches for
// a tile. False where a corner is behind the camera or at infinity (z <= 0), or not finite.
inline bool
ofxsFilterPixelCornersBox(const OFX::Matrix3x3& H,
                          int x,
                          int y,
                          OfxRectD* box)
{
    for (int k = 0; k < 4; ++k) {
        const OFX::Point3D t = H * OFX::Point3D( (double)x + (k & 1), (double)y + (k >> 1), 1. );
        if ( !(t.z > 0.) ) {
            return false;
        }
        const double cx = t.x / t.z, cy = t.y / t.z;
        if ( !std::isfinite(cx) || !std::isfinite(cy) ) {
            return false;
        }
        box->x1 = k ? (std::min)(box->x1, cx) : cx;
        box->x2 = k ? (std::max)(box->x2, cx) : cx;
        box->y1 = k ? (std::min)(box->y1, cy) : cy;
        box->y2 = k ? (std::max)(box->y2, cy) : cy;
    }

    return true;
}

// True if the inverse transform H (in pixel coordinates) has a perspective: its last row is not (0, 0, z), so that the
// derivatives change from pixel to pixel
inline bool
ofxsFilterHasPerspective(const OFX::Matrix3x3& H)
{
    return (H(2,0) != 0.) || (H(2,1) != 0.);
}

// Box at the output pixel (x, y) of the inverse transform H (in pixel coordinates), whose centre maps to (fx, fy) with
// the derivatives J (ofxsFilterTransformPixel), under a perspective (H not affine): the mean of srcImg over the bounding
// box of the pixel's projected corners (ofxsFilterPixelCornersBox), or the plain filter where that box has no area or is
// not finite. False, with tmpPix untouched, where Box integrates the footprint linearized at the centre instead
// (ofxsFilterInterpolate2DSuper): H affine, where that footprint is the image of the pixel; J 0, or a row of J 0 (an
// axis flattened onto the source's edge with Black Outside off: no area, so the plain filter there); or a corner
// behind the camera (the RoI is then unbounded).
template <class PIX, int nComponents>
bool
ofxsFilterInterpolate2DBoxCorners(const OFX::Matrix3x3& H,
                                  int x,
                                  int y,
                                  double fx,
                                  double fy,
                                  const double J[4],
                                  const OFX::Image *srcImg,
                                  bool blackOutside,
                                  float *tmpPix)
{
    OfxRectD box = { 0., 0., 0., 0. };
    if ( !ofxsFilterHasPerspective(H) || ( (J[0] == 0.) && (J[1] == 0.) ) || ( (J[2] == 0.) && (J[3] == 0.) ) ||
         !srcImg || !srcImg->getPixelData() || !ofxsFilterPixelCornersBox(H, x, y, &box) ) {
        return false;
    }
    if ( !ofxsFilterIntegrateBox<PIX, nComponents>(box, srcImg, blackOutside, tmpPix) ) {
        ofxsFilterInterpolate2D<PIX, nComponents, eFilterBox, false>(fx, fy, srcImg, blackOutside, tmpPix);
    }

    return true;
}

// The number of Supersampling samples along an output axis, as a power k of 3 (ofxsFilterInterpolate2DSuper): for d2 the
// squared norm of the derivative along that axis (the squared distance in source pixels between neighbouring output
// pixels), k = 0 where d2 <= 1 or NaN, else log3(sqrt(d2)) rounded to the nearest integer, halves down, at most 4
// (81 samples, for a scale below 1/46.8). k = 0 on both axes (no axis scaled below 1/sqrt(3)) is the centre sample
// alone, the chosen filter's interpolation, which None renders too (Transform3x3Processor takes None's render there,
// #459).
inline int
ofxsFilterSuperLevel(double d2)
{
    // rather than taking sqrt(d2), its log is divided by 2; s is in [0, 4], or NaN for a NaN derivative (then no
    // supersampling, instead of an undefined int conversion)
    const double s = (d2 <= 1.) ? 0. : (std::min)(std::log(d2) / ( 2 * std::log(3.) ), 4.);

    return (s >= 0.) ? (int)std::ceil(s - 0.5) : 0;
}

// Interpolation using the given filter and supersampling for minification
// note that the center of pixel (0,0) has pixel coordinates (0.5,0.5)
// limit: the pixel test of ofxsFilterInterpolate2D's Bilinear and Cubic, for the centre sample (the mean of the
// samples tests itself)
template <class PIX, int nComponents, FilterEnum filter, bool clamp, bool limit = true>
void
ofxsFilterInterpolate2DSuper(double fx,
                             double fy,            //!< coordinates of the pixel to be interpolated in srcImg in pixel coordinates
                             double Jxx, //!< derivative of fx over x
                             double Jxy, //!< derivative of fx over y
                             double Jyx, //!< derivative of fy over x
                             double Jyy, //!< derivative of fy over y
                             const OFX::Image *srcImg, //!< image to be transformed
                             bool blackOutside,
                             float *tmpPix) //!< destination pixel in float format
{
    if ( !srcImg || !srcImg->getPixelData() ) {
        for (int c = 0; c < nComponents; ++c) {
            tmpPix[c] = 0.;
        }
        return;
    }
    if (Jxx == 0. && Jxy == 0. && Jyx == 0. && Jyy == 0.) {
        ofxsFilterInterpolate2D<PIX, nComponents, filter, clamp, limit>(fx, fy, srcImg, blackOutside, tmpPix);

        return;
    }
    if (filter == eFilterBox) {
        // Box filter is a special case: integrate the input image over the bounding box of the footprint, linearized at
        // the pixel's centre (exact for an affine transform; under a perspective, Transform3x3 integrates the bounding
        // box of the pixel's projected corners instead, ofxsFilterPixelCornersBox)
        double x, y;
        double x1, x2, y1, y2;
        x1 = x2 = fx - Jxx * 0.5 - Jxy * 0.5;
        y1 = y2 = fy - Jyx * 0.5 - Jyy * 0.5;
        x = fx + Jxx * 0.5 - Jxy * 0.5;
        y = fy + Jyx * 0.5 - Jyy * 0.5;
        x1 = (std::min)(x1, x);
        y1 = (std::min)(y1, y);
        x2 = (std::max)(x2, x);
        y2 = (std::max)(y2, y);
        x = fx - Jxx * 0.5 + Jxy * 0.5;
        y = fy - Jyx * 0.5 + Jyy * 0.5;
        x1 = (std::min)(x1, x);
        y1 = (std::min)(y1, y);
        x2 = (std::max)(x2, x);
        y2 = (std::max)(y2, y);
        x = fx + Jxx * 0.5 + Jxy * 0.5;
        y = fy + Jyx * 0.5 + Jyy * 0.5;
        x1 = (std::min)(x1, x);
        y1 = (std::min)(y1, y);
        x2 = (std::max)(x2, x);
        y2 = (std::max)(y2, y);
        const OfxRectD box = { x1, y1, x2, y2 };
        if ( !ofxsFilterIntegrateBox<PIX, nComponents>(box, srcImg, blackOutside, tmpPix) ) {
            ofxsFilterInterpolate2D<PIX, nComponents, filter, clamp, limit>(fx, fy, srcImg, blackOutside, tmpPix);
        }

        return;
    }
    // first, compute the center value
    bool inside = ofxsFilterInterpolate2D<PIX, nComponents, filter, clamp, limit>(fx, fy, srcImg, blackOutside, tmpPix);

    if (!inside) {
        // Center of the pixel is outside.
        // no supersampling if we're outside (we don't want to supersample black and transparent areas)
        // ... but we still have to check whether the samples read the image: they are within the pixel's footprint
        // (the pixel mapped by J), each bilinear, which reads the pixels whose centre is within one pixel of it (Black
        // Outside: then the taps beyond the bounds are black). The bounding box of the footprint grown by half a pixel
        // misses the bounds: every sample is 0. (Its four corners outside the bounds missed the samples that read the
        // image from beyond the footprint's edge, or an image corner inside the footprint, which the antialiased edge
        // gives the derivatives, ofxsFilterEdgeCovers.)
        const OfxRectI &bounds = srcImg->getBounds();
        const double hx = 0.5 * ( std::abs(Jxx) + std::abs(Jxy) ) + 0.5;
        const double hy = 0.5 * ( std::abs(Jyx) + std::abs(Jyy) ) + 0.5;
        if ( !(fx + hx > bounds.x1) || !(fx - hx < bounds.x2) || !(fy + hy > bounds.y1) || !(fy - hy < bounds.y2) ) {
            return;
        }
    }

    double dx = Jxx * Jxx + Jyx * Jyx; // squared norm of the derivative over x
    double dy = Jxy * Jxy + Jyy * Jyy; // squared norm of the derivative over y

    if ( (dx <= 1.) && (dy <= 1.) ) {
        // no minification in either direction, means no supersampling
        return;
    }

    // always use the supersampled data
    // produces less artifacts, costs less
    // the problem is that sx = 1.0001 is supersampled, which gives a result very different from sx=1
    //int isx = std::ceil(sx);
    //int isy = std::ceil(sy);
    // This is why we prefer rounding (ofxsFilterSuperLevel). The jump will be at sx=sqrt(3)=1.732.
    // This produces quicker renders too, since we supersample less.
    const int isx = ofxsFilterSuperLevel(dx);
    const int isy = ofxsFilterSuperLevel(dy);

    return ofxsFilterInterpolate2DSuperInternal<PIX, nComponents, eFilterBilinear>(fx, fy, Jxx, Jxy, Jyx, Jyy, isx, isy, srcImg, blackOutside, tmpPix);
} // ofxsFilterInterpolate2DSuper

// The largest widening of the kernel by ofxsFilterInterpolate2DPrefilter() (Exact, a scale of 1/64): at most
// 2 * R * 64 + 1 taps in each direction, R = 3 for Lanczos6 (the largest radius). Beyond it, the output aliases.
constexpr double kOfxsFilterPrefilterMaxWidth = 64.;

// The largest prefilter width of Feline (a scale of 1/16), which sizes its Gaussians
// (OfxsFilterFelineGauss::kMaxN). At most kOfxsFilterPrefilterMaxWidth, so that its taps fit in
// OfxsFilterPrefilterTaps.
constexpr double kOfxsFilterFelineMaxWidth = 16.;
static_assert(kOfxsFilterFelineMaxWidth <= kOfxsFilterPrefilterMaxWidth, "Feline's taps fit in OfxsFilterPrefilterTaps");

// An upper bound of the widths of the prefilters (Exact, Feline with cap = kOfxsFilterFelineMaxWidth, and Rows with
// cap = kOfxsFilterRowsMaxWidth)
// for the inverse transform H (in pixel coordinates, from the output to the source) at the output points in
// dstRect (in the output pixel coordinates of H), in [1, cap]. Exact for an affine H (its derivative is
// constant). For a projective one, with (X, Y, z) = H (x, y, 1), the width in x is (|N| / z) / z,
// where N = (H(0,0) z - X H(2,0), H(0,1) z - X H(2,1)) is affine in (x, y) (the x y terms cancel). If
// z > 0 at the corners of dstRect, it is over dstRect (z is affine), and both factors are largest at a
// corner: 1 / z at the smallest z, and |N| / z because it is quasi-convex (|N| <= t z is convex for
// any t). Their product, max |N| / z over the corners divided by min z, is thus a bound, at most
// max z / min z times the largest width (|N| / z^2 itself may peak inside); the same in y with row 1
// of H. That factor grows without bound as dstRect nears the horizon (min z -> 0), where the bound
// reaches the cap; where z <= 0 at a corner (the horizon is in dstRect, or H is degenerate), the cap.
inline OfxPointD
ofxsFilterPrefilterWidthsBound(const OFX::Matrix3x3& H,
                               const OfxRectD& dstRect,
                               double cap = kOfxsFilterPrefilterMaxWidth)
{
    double wx = cap;
    double wy = cap;

    if ( !ofxsFilterHasPerspective(H) && (H(2,2) != 0.) ) {
        // the same derivatives as the render, (H(0,0) z - x H(2,0)) / z^2 etc. with z = H(2,2)
        const double Jxx = H(0,0) / H(2,2);
        const double Jxy = H(0,1) / H(2,2);
        const double Jyx = H(1,0) / H(2,2);
        const double Jyy = H(1,1) / H(2,2);
        wx = std::sqrt(Jxx * Jxx + Jxy * Jxy);
        wy = std::sqrt(Jyx * Jyx + Jyy * Jyy);
    } else {
        double nx = 0.; // max |N| / z in x, then in y
        double ny = 0.;
        double zmin = HUGE_VAL;
        bool positive = true;
        for (int c = 0; c < 4 && positive; ++c) {
            const double x = (c & 1) ? dstRect.x2 : dstRect.x1;
            const double y = (c & 2) ? dstRect.y2 : dstRect.y1;
            const double X = H(0,0) * x + H(0,1) * y + H(0,2);
            const double Y = H(1,0) * x + H(1,1) * y + H(1,2);
            const double z = H(2,0) * x + H(2,1) * y + H(2,2);
            const double Nxx = H(0,0) * z - X * H(2,0);
            const double Nxy = H(0,1) * z - X * H(2,1);
            const double Nyx = H(1,0) * z - Y * H(2,0);
            const double Nyy = H(1,1) * z - Y * H(2,1);
            const double ncx = std::sqrt(Nxx * Nxx + Nxy * Nxy) / z;
            const double ncy = std::sqrt(Nyx * Nyx + Nyy * Nyy) / z;
            // false for a NaN or an infinite value (e.g. an infinite dstRect): the cap
            positive = (z > 0.) && (z < HUGE_VAL) && (ncx < HUGE_VAL) && (ncy < HUGE_VAL);
            nx = (std::max)(nx, ncx);
            ny = (std::max)(ny, ncy);
            zmin = (std::min)(zmin, z);
        }
        if (positive) {
            wx = nx / zmin;
            wy = ny / zmin;
        }
    }
    // NaN or infinite: the cap
    const OfxPointD w = {
        (wx <= cap) ? (std::max)(wx, 1.) : cap,
        (wy <= cap) ? (std::max)(wy, 1.) : cap
    };

    return w;
}

// Expand a rectangle by ex in x and ey in y on each side, keeping its infinite sides infinite.
inline void
ofxsFilterExpandRect(double ex,
                     double ey,
                     OfxRectD *rect)
{
    if (rect->x1 > kOfxFlagInfiniteMin) {
        rect->x1 -= ex;
    }
    if (rect->x2 < kOfxFlagInfiniteMax) {
        rect->x2 += ex;
    }
    if (rect->y1 > kOfxFlagInfiniteMin) {
        rect->y1 -= ey;
    }
    if (rect->y2 < kOfxFlagInfiniteMax) {
        rect->y2 += ey;
    }
}

// At most 2 * R * width + 1 taps in each direction for ofxsFilterInterpolate2DPrefilter() (see
// kOfxsFilterPrefilterMaxWidth), plus one spare for the rounding of the tap bounds.
constexpr int kOfxsFilterPrefilterMaxTaps = 2 * ofxsFilterSincRadius(eFilterLanczos6) * (int)kOfxsFilterPrefilterMaxWidth + 2;

// The prefilter width in one direction of the source from the derivatives (Ja, Jb) of that source
// coordinate: the norm of (Ja, Jb), before ofxsFilterPrefilterClampWidth().
inline double
ofxsFilterPrefilterWidth(double Ja,
                         double Jb)
{
    return std::sqrt(Ja * Ja + Jb * Jb);
}

// How far above 1 a prefilter width must be to scale the image down (ofxsFilterWidthScalesDown): far above the
// rounding of the width of a rotation at scale 1 (cos^2 + sin^2 is 1 within a few ulps; a matrix multiplied as a
// whole by a factor, the same projective transform, also rounds when the render divides by its H(2,2): 1 + 2.2e-16),
// far below a visible scale
constexpr double kOfxsFilterScalesDownTolerance = 1e-9;

// Whether a prefilter width (ofxsFilterPrefilterWidth, or a bound of it) scales the image down: above 1 by more than
// kOfxsFilterScalesDownTolerance, so that a rounded rotation at scale 1 renders as an exact one. Exact's prefilter
// (ofxsFilterInterpolate2DPrefilter), Feline's (ofxsFilterFelineScalesDown) and the antialiased edge of Supersampling,
// Exact, Feline and Rows (ofxsFilterEdgeBox) decide with it. False for a NaN.
inline bool
ofxsFilterWidthScalesDown(double w)
{
    return w > 1. + kOfxsFilterScalesDownTolerance;
}

// Whether the derivatives J scale the image down along a source axis (ofxsFilterWidthScalesDown of the norms of the
// rows of J). J is in pixels: on non-square pixels, a rotation at scale 1 in canonical coordinates scales an axis down.
inline bool
ofxsFilterScalesDown(const double J[4])
{
    return ofxsFilterWidthScalesDown( ofxsFilterPrefilterWidth(J[0], J[1]) ) ||
           ofxsFilterWidthScalesDown( ofxsFilterPrefilterWidth(J[2], J[3]) );
}

// The width clamped to [1, cap] (1 for a NaN): Exact's cap, or Rows' (kOfxsFilterRowsMaxWidth).
inline double
ofxsFilterPrefilterClampWidth(double w,
                              double cap = kOfxsFilterPrefilterMaxWidth)
{
    return (w > 1.) ? (std::min)(w, cap) : 1.;
}

// The taps of a prefilter along one axis of the source image, at most N (capacity): the functions that fill them
// bound the tap count by it.
template <int N>
struct OfxsFilterTaps
{
    static constexpr int capacity = N;

    int first; // the pixel of the first tap
    int n; // the number of taps
    bool black; // a tap is black (outside the bounds)
    double k[N]; // the weights, normalised (they sum to 1)
    int index[N]; // the pixel of each tap from the start of the bounds, or -1 (black)
};

// The taps of ofxsFilterInterpolate2DPrefilter() (and Feline's) along one axis of the source image.
using OfxsFilterPrefilterTaps = OfxsFilterTaps<kOfxsFilterPrefilterMaxTaps>;

// The source pixel of the tap at the pixel x along an axis of bounds [b1, b2) and RoD [r1, r2), from b1, or -1
// if it is black: clamped to the bounds without Black Outside, and with it inside the RoD (see
// ofxsFilterPrefilterTaps). The prefilters (ofxsFilterPrefilterTaps, Feline's taps and its lazy render) read the
// source through it.
inline int
ofxsFilterPrefilterTapIndex(int x,
                            bool blackOutside,
                            int b1,
                            int b2,
                            int r1,
                            int r2)
{
    const int xs = ( !blackOutside || (r1 <= x && x < r2) ) ? (std::max)( b1, (std::min)(x, b2 - 1) ) : x;

    return ( (b1 <= xs) && (xs < b2) ) ? xs - b1 : -1;
}

// The end of ofxsFilterPrefilterTaps() and ofxsFilterRowsTaps(), once the n weights from the pixel i1 are in
// taps->k and sum to sum: the pixel of each tap (clamped to the bounds [b1, b2) without Black Outside; with it,
// black beyond the RoD [r1, r2), see ofxsFilterPrefilterTaps), and the weights normalised. False if there is no
// tap or the weights sum to 0.
template <int N>
bool
ofxsFilterTapsNormalise(int i1,
                        int n,
                        double sum,
                        bool blackOutside,
                        int b1,
                        int b2,
                        int r1,
                        int r2,
                        OfxsFilterTaps<N>* taps)
{
    taps->first = i1;
    taps->n = n;
    taps->black = false;
    if ( (n <= 0) || (sum == 0.) ) {
        return false;
    }
    if ( (b1 <= i1) && ( (long long)i1 + n <= b2 ) ) {
        // every tap in the bounds: its own pixel (ofxsFilterPrefilterTapIndex), with or without Black Outside
        for (int i = 0; i < n; ++i) {
            taps->index[i] = i1 - b1 + i;
            taps->k[i] /= sum;
        }
    } else {
        for (int i = 0; i < n; ++i) {
            taps->index[i] = ofxsFilterPrefilterTapIndex(i1 + i, blackOutside, b1, b2, r1, r2);
            taps->black |= (taps->index[i] < 0);
            taps->k[i] /= sum;
        }
    }

    return true;
}

// The weights of a sinc-based filter (Lanczos4, Lanczos6, Sinc4) widened by w at the source coordinate f, into k for
// the n taps from the pixel i1, and their sum: ofxsFilterKernel(filter, x) at x = (i1 + i + 0.5 - f) / w, up to the
// rounding. The angles at the taps, pi x of the sinc and pi x / R of the Lanczos window, step by pi / w and
// pi / (R w) from one tap to the next, so that each tap's sines are its neighbour's rotated (ofxsFilterRotate): an
// axis costs two cosines and two sines rather than one or two sines per tap, most of Exact's time with these
// filters (#427). The rotations start from the tap nearest the position, where the sines are nearly 0 and the kernel
// divides them by x; each one rounds, and the normalised weights stay within 1e-15 of ofxsFilterKernel's
// (functional_filter_dispatch). At an integer x the weight is exactly 1 or 0, as ofxsFilterSinc gives it (#317).
template <FilterEnum filter>
double
ofxsFilterPrefilterSincWeights(double f,
                               double w,
                               int i1,
                               int n,
                               double* k)
{
    if (n <= 0) {
        return 0.;
    }
    constexpr bool lanczos = (filter != eFilterSinc4);
    constexpr int R = ofxsFilterSincRadius(filter);
    // the weight of the tap i, from the sines of its angles
    auto weight = [&](int i,
                      double sSinc,
                      double sWin) {
        const double x = (i1 + i + 0.5 - f) / w;
        double v = 0.;
        if ( x == std::floor(x) ) {
            v = (x == 0.) ? 1. : 0.;
        } else if (std::abs(x) < R) {
            const double px = OFXS_PI * x;
            v = lanczos ? (R * sSinc * sWin) / (px * px) : sSinc / px;
        }
        k[i] = v;

        return v;
    };
    const int nearest = (std::max)( 0, (std::min)( ofxsFloorToPixel(f - i1), n - 1 ) );
    const double x0 = (i1 + nearest + 0.5 - f) / w;
    // the angles at the nearest tap, and the step from one tap to the next. With Lanczos, the sinc's are R times the
    // window's, R - 1 rotations of them; Sinc4 has no window, and its window terms are unused.
    double cSinc0 = 0.;
    double sSinc0 = 0.;
    double cSincStep = 0.;
    double sSincStep = 0.;
    double cWin0 = 0.;
    double sWin0 = 0.;
    double cWinStep = 0.;
    double sWinStep = 0.;
    if (lanczos) {
        cWin0 = std::cos(OFXS_PI * x0 / R);
        sWin0 = std::sin(OFXS_PI * x0 / R);
        cWinStep = std::cos(OFXS_PI / (R * w));
        sWinStep = std::sin(OFXS_PI / (R * w));
        cSinc0 = cWin0;
        sSinc0 = sWin0;
        cSincStep = cWinStep;
        sSincStep = sWinStep;
        for (int r = 1; r < R; ++r) {
            ofxsFilterRotate(cWin0, sWin0, &cSinc0, &sSinc0);
            ofxsFilterRotate(cWinStep, sWinStep, &cSincStep, &sSincStep);
        }
    } else {
        cSinc0 = std::cos(OFXS_PI * x0);
        sSinc0 = std::sin(OFXS_PI * x0);
        cSincStep = std::cos(OFXS_PI / w);
        sSincStep = std::sin(OFXS_PI / w);
    }
    double sum = 0.;
    // up from the nearest tap
    double cSinc = cSinc0;
    double sSinc = sSinc0;
    double cWin = cWin0;
    double sWin = sWin0;
    for (int i = nearest; i < n; ++i) {
        sum += weight(i, sSinc, sWin);
        ofxsFilterRotate(cSincStep, sSincStep, &cSinc, &sSinc);
        if (lanczos) {
            ofxsFilterRotate(cWinStep, sWinStep, &cWin, &sWin);
        }
    }
    // down from it
    cSinc = cSinc0;
    sSinc = sSinc0;
    cWin = cWin0;
    sWin = sWin0;
    for (int i = nearest - 1; i >= 0; --i) {
        ofxsFilterRotate(cSincStep, -sSincStep, &cSinc, &sSinc);
        if (lanczos) {
            ofxsFilterRotate(cWinStep, -sWinStep, &cWin, &sWin);
        }
        sum += weight(i, sSinc, sWin);
    }

    return sum;
}

// The taps of the kernel widened by w (clamped, see ofxsFilterPrefilterClampWidth) at the source
// coordinate f along one axis: the pixels whose centre (i + 0.5) is within radius * w of f. The source
// image has the bounds [b1, b2) and the RoD [r1, r2) along that axis. The taps are clamped to the bounds
// without Black Outside. With it, only the pixels beyond the RoD are black: a tap between the bounds and
// the RoD was not fetched (a transform the host attached to the source may need a larger footprint than
// the RoI) and is clamped to the bounds too; there is none when the RoI covers the footprint. False if
// there is no tap or the weights sum to 0 (e.g. near the int range limits).
template <FilterEnum filter>
bool
ofxsFilterPrefilterTaps(double f,
                        double w,
                        bool blackOutside,
                        int b1,
                        int b2,
                        int r1,
                        int r2,
                        OfxsFilterPrefilterTaps* taps)
{
    const double radius = ofxsFilterRadius(filter);
    const int i1 = ofxsFloorToPixel(f - 0.5 - radius * w) + 1;
    const int n = (std::min)( ofxsFloorToPixel(f - 0.5 + radius * w) - i1 + 1, OfxsFilterPrefilterTaps::capacity );
    double sum = 0.;
    if constexpr ( (filter == eFilterLanczos4) || (filter == eFilterLanczos6) || (filter == eFilterSinc4) ) {
        sum = ofxsFilterPrefilterSincWeights<filter>(f, w, i1, n, taps->k);
    } else {
        for (int i = 0; i < n; ++i) {
            taps->k[i] = ofxsFilterKernel(filter, (i1 + i + 0.5 - f) / w);
            sum += taps->k[i];
        }
    }

    return ofxsFilterTapsNormalise(i1, n, sum, blackOutside, b1, b2, r1, r2, taps);
}

// The same, for a filter known at run time (OfxsFilterPrefilterSeparable computes its taps once per line or
// position): a switch to the compile-time versions, so
// that the per-pixel render keeps its kernel known at compile time
inline bool
ofxsFilterPrefilterTaps(FilterEnum filter,
                        double f,
                        double w,
                        bool blackOutside,
                        int b1,
                        int b2,
                        int r1,
                        int r2,
                        OfxsFilterPrefilterTaps* taps)
{
    switch (filter) {
#define OFXS_FILTER_CASE(F) \
    case F: \
        return ofxsFilterPrefilterTaps<F>(f, w, blackOutside, b1, b2, r1, r2, taps);
    OFXS_FILTER_CASE(eFilterImpulse) OFXS_FILTER_CASE(eFilterBox) OFXS_FILTER_CASE(eFilterBilinear)
    OFXS_FILTER_CASE(eFilterCubic) OFXS_FILTER_CASE(eFilterKeys) OFXS_FILTER_CASE(eFilterSimon)
    OFXS_FILTER_CASE(eFilterRifman) OFXS_FILTER_CASE(eFilterMitchell) OFXS_FILTER_CASE(eFilterParzen)
    OFXS_FILTER_CASE(eFilterNotch) OFXS_FILTER_CASE(eFilterLanczos4) OFXS_FILTER_CASE(eFilterLanczos6)
    OFXS_FILTER_CASE(eFilterSinc4)
#undef OFXS_FILTER_CASE
    }

    return false;
}

// Deringing's clamp of v to the range [lo, hi] of the values a pass read: none if the range is empty (no value read,
// or only NaNs, which the comparisons skip), and a NaN stays NaN, as without Deringing (FilterClampEnum)
template <class A>
inline A
ofxsFilterClampToPass(const A& v,
                      const A& lo,
                      const A& hi)
{
    return ( (lo <= hi) && !ofxsFilterIsNaN(v) ) ? (std::max)( lo, (std::min)(v, hi) ) : v;
}

// Deringing's first pass of Exact (ofxsFilterPrefilterSum, OfxsFilterPrefilterSeparable): into r, the sum of the
// source row row (the pixels of the bounds' row, from its start) under the n taps k, index (see
// OfxsFilterPrefilterTaps; black, some tap is black: a zero sample), clamped to the range of the taps it read
// (ofxsFilterClampToPass). Returns whether a tap is inside the bounds. It depends only on the taps and the row, so
// that the per-pixel render and Exact's two-pass render give the same row results, within a few units in the last
// place (the compiler may contract the two differently).
template <class PIX, int nComponents, class A = double>
bool
ofxsFilterPrefilterRowPass(const PIX* row,
                           const double* k,
                           const int* index,
                           int n,
                           bool black,
                           A* r)
{
    A lo[nComponents];
    A hi[nComponents];
    for (int c = 0; c < nComponents; ++c) {
        r[c] = 0.;
        lo[c] = black ? 0. : HUGE_VAL; // a black tap is a zero sample of the range
        hi[c] = black ? 0. : -HUGE_VAL;
    }
    bool any = false;
    if ( (n > 0) && (index[0] >= 0) && (index[n - 1] - index[0] == n - 1) ) {
        // consecutive pixels (the indices don't decrease): two partial sums (even and odd taps), to break the
        // dependency chain of the additions, as ofxsFilterPrefilterSum
        any = true;
        const PIX* p = row + index[0] * nComponents;
        A r1[nComponents];
        for (int c = 0; c < nComponents; ++c) {
            r1[c] = 0.;
        }
        int i = 0;
        for (; i + 1 < n; i += 2) {
            for (int c = 0; c < nComponents; ++c) {
                const A a = (double)p[i * nComponents + c];
                const A b = (double)p[(i + 1) * nComponents + c];
                r[c] += k[i] * a;
                r1[c] += k[i + 1] * b;
                lo[c] = (std::min)( lo[c], (std::min)(a, b) );
                hi[c] = (std::max)( hi[c], (std::max)(a, b) );
            }
        }
        if (i < n) {
            for (int c = 0; c < nComponents; ++c) {
                const A a = (double)p[i * nComponents + c];
                r[c] += k[i] * a;
                lo[c] = (std::min)(lo[c], a);
                hi[c] = (std::max)(hi[c], a);
            }
        }
        for (int c = 0; c < nComponents; ++c) {
            r[c] += r1[c];
        }
    } else {
        for (int i = 0; i < n; ++i) {
            if (index[i] < 0) {
                continue;
            }
            any = true;
            const PIX* p = row + index[i] * nComponents;
            for (int c = 0; c < nComponents; ++c) {
                const A a = (double)p[c];
                r[c] += k[i] * a;
                lo[c] = (std::min)(lo[c], a);
                hi[c] = (std::max)(hi[c], a);
            }
        }
    }
    for (int c = 0; c < nComponents; ++c) {
        r[c] = ofxsFilterClampToPass(r[c], lo[c], hi[c]);
    }

    return any;
}

// The sum of the source pixels of srcImg (which has pixel data) under the separable taps tx along x and ty
// along y (see ofxsFilterPrefilterTaps), into tmpPix: sum_j ty.k[j] (sum_i tx.k[i] p(i, j)), row by row (on the
// limits, column by column, as the two-pass render), the black taps (outside the bounds) zero samples. With clamp,
// the result is clamped to the range of the taps; with clamp and clampMode eFilterClampNegative (Deringing), per
// pass instead: each row's sum to the range of its taps (ofxsFilterPrefilterRowPass), then the sum of those row
// results to their range (FilterClampEnum), row by row in both renders. ofxsFilterInterpolate2DPrefilter() and
// Feline (ofxsFilterInterpolate2DFeline) share it, through ofxsFilterPrefilterSum. A is the type of the sums:
// double, or OfxsFilterLimit for their limits. Returns whether a sum was NaN before its clamp.
template <class PIX, int nComponents, bool clamp, class A>
bool
ofxsFilterPrefilterSumOf(const OfxsFilterPrefilterTaps& tx,
                         const OfxsFilterPrefilterTaps& ty,
                         const OFX::Image *srcImg,
                         float *tmpPix,
                         FilterClampEnum clampMode)
{
    const OfxRectI& bounds = srcImg->getBounds();
    const int nx = tx.n;
    const int ny = ty.n;
    const double* kx = tx.k;
    const double* ky = ty.k;

    // the output is sum_j ky[j] * (sum_i kx[i] * p(i, j)), row by row. The taps outside the bounds are
    // black (a zero sample): their offset in a row is -1, and their row has no pointer
    const char* data = (const char*)srcImg->getPixelData();
    const std::ptrdiff_t rowBytes = srcImg->getRowBytes();
    if ( clamp && (clampMode == FilterClampEnum::eFilterClampNegative) ) {
        // Deringing: the rows, each clamped to its taps, then the column of row results, clamped to their range (a
        // black row is a zero result)
        A acc[nComponents];
        A vmin[nComponents];
        A vmax[nComponents];
        for (int c = 0; c < nComponents; ++c) {
            acc[c] = 0.;
            vmin[c] = ty.black ? 0. : HUGE_VAL;
            vmax[c] = ty.black ? 0. : -HUGE_VAL;
        }
        bool any = false;
        for (int j = 0; j < ny; ++j) {
            if (ty.index[j] < 0) {
                continue;
            }
            A r[nComponents];
            any = ofxsFilterPrefilterRowPass<PIX, nComponents, A>( (const PIX*)(data + ty.index[j] * rowBytes), kx, tx.index, nx, tx.black, r ) || any;
            for (int c = 0; c < nComponents; ++c) {
                acc[c] += ky[j] * ofxsFilterPassLimit(r[c]);
                vmin[c] = (std::min)(vmin[c], r[c]);
                vmax[c] = (std::max)(vmax[c], r[c]);
            }
        }
        const bool nan = ofxsFilterAnyNaN<nComponents>(acc);
        for (int c = 0; c < nComponents; ++c) {
            tmpPix[c] = (float)( any ? ofxsFilterLimitValue( ofxsFilterClampToPass(acc[c], vmin[c], vmax[c]) ) : 0. );
        }

        return nan;
    }
    const bool black = tx.black || ty.black;
    A acc[nComponents];
    A vmin[nComponents];
    A vmax[nComponents];
    for (int c = 0; c < nComponents; ++c) {
        acc[c] = 0.;
        vmin[c] = black ? 0. : HUGE_VAL; // a black tap is a zero sample of the clamp range
        vmax[c] = black ? 0. : -HUGE_VAL;
    }
    bool any = false;
    if constexpr ( std::is_same<A, OfxsFilterLimit>::value ) {
        // on the limits, column by column, each column's sum its limit (ofxsFilterPassLimit), as the two-pass render
        // takes them (OfxsFilterPrefilterSeparable: its vertical pass, then its line), so that both give the same limit
        // (the two orders can give opposite infinities)
        for (int i = 0; i < nx; ++i) {
            if (tx.index[i] < 0) {
                continue;
            }
            A col[nComponents];
            for (int c = 0; c < nComponents; ++c) {
                col[c] = 0.;
            }
            for (int j = 0; j < ny; ++j) {
                if (ty.index[j] < 0) {
                    continue;
                }
                any = true;
                const PIX* p = (const PIX*)(data + ty.index[j] * rowBytes) + tx.index[i] * nComponents;
                for (int c = 0; c < nComponents; ++c) {
                    col[c] += ky[j] * A( (double)p[c] );
                    if (clamp) {
                        vmin[c] = (std::min)(vmin[c], A( (double)p[c] ));
                        vmax[c] = (std::max)(vmax[c], A( (double)p[c] ));
                    }
                }
            }
            for (int c = 0; c < nComponents; ++c) {
                acc[c] += kx[i] * ofxsFilterPassLimit(col[c]);
            }
        }
    } else if ( (bounds.x1 <= tx.first) && (tx.first + nx <= bounds.x2) && (bounds.y1 <= ty.first) && (ty.first + ny <= bounds.y2) ) {
        // the whole footprint is inside the bounds (the usual case), so no tap is clamped: consecutive
        // pixels in each row
        any = true;
        for (int j = 0; j < ny; ++j) {
            const PIX* p = (const PIX*)(data + ty.index[j] * rowBytes) + tx.index[0] * nComponents;
            // two partial sums (even and odd taps), to break the dependency chain of the additions
            A r0[nComponents];
            A r1[nComponents];
            for (int c = 0; c < nComponents; ++c) {
                r0[c] = 0.;
                r1[c] = 0.;
            }
            int i = 0;
            for (; i + 1 < nx; i += 2) {
                for (int c = 0; c < nComponents; ++c) {
                    r0[c] += kx[i] * A( (double)p[i * nComponents + c] );
                    r1[c] += kx[i + 1] * A( (double)p[(i + 1) * nComponents + c] );
                }
            }
            if (i < nx) {
                for (int c = 0; c < nComponents; ++c) {
                    r0[c] += kx[i] * A( (double)p[i * nComponents + c] );
                }
            }
            for (int c = 0; c < nComponents; ++c) {
                acc[c] += ky[j] * (r0[c] + r1[c]);
            }
            if (clamp) {
                for (int i = 0; i < nx; ++i) {
                    for (int c = 0; c < nComponents; ++c) {
                        vmin[c] = (std::min)(vmin[c], A( (double)p[i * nComponents + c] ));
                        vmax[c] = (std::max)(vmax[c], A( (double)p[i * nComponents + c] ));
                    }
                }
            }
        }
    } else {
        const PIX* rows[kOfxsFilterPrefilterMaxTaps];
        int offsets[kOfxsFilterPrefilterMaxTaps];
        for (int j = 0; j < ny; ++j) {
            rows[j] = (ty.index[j] >= 0) ? (const PIX*)(data + ty.index[j] * rowBytes) : NULL;
        }
        for (int i = 0; i < nx; ++i) {
            offsets[i] = (tx.index[i] >= 0) ? tx.index[i] * nComponents : -1;
        }
        for (int j = 0; j < ny; ++j) {
            const PIX* row = rows[j];
            if (!row) {
                continue;
            }
            A r[nComponents];
            for (int c = 0; c < nComponents; ++c) {
                r[c] = 0.;
            }
            for (int i = 0; i < nx; ++i) {
                if (offsets[i] < 0) {
                    continue;
                }
                any = true;
                const PIX* p = row + offsets[i];
                for (int c = 0; c < nComponents; ++c) {
                    r[c] += kx[i] * A( (double)p[c] );
                    if (clamp) {
                        vmin[c] = (std::min)(vmin[c], A( (double)p[c] ));
                        vmax[c] = (std::max)(vmax[c], A( (double)p[c] ));
                    }
                }
            }
            for (int c = 0; c < nComponents; ++c) {
                acc[c] += ky[j] * r[c];
            }
        }
    }
    const bool nan = any && ofxsFilterAnyNaN<nComponents>(acc); // before the clamp, which gives a NaN the lower bound
    for (int c = 0; c < nComponents; ++c) {
        A I = any ? acc[c] : A(0.);
        if (clamp && any) {
            I = (std::max)( vmin[c], (std::min)(I, vmax[c]) );
        }
        tmpPix[c] = (float)ofxsFilterLimitValue(I);
    }

    return nan;
} // ofxsFilterPrefilterSumOf

// ofxsFilterPrefilterSumOf on the limits of the samples (OfxsFilterLimit), into tmpPix: the channels whose double sum
// was finite get the same values
template <class PIX, int nComponents, bool clamp>
NEVER_INLINE
void
ofxsFilterPrefilterSumLimit(const OfxsFilterPrefilterTaps& tx,
                            const OfxsFilterPrefilterTaps& ty,
                            const OFX::Image *srcImg,
                            float *tmpPix,
                            FilterClampEnum clampMode)
{
    ofxsFilterPrefilterSumOf<PIX, nComponents, clamp, OfxsFilterLimit>(tx, ty, srcImg, tmpPix, clampMode);
}

// The sum of the source pixels of srcImg under the separable taps tx and ty (ofxsFilterPrefilterSumOf), whose
// infinite samples give their limit (OfxsFilterLimit) and never a NaN: summed in double, then, where a sum was NaN
// before its clamp (one test per channel), again on the limits
template <class PIX, int nComponents, bool clamp>
void
ofxsFilterPrefilterSum(const OfxsFilterPrefilterTaps& tx,
                       const OfxsFilterPrefilterTaps& ty,
                       const OFX::Image *srcImg,
                       float *tmpPix,
                       FilterClampEnum clampMode = FilterClampEnum::eFilterClampSourceRange)
{
    const bool nan = ofxsFilterPrefilterSumOf<PIX, nComponents, clamp, double>(tx, ty, srcImg, tmpPix, clampMode);
    if ( UNLIKELY(nan) ) {
        ofxsFilterPrefilterSumLimit<PIX, nComponents, clamp>(tx, ty, srcImg, tmpPix, clampMode);
    }
}

// Interpolation using the given filter, with its kernel widened by the inverse of the scale where the
// transform scales the image down (prefiltering), instead of the bilinear supersampling of
// ofxsFilterInterpolate2DSuper(): the output pixel is the weighted mean of the source pixels under the
// widened kernel, separable along the axes of the source image. The width in x is the derivative of fx
// (the norm of (Jxx, Jxy)), in y the one of fy, clamped to [1, kOfxsFilterPrefilterMaxWidth]; where the
// transform does not scale down (both widths are 1), this is ofxsFilterInterpolate2D().
// Impulse and Box are not kernel filters: they use ofxsFilterInterpolate2DSuper().
// With clamp, the result is clamped to the range of the source pixels under the kernel; with clampMode
// eFilterClampNegative (Deringing), separably: each row's sum to its taps' range, then the column of row results to
// theirs (ofxsFilterPrefilterSum). Where it does not scale down, both clamp as ofxsFilterInterpolate2D().
// Cost: (2 R wx) (2 R wy) taps per output pixel, R the filter radius (ofxsFilterRadius: 1 for Bilinear and
// Cubic, 2 for the bicubic filters, Lanczos4 and Sinc4, 3 for Lanczos6): about a pass of that filter over
// the source at full resolution. That is cheap for Cubic and heavy for Lanczos6 at a big downscale: for
// example, a single-threaded 1920x1080 float RGBA output at scale 1/10 takes about 0.4 s with Cubic, 3.3 s
// with Lanczos6 and 0.9 s supersampled (Apple M5 Pro, 2026). Transform3x3 renders the scale-only and
// 90-degree transforms with OfxsFilterPrefilterSeparable instead, which gives the same result with about
// 2 R wy wx + 2 R wx taps per output pixel.
// Without downscaling it costs nothing more: this is ofxsFilterInterpolate2D(), and Transform3x3 widens
// the source RoI only by the widening (getPrefilterRoIExpansion). Transform3x3 turns it off for draft
// renders, but not in the RoI: kOfxImageEffectPropRenderQualityDraft is only set on "render calls, host"
// (ofxImageEffect.h), so getRegionsOfInterest can't know whether the render is a draft.
// note that the center of pixel (0,0) has pixel coordinates (0.5,0.5)
template <class PIX, int nComponents, FilterEnum filter, bool clamp>
void
ofxsFilterInterpolate2DPrefilter(double fx,
                                 double fy,            //!< coordinates of the pixel to be interpolated in srcImg in pixel coordinates
                                 double Jxx, //!< derivative of fx over x
                                 double Jxy, //!< derivative of fx over y
                                 double Jyx, //!< derivative of fy over x
                                 double Jyy, //!< derivative of fy over y
                                 const OFX::Image *srcImg, //!< image to be transformed
                                 bool blackOutside,
                                 float *tmpPix, //!< destination pixel in float format
                                 FilterClampEnum clampMode = FilterClampEnum::eFilterClampSourceRange) //!< clamp's neighbourhood
{
    if ( !ofxsFilterIsKernel(filter) || !srcImg || !srcImg->getPixelData() ) {
        ofxsFilterInterpolate2DSuper<PIX, nComponents, filter, clamp>(fx, fy, Jxx, Jxy, Jyx, Jyy, srcImg, blackOutside, tmpPix);

        return;
    }
    const double wx = ofxsFilterPrefilterWidth(Jxx, Jxy);
    const double wy = ofxsFilterPrefilterWidth(Jyx, Jyy);
    if ( !ofxsFilterWidthScalesDown(wx) && !ofxsFilterWidthScalesDown(wy) ) {
        // no downscaling (or a NaN derivative), as the edge decides (ofxsFilterWidthScalesDown)
        ofxsFilterInterpolate2D<PIX, nComponents, filter, clamp>(fx, fy, srcImg, blackOutside, tmpPix);

        return;
    }

    // The taps (see ofxsFilterPrefilterTaps), in the image's own pixel coordinates (the rows of a field
    // image). Every image has a RoD (Support throws without kOfxImagePropRegionOfDefinition); an empty one
    // (zeros) gives black outside the bounds.
    const OfxRectI& bounds = srcImg->getBounds();
    const OfxRectI& rod = srcImg->getRegionOfDefinition();
    OfxsFilterPrefilterTaps tx;
    OfxsFilterPrefilterTaps ty;
    if ( !ofxsFilterPrefilterTaps<filter>(fx, ofxsFilterPrefilterClampWidth(wx), blackOutside, bounds.x1, bounds.x2, rod.x1, rod.x2, &tx) ||
         !ofxsFilterPrefilterTaps<filter>(fy, ofxsFilterPrefilterClampWidth(wy), blackOutside, bounds.y1, bounds.y2, rod.y1, rod.y2, &ty) ) {
        // no tap (e.g. near the int range limits)
        ofxsFilterInterpolate2D<PIX, nComponents, filter, clamp>(fx, fy, srcImg, blackOutside, tmpPix);

        return;
    }
    ofxsFilterPrefilterSum<PIX, nComponents, clamp>(tx, ty, srcImg, tmpPix, clampMode);
} // ofxsFilterInterpolate2DPrefilter

// The filters of ofxsFilterInterpolate2DRows() are read from a table of this many entries per pixel, as the
// reference reads its own: the distance of a tap is rounded to an entry, and a filter widened by w goes through the
// table by round(64 / w) entries per pixel (ofxsFilterRowsEntries).
constexpr int kOfxsFilterRowsTable = 64;

// The clamp of the widths of ofxsFilterInterpolate2DRows(). The reference widens its filters until its table has
// one entry per pixel (round(64 / w) = 1, from w = 64 / 1.5); a wider filter reads the same entries, so any clamp
// from 64 / 1.5 renders the same: this one only keeps infinite widths, and the RoI, finite. Exact's widths stop at
// kOfxsFilterPrefilterMaxWidth, Feline's at kOfxsFilterFelineMaxWidth.
constexpr double kOfxsFilterRowsMaxWidth = kOfxsFilterRowsTable;

// The entries per pixel of the table for a filter widened by w (clamped by the caller, so w <= 64 and the result
// is at least 1): round(64 / w).
inline int
ofxsFilterRowsEntries(double w)
{
    return (std::max)( 1, (std::min)( kOfxsFilterRowsTable, (int)std::floor(kOfxsFilterRowsTable / w + 0.5) ) );
}

// How far from the sample position the taps of a filter widened by w (clamped) have a non-zero weight in
// ofxsFilterInterpolate2DRows(), in source pixels between the sample and a tap's centre: the radius R in entries
// (R * 64), plus the half entry of the rounding of a tap's distance, over the entries per pixel. The table rounds
// the width: this is up to 50 % more than R w (w just above 64 / 1.5, which reads one entry per pixel), and it grows
// with w, up to 64 R + 0.5 pixels. The taps and the RoI (Transform3x3Plugin::getPrefilterRoIExpansion) both use it.
inline double
ofxsFilterRowsReach(FilterEnum filter,
                    double w)
{
    return (ofxsFilterRadius(filter) * kOfxsFilterRowsTable + 0.5) / ofxsFilterRowsEntries(w);
}

// The largest radius of the tables of ofxsFilterInterpolate2DRows() (Lanczos6's)
constexpr int kOfxsFilterRowsTableRadius = 3;

// The most taps of a filter of ofxsFilterInterpolate2DRows() along one axis: the pixels within its largest reach
// (64 R + 0.5, one entry per pixel) of the sample, 2 (64 R + 0.5) = 128 R + 1 (385 for Lanczos6, 129 for Cubic),
// plus two spares for the rounding of the tap bounds. Sized per filter, so that the arrays of the other filters (on
// the stack) are no larger than they need.
constexpr int
ofxsFilterRowsMaxTaps(FilterEnum filter)
{
    return 2 * ofxsFilterRadius(filter) * kOfxsFilterRowsTable + 3;
}

// The taps of a filter of ofxsFilterInterpolate2DRows() along one axis (ofxsFilterRowsTaps).
template <FilterEnum filter>
using OfxsFilterRowsTaps = OfxsFilterTaps<ofxsFilterRowsMaxTaps(filter)>;

// The variants of Rows, as a compile-time parameter of its kernels (ofxsFilterRowsTaps, ofxsFilterInterpolate2DRows,
// OfxsFilterRowsRow and transform3x3InterpolateRow): Rows itself (OfxsFilterRowsTraits, every flag false) and
// Rows (compat) (OfxsFilterRowsCompatTraits), which also reproduces the reference host's defects, each under its flag
// (doc/filtering.md, "Rows (compat)"). Each defect's code is under if constexpr, so that Rows compiles to the code
// it has without them.
struct OfxsFilterRowsTraits
{
    // the Mitchell table is the cubic of B = C = 0.33 (ofxsFilterRowsTable)
    static constexpr bool mitchell033 = false;
    // the distance of each tap in entries is rounded to single precision before its entry is taken (ofxsFilterRowsTaps)
    static constexpr bool floatTaps = false;
    // where the width is over 48, every tap reads the entry floor(d) + 1 of its distance d, not the nearest one
    // (ofxsFilterRowsNextEntry)
    static constexpr bool nextEntryAbove48 = false;
    // with Black Outside, only the output pixels that meet the image of the source grown by one pixel are rendered
    // (transform3x3InterpolateRow)
    static constexpr bool cutEdge = false;
    // in perspective, the width across a row is a line over the source columns (ofxsFilterRowsCrossOfRow)
    static constexpr bool perspectiveLine = false;
    // with Black Outside, an affine transform with H(0,0) = 1 that is not a copy (a translation, a skew) repeats the
    // edge columns of the source along the row (ofxsFilterRowsRepeatsEdge)
    static constexpr bool repeatEdgeX = false;
    // the sums are not guarded: where infinite samples make a NaN (0 x inf, inf - inf), it stays, as before the
    // other filters got their limits (OfxsFilterLimit)
    static constexpr bool plainSums = false;
    // the samples of weight 0 within ofxsFilterRowsZeroReach() entries are read too, along the row and, where the row
    // has a slope, across it, so that one that is not finite makes the pixel NaN (0 x inf, 0 x NaN), as the reference
    // does (ofxsFilterRowsZeroTapsPixel)
    static constexpr bool zeroTaps = false;
    // Impulse: on a translation, a tie goes to the lower pixel; with Black Outside, where the taps along the row repeat
    // the edge (repeatEdgeX), the edge column is read beyond the source; without it, the row's line stops where it leaves
    // the source grown by one pixel across the row (ofxsFilterRowsImpulseCompat)
    static constexpr bool impulseEdges = false;
};

// Rows (compat): Rows with the reference host's defects
struct OfxsFilterRowsCompatTraits
{
    static constexpr bool mitchell033 = true;
    static constexpr bool floatTaps = true;
    static constexpr bool nextEntryAbove48 = true;
    static constexpr bool cutEdge = true;
    static constexpr bool perspectiveLine = true;
    static constexpr bool repeatEdgeX = true;
    static constexpr bool plainSums = true;
    static constexpr bool zeroTaps = true;
    static constexpr bool impulseEdges = true;
};

// The B = C of the Mitchell table of Rows (compat): measured, the reference's kernel is 0.89 at 0 and 0.055 at one
// pixel, the cubic of B = C = 0.33, not 8 / 9 and 1 / 18 (B = C = 1 / 3, Mitchell's, which Rows reads)
constexpr double kOfxsFilterRowsCompatMitchellBC = 0.33;

// Where the width of a filter of Rows (compat) is over this, each of its taps reads the entry floor(d) + 1 of its
// distance d in entries, not the nearest one: half an entry later on average, and at a tie the entry after it
// (measured: the line impulses of shrinks by 48 and less, 48.0001 and more, ties or not)
constexpr double kOfxsFilterRowsCompatNextEntryWidth = 48.;

// The table of a filter for ofxsFilterInterpolate2DRows(): a pointer to its entry 0, valid from -3 * 64 to 3 * 64
// (the largest radius, Lanczos6's), the kernel at entry / 64 pixels from the sample (0 beyond its radius).
// The truncated kernels of the sinc-based filters do not sum to 1 over the taps of an image that is not
// scaled (one pixel apart). The reference corrects its table for it, and so does this one: the entry within
// half a pixel of the sample (-32 < entry <= 32) is 1 minus the other entries one pixel apart (measured with
// Lanczos4, Lanczos6 and Sinc4: the weights are its, to 5 decimals). The other filters sum to 1 as they
// are. Mitchell is the Mitchell-Netravali cubic with B = C = 1 / 3, as in the other options (8 / 9 at 0, 1 / 18 at
// one pixel); with mitchell033 (Rows (compat)), the reference's, B = C = kOfxsFilterRowsCompatMitchellBC (and its
// weights at the entry -128, ofxsFilterRowsResidue). The table is built at the first use (thread-safe), and a caller
// reads the pointer once per axis.
template <FilterEnum filter, bool mitchell033 = false>
const double*
ofxsFilterRowsTable()
{
    constexpr int N = kOfxsFilterRowsTable;
    constexpr int R = kOfxsFilterRowsTableRadius;
    struct Table
    {
        double k[2 * R * N + 1];

        Table()
        {
            for (int e = -R * N; e <= R * N; ++e) {
                if constexpr (mitchell033 && (filter == eFilterMitchell)) {
                    k[e + R * N] = ofxsFilterBCKernel(kOfxsFilterRowsCompatMitchellBC, kOfxsFilterRowsCompatMitchellBC, (double)e / N);
                } else {
                    k[e + R * N] = ofxsFilterKernel(filter, (double)e / N);
                }
            }
            if constexpr ( (filter == eFilterLanczos4) || (filter == eFilterLanczos6) || (filter == eFilterSinc4) ) {
                for (int e = -N / 2 + 1; e <= N / 2; ++e) {
                    double others = 0.;
                    for (int j = -R; j <= R; ++j) {
                        if ( (j != 0) && (std::abs(e + j * N) <= R * N) ) {
                            others += k[e + j * N + R * N];
                        }
                    }
                    k[e + R * N] = 1. - others;
                }
            }
        }
    };
    static const Table table;

    return table.k + R * N;
}

// The entry of the table of ofxsFilterRowsTable() (0 beyond it), for the tests.
template <FilterEnum filter>
double
ofxsFilterRowsKernel(int entry)
{
    constexpr int RN = kOfxsFilterRowsTableRadius * kOfxsFilterRowsTable;

    return (std::abs(entry) <= RN) ? ofxsFilterRowsTable<filter>()[entry] : 0.;
}

// The entry offset of Rows' taps at n entries per pixel at the source coordinate f: the tap of the pixel i reads the
// table entry i * n + ofxsFilterRowsEntryOffset(f, n), the nearest to its distance (i + 0.5 - f) * n, a tie going to
// the lower entry (ofxsFilterRowsTaps). One function, so that every user rounds it the same way.
inline double
ofxsFilterRowsEntryOffset(double f,
                          int n)
{
    return std::ceil(n * 0.5 - 0.5 - f * n);
}

// Q = q n + p with p in [0, n), q = floor(Q / n), for |Q| < 1e9 and n in [1, 64] (kOfxsFilterRowsTable), from
// inverse = 1. / n (the phase of the taps of Rows' row buffer, OfxsFilterRowsRow::tableTaps): the product Q inverse is
// within 2^-52 |Q / n| of Q / n, so truncated it is floor(Q / n), one above it for negative Q (truncation goes up),
// or one below it where Q is a positive multiple of n and the product rounds below (n = 49: 49 * (1. / 49) is
// 1 - 2^-53); one correction then gives q and p. An integer division at every column of a sloped row took a tenth of
// the time of a rotation, and std::floor (with GCC on x86-64 without SSE4.1) almost as much.
inline void
ofxsFilterRowsPhase(int Q,
                    int n,
                    double inverse,
                    int* q,
                    int* p)
{
    int qq = (int)(Q * inverse);
    int pp = Q - qq * n;
    if (pp < 0) {
        pp += n;
        --qq;
    } else if (pp >= n) {
        pp -= n;
        ++qq;
    }
    *q = qq;
    *p = pp;
}

// Whether the taps of the variant Traits of Rows, for a filter widened by w (clamped), read the entry floor(d) + 1 of
// their distance d in entries (nextEntryAbove48, w over kOfxsFilterRowsCompatNextEntryWidth), not the nearest one
template <class Traits>
constexpr bool
ofxsFilterRowsNextEntry(double w)
{
    if constexpr (Traits::nextEntryAbove48) {
        return w > kOfxsFilterRowsCompatNextEntryWidth;
    } else {
        return false;
    }
}

// ofxsFilterRowsEntryOffset for the variant Traits of Rows, for a filter widened by w (clamped): where
// ofxsFilterRowsNextEntry, the tap of the pixel i reads the entry floor(d) + 1 of its distance d = (i + 0.5 - f) n,
// that is i n + floor(n / 2 - f n) + 1 (Rows (compat), as the reference reads it)
template <class Traits>
inline double
ofxsFilterRowsEntryOffsetOf(double f,
                            int n,
                            double w)
{
    if ( ofxsFilterRowsNextEntry<Traits>(w) ) {
        return std::floor(n * 0.5 - f * n) + 1.;
    }

    return ofxsFilterRowsEntryOffset(f, n);
}

// With floatTaps (Rows (compat)): whether the taps of a filter at f, n entries per pixel (the width w, clamped), are
// within single precision of the distance where their entry changes (half an entry, or where ofxsFilterRowsNextEntry
// a whole one). Every tap's distance (i + 0.5 - f) n has the same fraction, and is at
// most R + 2 n entries (R the filter's radius in entries): within a relative 2^-24 of that change, the rounding of
// the distance to single precision, which the reference does, may move it across, so those taps are rounded one by one
// (ofxsFilterRowsTaps); the others read the entries that one rounding for all the taps gives. Always false for Rows.
template <class Traits, FilterEnum filter>
inline bool
ofxsFilterRowsNearTie(double f,
                      int n,
                      double w)
{
    if constexpr (Traits::floatTaps) {
        const bool whole = ofxsFilterRowsNextEntry<Traits>(w);
        const double c = n * 0.5 - f * n + (whole ? 0. : 0.5); // the change of entry at an integer c
        const double tol = (ofxsFilterRadius(filter) * kOfxsFilterRowsTable + 2. * n) * 0x1p-23;

        return std::abs( c - std::floor(c + 0.5) ) <= tol;
    } else {
        return false;
    }
}

// The taps of ofxsFilterInterpolate2DRows() along one axis, as ofxsFilterPrefilterTaps() but for the table:
// the kernel widened by w (clamped by the caller, see ofxsFilterPrefilterClampWidth) at the source coordinate
// f, on the pixels whose centre is within ofxsFilterRowsReach() of f. Some of the weights may be 0. Traits: the
// variant of Rows (OfxsFilterRowsTraits); Rows (compat) reads its own Mitchell table, and the entries as the reference
// reads them (ofxsFilterRowsEntryOffsetOf, ofxsFilterRowsNearTie).
template <FilterEnum filter, class Traits = OfxsFilterRowsTraits>
bool
ofxsFilterRowsTaps(double f,
                   double w,
                   bool blackOutside,
                   int b1,
                   int b2,
                   int r1,
                   int r2,
                   OfxsFilterRowsTaps<filter>* taps)
{
    constexpr int RN = kOfxsFilterRowsTableRadius * kOfxsFilterRowsTable;
    const int entries = ofxsFilterRowsEntries(w);
    const double reach = ofxsFilterRowsReach(filter, w);
    const int i1 = ofxsFloorToPixel(f - 0.5 - reach) + 1;
    const int n = (std::min)( ofxsFloorToPixel(f - 0.5 + reach) - i1 + 1, OfxsFilterRowsTaps<filter>::capacity );
    const double* table = ofxsFilterRowsTable<filter, Traits::mitchell033>();
    double sum = 0.;
    if constexpr (Traits::floatTaps) {
        if ( ofxsFilterRowsNearTie<Traits, filter>(f, entries, w) ) {
            // each tap's distance in entries rounded to single precision, then its entry (Rows (compat))
            const bool whole = ofxsFilterRowsNextEntry<Traits>(w);
            for (int i = 0; i < n; ++i) {
                const double d = (double)(float)( (i1 + i + 0.5 - f) * entries );
                const double entry = whole ? std::floor(d) + 1. : std::ceil(d - 0.5);
                taps->k[i] = (std::abs(entry) <= RN) ? table[(int)entry] : 0.;
                sum += taps->k[i];
            }

            return ofxsFilterTapsNormalise(i1, n, sum, blackOutside, b1, b2, r1, r2, taps);
        }
    }
    // The entry of the pixel i is the nearest to its distance (i + 0.5 - f) * entries; a tie (a tap exactly half an
    // entry away) goes to the lower entry, as the reference does: ceil((i + 0.5 - f) * entries - 0.5), that is
    // i * entries + q, with q = ceil(entries / 2 - 0.5 - f * entries) computed once for all the taps
    // (ofxsFilterRowsEntryOffset). In exact arithmetic the same entries; in double, the taps on a tie read the same entry
    // as the reference, where the distance of each tap, rounded on its own, can land a few ulps on either side of the tie.
    const double q = ofxsFilterRowsEntryOffsetOf<Traits>(f, entries, w);
    const double e0 = (double)i1 * entries + q; // the entry of the first tap, within RN + entries of 0
    if ( !(std::abs(e0) <= 2 * RN) ) {
        // f too large (beyond about 1e14) for the entries to be computed: no tap (taps->n is 0)
        return ofxsFilterTapsNormalise(i1, 0, 0., blackOutside, b1, b2, r1, r2, taps);
    }
    const int e = (int)e0;
    for (int i = 0; i < n; ++i) {
        const int entry = e + i * entries;
        taps->k[i] = (std::abs(entry) <= RN) ? table[entry] : 0.;
        sum += taps->k[i];
    }

    return ofxsFilterTapsNormalise(i1, n, sum, blackOutside, b1, b2, r1, r2, taps);
}

// The part of ofxsFilterInterpolate2DRows() of one column (or row) along the row: the samples at base + index[j] * step,
// weighted by ka * k[j] (skipped where that is 0), added to acc in order, and with clamp their range to vmin and vmax;
// with checkBlack, the taps outside the bounds (index < 0) set *black instead (and with zeroInRange, they are zero
// samples of the range too). Whether a sample was read. The sums run in local copies, for the compilers: with the
// caller's arrays in the loop, GCC 13 (x86-64) spilled half of each pixel to the stack and read it back whole, a
// store-forwarding stall at every tap.
template <class PIX, int nComponents, bool clamp, bool checkBlack, bool zeroInRange = false, class A = double>
ALWAYS_INLINE bool
ofxsFilterRowsColumnSumInlined(const char* base,
                                std::ptrdiff_t step,
                                double ka,
                                const double* k,
                                const int* index,
                                int n,
                                A* acc,
                                A* vmin,
                                A* vmax,
                                bool* black)
{
    A a[nComponents];
    A lo[nComponents];
    A hi[nComponents];
    for (int c = 0; c < nComponents; ++c) {
        a[c] = acc[c];
        lo[c] = clamp ? vmin[c] : A(0.);
        hi[c] = clamp ? vmax[c] : A(0.);
    }
    bool read = false;
    for (int j = 0; j < n; ++j) {
        const double w = ka * k[j];
        if (w == 0.) {
            continue;
        }
        if ( checkBlack && (index[j] < 0) ) {
            *black = true; // outside the bounds: a zero sample
            if constexpr (clamp && zeroInRange) {
                for (int c = 0; c < nComponents; ++c) {
                    lo[c] = (std::min)( lo[c], A(0.) );
                    hi[c] = (std::max)( hi[c], A(0.) );
                }
            }

            continue;
        }
        read = true;
        const PIX* p = (const PIX*)(base + index[j] * step);
        for (int c = 0; c < nComponents; ++c) {
            a[c] += w * ofxsFilterAcc<A>(p[c]);
            if (clamp) {
                lo[c] = (std::min)( lo[c], ofxsFilterAcc<A>(p[c]) );
                hi[c] = (std::max)( hi[c], ofxsFilterAcc<A>(p[c]) );
            }
        }
    }
    for (int c = 0; c < nComponents; ++c) {
        acc[c] = a[c];
        if (clamp) {
            vmin[c] = lo[c];
            vmax[c] = hi[c];
        }
    }

    return read;
}

// ofxsFilterRowsColumnSumInlined, left for the compiler to inline or not: the pixels of Rows computed one at a time
// (ofxsFilterInterpolate2DRows).
template <class PIX, int nComponents, bool clamp, bool checkBlack, bool zeroInRange = false, class A = double>
inline bool
ofxsFilterRowsColumnSum(const char* base,
                        std::ptrdiff_t step,
                        double ka,
                        const double* k,
                        const int* index,
                        int n,
                        A* acc,
                        A* vmin,
                        A* vmax,
                        bool* black)
{
    return ofxsFilterRowsColumnSumInlined<PIX, nComponents, clamp, checkBlack, zeroInRange, A>(base, step, ka, k, index, n, acc, vmin, vmax, black);
}

// The flags of a column (or row) result of Rows (ofxsFilterRowsColumn)
constexpr unsigned char kOfxsFilterRowsAny = 1; // a pixel inside the bounds has a nonzero weight
constexpr unsigned char kOfxsFilterRowsBlack = 2; // a tap outside the bounds has a nonzero weight (a zero sample)

// The end of a column result of the passes of Rows (ofxsFilterRowsColumn): with perPass (Deringing), clamped to the
// range [lo, hi] of what it read; with clipNegative (Clamp), then 0 where negative
template <class A>
inline A
ofxsFilterRowsColumnEnd(A v,
                        const A& lo,
                        const A& hi,
                        bool perPass,
                        bool clipNegative)
{
    if (perPass) {
        v = ofxsFilterClampToPass(v, lo, hi);
    }

    return clipNegative ? ofxsFilterClipNegative(v) : v;
}

// The filter across the row of Rows in one column (or row), as a pass of its own: the first pass of the reference
// host's (eFilterClampNegative), and the column results of the row buffer (OfxsFilterRowsRow). The taps k, index (n of
// them; black: some are outside the bounds, index -1, a zero sample) of the column whose pixels are at
// base + index[j] * step (base null: a column beyond the source, every tap a zero sample), into r. With range, lo and
// hi get the range of the pixels read with a nonzero weight, and with perPass (Deringing's passes) the zero samples
// too, and r is clamped to it; with clipNegative, r is then 0 where negative (ofxsFilterRowsColumnEnd). Returns the
// flags of the result (kOfxsFilterRowsAny, kOfxsFilterRowsBlack). Never inlined, with its sums always inlined: the
// compilers disagree on inlining the sums into the row buffer's loop over the columns of a row with a slope
// (OfxsFilterRowsRow::compute). GCC 13 stopped doing it once the register blocks of computeRange were in the same file,
// and the rotations and perspectives took up to 12 % longer; forced, they took up to 1.4 times as long with Apple clang.
// The pixels of Rows computed one at a time in passes (ofxsFilterInterpolate2DRows with Clamp in the new versions or
// Deringing: motion blur, pixels not scaled down) call it out of line too, once per column of each pixel.
template <class PIX, int nComponents, bool range, class A = double>
NEVER_INLINE
unsigned char
ofxsFilterRowsColumn(const char* base,
                     std::ptrdiff_t step,
                     const double* k,
                     const int* index,
                     int n,
                     bool black,
                     bool perPass,
                     bool clipNegative,
                     A* r,
                     typename std::common_type<A>::type* lo, // (not deduced: nullptr without range)
                     typename std::common_type<A>::type* hi)
{
    ofxsFilterFill<nComponents, A>( r, A(0.) );
    if (range) {
        ofxsFilterFill<nComponents, A>( lo, A(HUGE_VAL) );
        ofxsFilterFill<nComponents, A>( hi, A(-HUGE_VAL) );
    }
    bool any = false;
    bool zero = false; // a zero sample has a nonzero weight
    if (!base) {
        for (int j = 0; (j < n) && !zero; ++j) {
            zero = (k[j] != 0.);
        }
        if (range && perPass && zero) {
            for (int c = 0; c < nComponents; ++c) {
                lo[c] = 0.;
                hi[c] = 0.;
            }
        }
    } else if (!black) {
        any = ofxsFilterRowsColumnSumInlined<PIX, nComponents, range, false, false, A>(base, step, 1., k, index, n, r, lo, hi, &zero);
    } else if (perPass) {
        any = ofxsFilterRowsColumnSumInlined<PIX, nComponents, range, true, true, A>(base, step, 1., k, index, n, r, lo, hi, &zero);
    } else {
        any = ofxsFilterRowsColumnSumInlined<PIX, nComponents, range, true, false, A>(base, step, 1., k, index, n, r, lo, hi, &zero);
    }
    for (int c = 0; c < nComponents; ++c) {
        r[c] = ofxsFilterRowsColumnEnd<A>(r[c], range ? lo[c] : A(0.), range ? hi[c] : A(0.), range && perPass, clipNegative);
    }

    return (any ? kOfxsFilterRowsAny : 0) | (zero ? kOfxsFilterRowsBlack : 0);
}

// A column (or row) result v of Rows (ofxsFilterRowsColumn, with its flags fl and the range [lo, hi] of what it read)
// added to a pixel with the weight k: to acc, and with clamp, to the range [vmin, vmax] of the pixel's clamp: in the
// passes (Deringing's), the column results that read a tap; otherwise the ranges of the columns that read a pixel.
// Always inlined: GCC 13 called it out of line, once per tap, in Rows' rotated row kernel with Clamp.
template <int nComponents, bool clamp, class A = double>
ALWAYS_INLINE
void
ofxsFilterRowsAdd(double k,
                  unsigned char fl,
                  const A* v,
                  const A* lo,
                  const A* hi,
                  bool passes,
                  A* acc,
                  A* vmin,
                  A* vmax)
{
    for (int c = 0; c < nComponents; ++c) {
        acc[c] += k * v[c];
    }
    if constexpr (clamp) {
        if (passes) {
            if (fl != 0) {
                for (int c = 0; c < nComponents; ++c) {
                    vmin[c] = (std::min)(vmin[c], v[c]);
                    vmax[c] = (std::max)(vmax[c], v[c]);
                }
            }
        } else if (fl & kOfxsFilterRowsAny) {
            for (int c = 0; c < nComponents; ++c) {
                vmin[c] = (std::min)(vmin[c], lo[c]);
                vmax[c] = (std::max)(vmax[c], hi[c]);
            }
        }
    }
}

// The end of a pixel of Rows, from its sum acc and with clamp its range [vmin, vmax]: 0 if no pixel was read (any
// false); else with clamp, clamped to the range: in the passes, as a pass (ofxsFilterClampToPass); otherwise to the
// range, and to 0 too where a tap outside the bounds had a nonzero weight (black). A: the type of the sums (double, or
// OfxsFilterLimit for their limits). Returns whether a sum was NaN before its clamp. Always inlined: out of line, Apple
// clang kept the sums and ranges of a pixel of the row buffer in memory, stored at every tap.
template <int nComponents, bool clamp, class A = double>
ALWAYS_INLINE
bool
ofxsFilterRowsFinish(const A* acc,
                     const A* vmin,
                     const A* vmax,
                     bool any,
                     bool black,
                     bool passes,
                     float* tmpPix)
{
    const bool nan = any && ofxsFilterAnyNaN<nComponents>(acc); // before the clamp, which gives a NaN the lower bound
    for (int c = 0; c < nComponents; ++c) {
        A I = any ? acc[c] : A(0.);
        if (clamp && any) {
            if (passes) {
                I = ofxsFilterClampToPass(I, vmin[c], vmax[c]);
            } else {
                const A lo = black ? (std::min)( vmin[c], A(0.) ) : vmin[c];
                const A hi = black ? (std::max)( vmax[c], A(0.) ) : vmax[c];
                I = (std::max)( lo, (std::min)(I, hi) );
            }
        }
        tmpPix[c] = static_cast<float>( ofxsFilterLimitValue(I) );
    }

    return nan;
}

// The width of the filter across the row of Rows (compat) in perspective, for one output row (ofxsFilterRowsCrossOfRow):
// the reference does not take it at each pixel, it draws a straight line per source column (or row) between the widths
// of the two ends of the output row.
struct OfxsFilterRowsCross
{
    bool on = false;
    double wL = 1.; // the width at the first pixel of the row
    double wR = 1.; // the width at its last pixel
    int first = 0; // the source column that has wL
    int count = 1; // the columns from wL to wR

    // between wL and wR: the columns before the first one and after the last one have the width of that end, so that
    // no width is beyond those of the row's ends (the source RoI is sized for them, ofxsFilterRowsWidthsRegion)
    double width(int column) const
    {
        const double t = (double)(column - first) / count;

        return wL + (wR - wL) * ( (t > 0.) ? (std::min)(t, 1.) : 0. );
    }
};

// What Rows (compat) knows of an output row beyond its pixels (transform3x3InterpolateRow): with perspectiveLine, the
// widths across it in perspective; with repeatEdgeX, whether its taps along the row repeat the edge pixels of the
// source instead of black (Black Outside on a translation, ofxsFilterRowsRepeatsEdge). Rows has none.
struct OfxsFilterRowsCompatRow
{
    OfxsFilterRowsCross cross;
    bool repeatAlong = false;
    // every sample of the source is known to be finite (the caller tested it): no column of weight 0 to read along the
    // row (zeroTaps)
    bool finite = false;
};

// The width across a row of the variant Traits of Rows at the source column c (or row): wc, but in perspective
// (perspectiveLine, perColumn: a row along the source rows with compat->cross on), the width of the row's line there
template <class Traits>
inline double
ofxsFilterRowsColumnWidth([[maybe_unused]] const OfxsFilterRowsCompatRow* compat,
                          [[maybe_unused]] bool perColumn,
                          [[maybe_unused]] int c,
                          double wc)
{
    if constexpr (Traits::perspectiveLine) {
        if (perColumn) {
            return ofxsFilterPrefilterClampWidth(compat->cross.width(c), kOfxsFilterRowsMaxWidth);
        }
    }

    return wc;
}

// With Black Outside, whether the taps of the variant Traits of Rows along the row are black beyond the source: they
// are, but where they repeat its edge (repeatEdgeX, compat->repeatAlong: Rows (compat) on a translation or a skew)
template <class Traits>
inline bool
ofxsFilterRowsBlackAlong(bool blackOutside,
                         [[maybe_unused]] const OfxsFilterRowsCompatRow* compat)
{
    if constexpr (Traits::repeatEdgeX) {
        return blackOutside && !(compat && compat->repeatAlong);
    } else {
        return blackOutside;
    }
}

// The column (or source row) where the row's line is crossed for the tap at c along the row: c, but where the taps
// along the row repeat the edge (blackAlong, from ofxsFilterRowsBlackAlong, differs from blackOutside), the edge
// column of [b1, b2) that they read, as the reference does
template <class Traits>
inline int
ofxsFilterRowsCrossColumn(int c,
                          [[maybe_unused]] bool blackAlong,
                          [[maybe_unused]] bool blackOutside,
                          [[maybe_unused]] int b1,
                          [[maybe_unused]] int b2)
{
    if constexpr (Traits::repeatEdgeX) {
        if (blackAlong != blackOutside) {
            return (std::max)( b1, (std::min)(c, b2 - 1) );
        }
    }

    return c;
}

// The bounds (b) and the RoD (r) of the source along a row of ofxsFilterInterpolate2DRows (a) and across it (c), for a
// row that follows the source rows (rows) or its columns
struct OfxsFilterRowsAxes
{
    int ab1, ab2, ar1, ar2;
    int cb1, cb2, cr1, cr2;
};

inline OfxsFilterRowsAxes
ofxsFilterRowsAxesOf(const OFX::Image* srcImg,
                     bool rows)
{
    const OfxRectI& b = srcImg->getBounds();
    const OfxRectI& r = srcImg->getRegionOfDefinition();

    return rows ? OfxsFilterRowsAxes{ b.x1, b.x2, r.x1, r.x2, b.y1, b.y2, r.y1, r.y2 } :
           OfxsFilterRowsAxes{ b.y1, b.y2, r.y1, r.y2, b.x1, b.x2, r.x1, r.x2 };
}

// Where the row's line, at fc across the row at fa along it, of the given slope, crosses the column (or source row) of
// the tap at i along the row (ofxsFilterRowsCrossColumn): the position across the row of the taps of that column
template <class Traits>
inline double
ofxsFilterRowsLineAt(double fa,
                     double fc,
                     double slope,
                     int i,
                     bool blackAlong,
                     bool blackOutside,
                     const OfxsFilterRowsAxes& ax)
{
    return fc + slope * (ofxsFilterRowsCrossColumn<Traits>(i, blackAlong, blackOutside, ax.ab1, ax.ab2) + 0.5 - fa);
}

// Rows (compat) (zeroTaps): how far from a pixel's source position, in table entries, the reference reads the
// samples of weight 0 (ofxsFilterRowsZeroTapsPixel): RZ = 64 max(R, 2), R the filter's radius (128 for Bilinear and
// Cubic as for the filters of radius 2, 192 for Lanczos6). Where the filter is widened (fewer than 64 entries per
// pixel), the samples whose distance (i + 0.5 - f) n is under RZ: measured with an infinite sample at distances from
// 125 to 129 entries (and 189 to 193 for Lanczos6) in steps of about 0.3, 127.68 is read on both sides, 128 is not.
// Where it is not (64 entries per pixel, up to a downscale by 64 / 63.5), the samples whose entry e (rounded, as their
// weight's) has -RZ < e <= RZ: 4 taps for a radius of 2, from 127 entries before the sample to 128 after it (measured:
// the distances -127.97, -127.94 and -128 are not read, 128 and 128.29 are). See doc/filtering.md, "Rows (compat)".
constexpr int
ofxsFilterRowsZeroReach(FilterEnum filter)
{
    return kOfxsFilterRowsTable * (std::max)(ofxsFilterRadius(filter), 2);
}

// Rows (compat) (zeroTaps): the same reach in source pixels between the sample and a tap's centre, for a filter widened
// by w (clamped): ofxsFilterRowsZeroReach() and the half entry of the rounding of a tap's distance where the filter is
// not widened, over the entries per pixel, as ofxsFilterRowsReach() for the taps of weight not 0. The footprint that
// the render tests (transform3x3RowsFootprint) and the source RoI (Transform3x3Plugin::getPrefilterRoIExpansion) use it.
inline double
ofxsFilterRowsZeroReachPixels(FilterEnum filter,
                              double w)
{
    return (ofxsFilterRowsZeroReach(filter) + 0.5) / ofxsFilterRowsEntries(w);
}

// Rows (compat) (zeroTaps): the reference's weight of Mitchell and Parzen at the entry -128 (two pixels before the
// sample, where the kernel is 0): -3 and 1 times 2^-52, a rounding error, 0 for the other filters. Measured with a
// sample of 1e30, along the row and across it, at the distances 127.5 and 127.68 entries on either side of the
// sample: only before it does a value come, and that value (and an infinite sample gives an infinity of its sign, not
// a NaN); at 128 and beyond nothing is read. Rows (compat)'s tables keep the 0 there, for the row buffer (whose
// phases don't know the distance within the entry): ofxsFilterRowsZeroTapsPixel adds these weights' part, where the
// source may hold a sample that is not finite or of 2^24 or more (transform3x3SourceTame). Elsewhere they would change
// a pixel by at most 3 2^-52 of a sample along the row and as much across it, under 2^-25.
template <FilterEnum filter, class Traits>
constexpr double
ofxsFilterRowsResidue()
{
    if constexpr (Traits::mitchell033 && (filter == eFilterMitchell) ) {
        return -3. * std::numeric_limits<double>::epsilon();
    } else if constexpr (Traits::mitchell033 && (filter == eFilterParzen) ) {
        return std::numeric_limits<double>::epsilon();
    } else {
        return 0.;
    }
}

// Rows (compat) (zeroTaps): visit(i, k, e) for each pixel i at the source coordinate f, n entries per pixel (the width
// w), within ofxsFilterRowsZeroReach() of f: k its weight in the table (0 beyond the filter's radius, or on a zero of
// its kernel: Bilinear's and Cubic's at 1, Keys', Simon's and Rifman's at 1, the sinc-based filters' at the integers),
// e its entry. The weights are those of ofxsFilterRowsTaps (near a tie, each tap's distance rounded to single
// precision), before their normalisation.
template <FilterEnum filter, class Traits, class Visit>
inline void
ofxsFilterRowsZeroWindowOf(double f,
                           int n,
                           double w,
                           const Visit& visit)
{
    constexpr int RZ = ofxsFilterRowsZeroReach(filter);
    constexpr int RN = kOfxsFilterRowsTableRadius * kOfxsFilterRowsTable;
    const double Q = ofxsFilterRowsEntryOffsetOf<Traits>(f, n, w);
    if ( !(std::abs(Q) < 1e9) ) {
        return;
    }
    const double* const table = ofxsFilterRowsTable<filter, Traits::mitchell033>();
    const bool tie = ofxsFilterRowsNearTie<Traits, filter>(f, n, w);
    const bool whole = ofxsFilterRowsNextEntry<Traits>(w);
    const int i1 = ofxsFloorToPixel(f - 0.5 - (double)RZ / n);
    const int i2 = ofxsFloorToPixel(f - 0.5 + (double)RZ / n) + 1;
    for (int i = i1; i <= i2; ++i) {
        double e = (double)i * n + Q;
        if (tie) {
            const double d = (double)(float)( (i + 0.5 - f) * n );
            e = whole ? std::floor(d) + 1. : std::ceil(d - 0.5);
        }
        const bool in = (n == kOfxsFilterRowsTable) ? ( (-RZ < e) && (e <= RZ) ) : ( std::abs( (i + 0.5 - f) * n ) < RZ );
        if (in) {
            visit( i, (std::abs(e) <= RN) ? table[(int)e] : 0., e );
        }
    }
}

// Rows (compat) (zeroTaps): what ofxsFilterRowsZeroTapsPixel takes of ofxsFilterInterpolate2DRows at one pixel: fa
// and fc the source position along the row and across it, along the derivative of fa along the output row (one step
// along the row in source pixels: dfx/dx where the row follows the source rows, dfy/dx where it follows its columns),
// slope that of the row's line, wa and wc the widths (clamped), rows whether the row follows the source rows, and the
// flags and source axes of ofxsFilterInterpolate2DRows
struct OfxsFilterRowsZeroArgs
{
    double along, fa, fc, slope, wa, wc;
    bool rows, perColumn, blackAlong, blackOutside, perPass, clipNegative;
    OfxsFilterRowsAxes axes;
};

// Rows (compat) (zeroTaps), ofxsFilterInterpolate2DRows at one pixel, after its sums (tmpPix): in each channel where
// the reference reads a sample that is not finite with a weight of 0 (0 x inf, 0 x NaN), tmpPix is NaN. The reference
// reads, within ofxsFilterRowsZeroReach() (ofxsFilterRowsZeroWindowOf):
// - along the row, the columns of weight 0, each filtered across the row as the pixel's other columns are (its first
//   pass, with perPass and clipNegative), unless one step along the output row is exactly one source pixel forward
//   (z.along == 1: measured where the row follows the source rows, on translations and skews; a flip, along == -1,
//   reads them; where the row follows the source columns, as on a quarter turn, the code applies the same rule to
//   dfy/dx, which was not measured on its own);
// - across the row, in each column that it reads, the samples of weight 0, where the row's line has a slope (slope,
//   even a rounding error's: a rotation by 90 or 180 degrees).
// Without Clamp, the samples at the entry -128 also get the reference's weights there (ofxsFilterRowsResidue), along
// the row and across it, which tmpPix gets their part of.
// Measured with an infinite sample (doc/filtering.md, "Rows (compat)"). Out of line: it only runs where the source may
// hold a sample that is not finite (or a large one, for the residues: transform3x3SourceTame).
template <class PIX, int nComponents, FilterEnum filter, bool clamp, class Traits>
NEVER_INLINE void
ofxsFilterRowsZeroTapsPixel(const OfxsFilterRowsZeroArgs& z,
                            const OfxsFilterRowsCompatRow* compat,
                            const OFX::Image* srcImg,
                            float* tmpPix)
{
    constexpr double r = clamp ? 0. : ofxsFilterRowsResidue<filter, Traits>();
    constexpr double eResidue = -2. * kOfxsFilterRowsTable;
    const bool alongZeros = (z.along != 1.);
    const bool acrossZeros = (z.slope != 0.);
    const int na = ofxsFilterRowsEntries(z.wa);
    // the residues apply only where a filter is widened (fewer than 64 entries per pixel), along the row or across it.
    // perColumn (a perspective, compat->cross on): the width across varies by column, so a column may be widened where
    // wc is not. It is the faithful condition, kept as such, though no test reaches it: it decides only where
    // H(2,0) != 0, at isolated pixels where along == 1 and the slope is exactly 0, with a sample that is not tame (2^24
    // or more, an infinity or a NaN) at an entry of exactly -128 across, and probes of these never gave a difference;
    // where the row's widths depend only on y it duplicates the test on wc. Keeping it errs on the safe side: such a
    // pixel takes the per-pixel path
    const bool residues = (r != 0.) &&
                          ( (na != kOfxsFilterRowsTable) || z.perColumn || (ofxsFilterRowsEntries(z.wc) != kOfxsFilterRowsTable) );
    if (!alongZeros && !acrossZeros && !residues) {
        return;
    }
    const double fa = z.fa, fc = z.fc, wa = z.wa;
    const bool rows = z.rows, blackOutside = z.blackOutside;
    const OfxsFilterRowsAxes& ax = z.axes;
    const char* const data = (const char*)srcImg->getPixelData();
    const std::ptrdiff_t rowBytes = srcImg->getRowBytes();
    constexpr std::ptrdiff_t pixelBytes = nComponents * sizeof(PIX);
    const std::ptrdiff_t step = rows ? rowBytes : pixelBytes; // across the row
    double sa = 0.; // the sum of the weights along the row, which normalises them
    ofxsFilterRowsZeroWindowOf<filter, Traits>(fa, na, wa, [&](int, double k, double) {
        sa += k;
    });
    if (sa == 0.) {
        return;
    }
    double add[nComponents] = {}; // the residues' part
    bool nan[nComponents] = {};
    OfxsFilterRowsTaps<filter> tc;
    ofxsFilterRowsZeroWindowOf<filter, Traits>(fa, na, wa, [&](int i, double k, double e) {
        const bool residue = (r != 0.) && (e == eResidue) && (na != kOfxsFilterRowsTable);
        const bool zero = (k == 0.) && !residue;
        if ( zero ? !alongZeros : ( (k != 0.) && !acrossZeros && (r == 0.) ) ) {
            return; // not read, or summed already
        }
        const int ia = ofxsFilterPrefilterTapIndex(i, z.blackAlong, ax.ab1, ax.ab2, ax.ar1, ax.ar2);
        if (ia < 0) {
            return; // a black column: zero samples
        }
        const double f = ofxsFilterRowsLineAt<Traits>(fa, fc, z.slope, i, z.blackAlong, blackOutside, ax);
        const double wci = ofxsFilterRowsColumnWidth<Traits>(compat, z.perColumn, i, z.wc);
        const int nc = ofxsFilterRowsEntries(wci);
        const char* const base = rows ? data + (std::ptrdiff_t)ia * pixelBytes : data + ia * rowBytes;
        // the column: its sum where its weight along the row isn't, and what the sums leave out of it: the residue
        // across the row, and the samples of weight 0 across the row (NaN where one is not finite)
        double col[nComponents] = {};
        bool colNaN[nComponents] = {};
        if ( (k == 0.) && ofxsFilterRowsTaps<filter, Traits>(f, wci, blackOutside, ax.cb1, ax.cb2, ax.cr1, ax.cr2, &tc) ) {
            double lo[nComponents], hi[nComponents];
            ofxsFilterRowsColumn<PIX, nComponents, clamp>(base, step, tc.k, tc.index, tc.n, tc.black, z.perPass, z.clipNegative, col,
                                                          clamp ? lo : nullptr, clamp ? hi : nullptr);
        }
        if ( acrossZeros || (r != 0.) ) {
            double sc = 0.;
            ofxsFilterRowsZeroWindowOf<filter, Traits>(f, nc, wci, [&](int, double kc, double) {
                sc += kc;
            });
            ofxsFilterRowsZeroWindowOf<filter, Traits>(f, nc, wci, [&](int j, double kc, double ec) {
                const bool residueAcross = (r != 0.) && (ec == eResidue) && (nc != kOfxsFilterRowsTable) && (sc != 0.);
                if ( (kc != 0.) || !(residueAcross || acrossZeros) ) {
                    return;
                }
                const int jc = ofxsFilterPrefilterTapIndex(j, blackOutside, ax.cb1, ax.cb2, ax.cr1, ax.cr2);
                if (jc < 0) {
                    return;
                }
                const PIX* const p = (const PIX*)(base + jc * step);
                for (int c = 0; c < nComponents; ++c) {
                    if (residueAcross) {
                        col[c] += r / sc * p[c];
                    } else if ( !std::isfinite( (double)p[c] ) ) {
                        colNaN[c] = true;
                    }
                }
            });
        }
        // the pixel: the column's part at its weight along the row (the residue's, or the column's own whose part the
        // sums hold already), NaN at a weight of 0
        const double ka = (residue ? r : k) / sa;
        for (int c = 0; c < nComponents; ++c) {
            if ( colNaN[c] || ( zero && !std::isfinite(col[c]) ) ) {
                nan[c] = true;
            } else if (!zero) {
                add[c] += ka * col[c];
            }
        }
    });
    for (int c = 0; c < nComponents; ++c) {
        if (nan[c]) {
            tmpPix[c] = std::numeric_limits<float>::quiet_NaN();
        } else if (add[c] != 0.) {
            tmpPix[c] = (float)( (double)tmpPix[c] + add[c] );
        }
    }
}

// Rows (compat)'s Impulse (OfxsFilterRowsCompatTraits::impulseEdges) in ofxsFilterInterpolate2DRows: the source pixel
// (along the row and across it) that the reference reads at fa along the row and fc across it, on the row's line of the
// given slope, [b1, b2) being the source bounds along the row and [c1, c2) its RoD across it, where Rows reads the
// nearest pixel along the row, then the nearest one on the line. Measured on black-box renders of a source whose
// pixels hold their index, with and without Black Outside: translations, skews, flips, scales and a quarter turn, at
// ties and off them:
// - on a translation (the derivatives those of the identity, within 1e-9), a tie (a position on a pixel edge) goes to
//   the lower pixel, on both axes (by half pixels: 0.5, -0.5, 1.5 and 2.5, along x and y), not to the upper one as
//   elsewhere (scales by 2 and 1/2, skews, flips, a rotation by 180 degrees, a scale by 1.001);
// - with Black Outside, where the taps along the row repeat the edge (repeatAlong: a skew along x), the edge pixel along
//   the row up to half a pixel beyond the source, its line crossed there (black further out);
// - without it, where the line leaves the source grown by one pixel across the row (a skew along y), the pixel of the
//   last column (or row) inside it: the edge pixels that the line meets there, not those of the column beyond.
struct OfxsFilterRowsPixelIndex
{
    int a; // along the row
    int c; // across it
};

inline OfxsFilterRowsPixelIndex
ofxsFilterRowsImpulseCompat(double fa,
                            double fc,
                            double slope,
                            bool translation,
                            bool blackOutside,
                            bool repeatAlong,
                            int b1,
                            int b2,
                            int c1,
                            int c2)
{
    const auto nearest = [translation](double v) {
        const double r = std::round(v);
        // a tie: the lower pixel on a translation
        return (translation && std::abs(v - r) < 1e-9) ? ofxsFloorToPixel(r) - 1 : ofxsNearestPixel(v);
    };
    int a = nearest(fa);
    if ( blackOutside && repeatAlong && (b1 < b2) && (fa >= b1 - 0.5) && (fa < b2 + 0.5) ) {
        // up to half a pixel beyond the source, its edge pixel (at -0.25 and 32.25, not at -0.75 and 32.75)
        a = (std::max)( b1, (std::min)(a, b2 - 1) );
    } else if ( !blackOutside && (slope != 0.) && (c1 < c2) ) {
        // the positions along the row where the line is in [c1 - 1, c2 + 1]
        double lo = fa + (c1 - 1 - fc) / slope;
        double hi = fa + (c2 + 1 - fc) / slope;
        if (hi < lo) {
            std::swap(lo, hi);
        }
        if ( (fa > hi) && std::isfinite(hi) ) {
            a = ofxsFloorToPixel( std::ceil(hi) ) - 1;
        } else if ( (fa < lo) && std::isfinite(lo) ) {
            a = ofxsFloorToPixel( std::floor(lo) );
        }
    }

    return { a, nearest( fc + slope * (a + 0.5 - fa) ) };
}

// Interpolation along the rows of the output, as the reference's Transform and Card3D do it (measured with
// the image of one white pixel through 70 affine transforms: the weights below are its, to 5 decimals; in
// perspective Rows sizes the filter of the other axis from its own Jacobian, and Rows (compat) reproduces the
// reference's sizing where it is known: OfxsFilterRowsCompatTraits, doc/filtering.md, "Rows (compat)").
// A row of the output is a line across the source image: its direction is (Jxx, Jyx). If |Jxx| >= |Jyx| the
// line follows the rows of the source: the filter along x is centred on fx and widened by |Jxx| (the step
// along the row), and in each column i that it takes in, the filter along y is centred on the line, at
// fy + (Jyx / Jxx) (i + 0.5 - fx), and widened by |Jyy|. Otherwise the same with x and y exchanged: along y
// centred on fy and widened by |Jyx|, along x centred on the line and widened by |Jxy|. Widths under 1 are 1, those
// over 64 are 64 (ofxsFilterPrefilterClampWidth), and the widened filters are normalised (ofxsFilterRowsTaps).
// This is not ofxsFilterInterpolate2D() where the image is not scaled down: a rotation gives the neighbours
// of a pixel in its row a part of it, and nothing to those above and below.
// Impulse and Box are not kernel filters: Impulse is the nearest pixel along the row, then the nearest one on the
// line, and Box is supersampled where it scales down (ofxsFilterInterpolate2DSuper), as with Exact and Feline.
// With clamp, the result is clamped to the range of the source pixels under the kernel. With clampMode
// eFilterClampNegative (the new versions, FilterClampEnum) and clamp or clipNegative, in the reference host's two
// passes: in each column (or row) under the row of the output, the filter across the row, then along the row (with
// neither, the render is the one without clamp). With clamp (Deringing), each pass
// is clamped to the range of the values it read with a nonzero weight: each column's sum to its source pixels, then
// the sum along the row to those column results. With clipNegative (Clamp), each column's result is then set to 0
// where negative (the source is not clipped; the caller clips the output, as every output of that mode).
// Rows is used through Transform3x3Plugin (transform3x3InterpolateRow), which also keeps the derivatives outside the
// source and, with Black Outside, renders the antialiased edge of Supersampling, Exact and Feline (ofxsFilterEdgeCovers,
// with Rows' reach, ofxsFilterEdgeReach): the edge fades out as far as Rows' filters reach the source, the widened ones
// where the image is scaled down, and at scale 1 its filter along the rotated row too. Its RoD and RoI follow
// (doc/filtering.md).
// A note on the reference host: with Black Outside, its Transform cuts the edge instead. An output pixel is black from
// 0.5 + s output pixels beyond the image of the edge of the source, s the scale (measured at s = 0.3, 0.5 and 0.8, with
// the edge moved by 1/20 pixel; where that bound is exactly on a pixel edge, its rounding went one way in x and the
// other in y): the output pixels that overlap the image of the source grown by one source pixel on each side are
// rendered, the others are black, also near the corners of a rotated picture that the bounding box of that image holds
// (measured with a card rotated by 15, 30 and 45 degrees and scaled by 0.5, 0.25 and 0.1, but for two pixels at 30
// degrees and 0.1 that overlap it by 4 % and that it leaves black). Its filters then stop short of their reach, and the
// edge of a picture scaled down ends on a step. That cut is not reproduced: Rows renders the whole fade, as the source
// padded with black gives it, and differs from the reference on the pixels that the cut leaves black, at every scale.
// Traits: the variant of Rows (OfxsFilterRowsTraits); with Rows (compat) (OfxsFilterRowsCompatTraits), compat gives what
// it knows of the row (OfxsFilterRowsCompatRow), or nullptr.
// note that the center of pixel (0,0) has pixel coordinates (0.5,0.5)
template <class PIX, int nComponents, FilterEnum filter, bool clamp, class Traits = OfxsFilterRowsTraits>
void
ofxsFilterInterpolate2DRows(double fx,
                            double fy,            //!< coordinates of the pixel to be interpolated in srcImg in pixel coordinates
                            double Jxx, //!< derivative of fx over x
                            double Jxy, //!< derivative of fx over y
                            double Jyx, //!< derivative of fy over x
                            double Jyy, //!< derivative of fy over y
                            const OFX::Image *srcImg, //!< image to be transformed
                            bool blackOutside,
                            float *tmpPix, //!< destination pixel in float format
                            FilterClampEnum clampMode = FilterClampEnum::eFilterClampSourceRange, //!< clamp's passes
                            bool clipNegative = false, //!< eFilterClampNegative's Clamp: clip the first pass
                            const OfxsFilterRowsCompatRow* compat = nullptr) //!< Rows (compat): the row, or nullptr
{
    assert( !clipNegative || (clampMode == FilterClampEnum::eFilterClampNegative) );
    if constexpr (filter == eFilterBox) {
        // supersampled where it scales down, as with Exact and Feline (the reference has no Box filter)
        ofxsFilterInterpolate2DSuper<PIX, nComponents, filter, clamp>(fx, fy, Jxx, Jxy, Jyx, Jyy, srcImg, blackOutside, tmpPix);

        return;
    }
    // a: the axis of the source that the row follows; c: the other one
    const bool rows = !(std::abs(Jxx) < std::abs(Jyx));
    const double along = rows ? Jxx : Jyx;
    double slope = (along != 0.) ? (rows ? Jyx : Jxx) / along : 0.;
    if ( !std::isfinite(slope) ) {
        slope = 0.;
    }
    if constexpr (filter == eFilterImpulse) {
        // the nearest pixel along the row, then, in its column (or row), the nearest pixel on the line, as the
        // reference does (measured: a rotation by 30 degrees, every pixel)
        const double fa = rows ? fx : fy;
        int ia = ofxsNearestPixel(fa);
        int ic = ofxsNearestPixel( (rows ? fy : fx) + slope * (ia + 0.5 - fa) );
        if constexpr (Traits::impulseEdges) {
            if (srcImg) {
                const OfxsFilterRowsAxes ax = ofxsFilterRowsAxesOf(srcImg, rows);
                const bool translation = (std::abs(Jxx - 1.) <= 1e-9) && (std::abs(Jyy - 1.) <= 1e-9) && (std::abs(Jxy) <= 1e-9) &&
                                         (std::abs(Jyx) <= 1e-9);
                const OfxsFilterRowsPixelIndex p =
                    ofxsFilterRowsImpulseCompat(fa, rows ? fy : fx, slope, translation, blackOutside, compat && compat->repeatAlong,
                                                ax.ab1, ax.ab2, ax.cr1, ax.cr2);
                ia = p.a;
                ic = p.c;
            }
        }
        ofxsFilterInterpolate2D<PIX, nComponents, filter, clamp>( (rows ? ia : ic) + 0.5, (rows ? ic : ia) + 0.5, srcImg, blackOutside, tmpPix );

        return;
    }
    if ( !srcImg || !srcImg->getPixelData() ) {
        ofxsFilterInterpolate2D<PIX, nComponents, filter, clamp>(fx, fy, srcImg, blackOutside, tmpPix);

        return;
    }
    const double wa = ofxsFilterPrefilterClampWidth(std::abs(along), kOfxsFilterRowsMaxWidth);
    const double wc = ofxsFilterPrefilterClampWidth(std::abs(rows ? Jyy : Jxy), kOfxsFilterRowsMaxWidth);
    const double fa = rows ? fx : fy;
    const double fc = rows ? fy : fx;
    const OfxsFilterRowsAxes ax = ofxsFilterRowsAxesOf(srcImg, rows);
    OfxsFilterRowsTaps<filter> ta;
    OfxsFilterRowsTaps<filter> tc;
    // Rows (compat): the taps along the row repeat the source's edge (repeatEdgeX), and in perspective each column has
    // the width of the row's line (perspectiveLine)
    const bool blackAlong = ofxsFilterRowsBlackAlong<Traits>(blackOutside, compat);
    const bool perColumn = Traits::perspectiveLine && compat && compat->cross.on && rows;
    if ( !ofxsFilterRowsTaps<filter, Traits>(fa, wa, blackAlong, ax.ab1, ax.ab2, ax.ar1, ax.ar2, &ta) ) {
        // no tap (e.g. near the int range limits)
        ofxsFilterInterpolate2D<PIX, nComponents, filter, clamp>(fx, fy, srcImg, blackOutside, tmpPix);

        return;
    }
    const char* data = (const char*)srcImg->getPixelData();
    const std::ptrdiff_t rowBytes = srcImg->getRowBytes();
    constexpr std::ptrdiff_t pixelBytes = nComponents * sizeof(PIX);
    // The taps across the column (or row) ta.first + i along the row, or nullptr where there are none (a zero weight
    // along the row, or no tap across it). They depend only on where the line crosses the column (and, Rows (compat) in
    // perspective, on its width): without a slope (a scale), every column has the same taps, computed once. The same
    // values in the same order, so the same result within a few units in the last place.
    double fPrev = 0.;
    [[maybe_unused]] double wPrev = 0.; // (Rows (compat) in perspective: the width of that column)
    int have = 0; // 0: none yet; 1: tc holds the taps at fPrev (and wPrev); -1: there are none at fPrev
    const auto columnTaps = [&](int i) -> const OfxsFilterRowsTaps<filter>* {
        if (ta.k[i] == 0.) {
            return nullptr;
        }
        const double f = ofxsFilterRowsLineAt<Traits>(fa, fc, slope, ta.first + i, blackAlong, blackOutside, ax);
        const double wci = ofxsFilterRowsColumnWidth<Traits>(compat, perColumn, ta.first + i, wc);
        if ( (have == 0) || (f != fPrev) || (Traits::perspectiveLine && (wci != wPrev)) ) {
            fPrev = f;
            wPrev = wci;
            have = ofxsFilterRowsTaps<filter, Traits>(f, wci, blackOutside, ax.cb1, ax.cb2, ax.cr1, ax.cr2, &tc) ? 1 : -1;
        }

        return (have > 0) ? &tc : nullptr;
    };
    // Deringing: the range clamp of each pass
    const bool perPass = clamp && (clampMode == FilterClampEnum::eFilterClampNegative);
    // the sums on type A (double, or OfxsFilterLimit for their limits), into tmpPix: whether one was NaN
    const auto sums = [&](auto zero) -> bool {
        typedef decltype(zero) A;
        if (perPass || clipNegative) {
            // the reference host's passes: in each column (or row) i along the row of the output, the filter across it as
            // a pass of its own (ofxsFilterRowsColumn), then along the row over those column results (ofxsFilterRowsAdd),
            // clamped to their range (Deringing)
            A acc[nComponents];
            A vmin[nComponents];
            A vmax[nComponents];
            ofxsFilterFill<nComponents, A>( acc, A(0.) );
            ofxsFilterFill<nComponents, A>( vmin, A(HUGE_VAL) );
            ofxsFilterFill<nComponents, A>( vmax, A(-HUGE_VAL) );
            bool any = false;
            for (int i = 0; i < ta.n; ++i) {
                const OfxsFilterRowsTaps<filter>* const t = columnTaps(i);
                if (!t) {
                    continue;
                }
                const int ia = ta.index[i];
                const char* const base = (ia < 0) ? nullptr : rows ? data + (std::ptrdiff_t)ia * pixelBytes : data + ia * rowBytes;
                A r[nComponents];
                A lo[nComponents];
                A hi[nComponents];
                const unsigned char fl = ofxsFilterRowsColumn<PIX, nComponents, clamp, A>(base, rows ? rowBytes : pixelBytes, t->k, t->index, t->n,
                                                                                      t->black, perPass, clipNegative, r, lo, hi);
                any = any || (fl & kOfxsFilterRowsAny);
                for (int c = 0; c < nComponents; ++c) {
                    r[c] = ofxsFilterPassLimit(r[c]); // on limits, the column's limit, as the row buffer stores it
                }
                ofxsFilterRowsAdd<nComponents, clamp, A>(ta.k[i], fl, r, lo, hi, true, acc, vmin, vmax);
            }
            return ofxsFilterRowsFinish<nComponents, clamp, A>(acc, vmin, vmax, any, false, true, tmpPix);
        }
        A acc[nComponents];
        A vmin[nComponents];
        A vmax[nComponents];
        ofxsFilterFill<nComponents, A>( acc, A(0.) );
        ofxsFilterFill<nComponents, A>( vmin, A(HUGE_VAL) );
        ofxsFilterFill<nComponents, A>( vmax, A(-HUGE_VAL) );
        bool any = false;
        bool black = false;
        for (int i = 0; i < ta.n; ++i) {
            const OfxsFilterRowsTaps<filter>* const t = columnTaps(i);
            if (!t) {
                continue;
            }
            const double ka = ta.k[i];
            const int ia = ta.index[i];
            if (ia < 0) {
                // a black column (or row): a zero sample wherever the weight is not 0
                for (int j = 0; j < t->n; ++j) {
                    if (ka * t->k[j] != 0.) {
                        black = true;
                        break;
                    }
                }
                continue;
            }
            // the tap j of the column (or row) is at base + t->index[j] * step
            const char* const base = rows ? data + (std::ptrdiff_t)ia * pixelBytes : data + ia * rowBytes;
            const std::ptrdiff_t step = rows ? rowBytes : pixelBytes;
            const double* const kc = t->k;
            const int* const ic = t->index;
            const int nc = t->n;
            bool read;
            if constexpr ( std::is_same<A, double>::value ) {
                read = t->black ?
                       ofxsFilterRowsColumnSum<PIX, nComponents, clamp, true, false, A>(base, step, ka, kc, ic, nc, acc, vmin, vmax, &black) :
                       ofxsFilterRowsColumnSum<PIX, nComponents, clamp, false, false, A>(base, step, ka, kc, ic, nc, acc, vmin, vmax, &black);
            } else {
                // on limits, the column's sum its limit before the row's, as the row buffer stores it
                // (OfxsFilterRowsRow, ofxsFilterPassLimit)
                A col[nComponents];
                for (int c = 0; c < nComponents; ++c) {
                    col[c] = 0.;
                }
                read = t->black ?
                       ofxsFilterRowsColumnSum<PIX, nComponents, clamp, true, false, A>(base, step, 1., kc, ic, nc, col, vmin, vmax, &black) :
                       ofxsFilterRowsColumnSum<PIX, nComponents, clamp, false, false, A>(base, step, 1., kc, ic, nc, col, vmin, vmax, &black);
                for (int c = 0; c < nComponents; ++c) {
                    acc[c] += ka * ofxsFilterPassLimit(col[c]);
                }
            }
            any = any || read;
        }
        return ofxsFilterRowsFinish<nComponents, clamp, A>(acc, vmin, vmax, any, black, false, tmpPix);
    };
    [[maybe_unused]] const bool nan = sums(0.);
    if constexpr (!Traits::plainSums) {
        if ( UNLIKELY(nan) ) {
            ofxsFilterLimitCall(sums);
        }
    }
    if constexpr (Traits::zeroTaps) {
        if ( !(compat && compat->finite) ) {
            const OfxsFilterRowsZeroArgs z = { along, fa, fc, slope, wa, wc, rows, perColumn, blackAlong, blackOutside, perPass,
                                               clipNegative, ax };
            ofxsFilterRowsZeroTapsPixel<PIX, nComponents, filter, clamp, Traits>(z, compat, srcImg, tmpPix);
        }
    }
} // ofxsFilterInterpolate2DRows

// The derivatives J = (dfx/dX, dfx/dY, dfy/dX, dfy/dY) of the source position (fx, fy) = (t.x / t.z, t.y / t.z) of the
// output point (X, Y), whose homogeneous image under the inverse transform H (in pixel coordinates, from the output to
// the source) is t = H (X, Y, 1). The one formula of ofxsFilterTransformPixel, OfxsFilterRowsRow and
// ofxsFilterRowsCrossOfRow. Where t.z * t.z is 0 (it underflows for 0 < |t.z| < ~1.6e-162), J is infinite or NaN: the
// callers check it.
inline void
ofxsFilterHomographyJacobian(const OFX::Matrix3x3& H,
                             const OFX::Point3D& t,
                             double J[4])
{
    const double zz = t.z * t.z;
    J[0] = (H(0,0) * t.z - t.x * H(2,0)) / zz;
    J[1] = (H(0,1) * t.z - t.x * H(2,1)) / zz;
    J[2] = (H(1,0) * t.z - t.y * H(2,0)) / zz;
    J[3] = (H(1,1) * t.z - t.y * H(2,1)) / zz;
}

// Bounds that hold every pixel: ofxsFilterTransformPixel keeps the derivatives everywhere with them
inline constexpr OfxRectI kOfxsFilterAnywhere = { INT_MIN, INT_MIN, INT_MAX, INT_MAX };

// (defined below, with ofxsFilterTransformCentre)
inline bool ofxsFilterTransformPixel(const OFX::Matrix3x3& H, int x, int y, const OfxRectI& bounds, bool blackOutside, double* fx, double* fy,
                                     double J[4]);

// Rows' row buffer for one render thread (OfxsFilterRowsRow): its arrays, kept by the caller from row to row (as
// OfxsFilterFelineGaussCache), so that a row allocates nothing. Empty at first.
struct OfxsFilterRowsScratch
{
    // The column results of an axis of the source (OfxsFilterRowsRow::Run)
    struct Axis
    {
        std::vector<double> v, lo, hi; // nComponents per column: its result, and with clamp the range of what it read
        std::vector<unsigned char> flags; // its flags (ofxsFilterRowsColumn)
        std::vector<int> index; // the pixel of each column (OfxsFilterRowsRow::computeRange)
    };
    // Rows' taps at n entries per pixel whose weight is not 0, in one phase (OfxsFilterRowsRow::tableTaps): the tap i
    // at the pixel m + offset[i], with the normalised weight k[i]
    struct Phase
    {
        std::vector<int> offset;
        std::vector<double> k;
    };

    Axis axes[2]; // 0: the columns of results along the source rows; 1: along the source columns
    std::optional<FilterEnum> filter; // the filter of phases
    bool mitchell033 = false; // and its table (OfxsFilterRowsTraits::mitchell033)
    std::vector<Phase> phases[kOfxsFilterRowsTable + 1]; // by entries per pixel n: its n phases (empty: not built yet)
};

// Rows (ofxsFilterInterpolate2DRows) for the pixels of one output row, with the filter across the row computed once
// per source column (or row) and kept for the next pixels.
// In a column, Rows filters across the row where the row's line crosses it, with taps that depend only on the entries
// per pixel n of the width across the row (ofxsFilterRowsEntries). So that result depends only on the column, the row
// and n: the results are kept in a run of consecutive columns at one n (a pixel at another n starts a new run; along a
// row, n rarely changes), and each pixel filters along the row over them.
// The results don't depend on which pixels of the row are rendered: a tile gives the pixels of the whole row. They
// differ from the per-pixel render by float rounding (a column's sum is weighted, where the per-pixel render weighs
// each pixel), and in perspective by the rounding of where the row's line crosses a column (drawn once per row, there
// from each pixel). A pixel whose step along the row is wider than the widest filter (near a horizon), or whose row
// has no line, is rendered per pixel. Not for Impulse and Box. Traits: the variant of Rows (ofxsFilterInterpolate2DRows);
// with Rows (compat), in perspective each column gets the width of the row's line (OfxsFilterRowsCompatRow), so a run
// then holds the columns of the row, whatever the width at its pixels.
template <class PIX, int nComponents, FilterEnum filter, class Traits = OfxsFilterRowsTraits>
class OfxsFilterRowsRow
{
public:
    OfxsFilterRowsRow(const OFX::Matrix3x3& H,
                      int y,
                      const OFX::Image* srcImg,
                      bool blackOutside,
                      bool clamp,
                      FilterClampEnum clampMode,
                      bool clipNegative,
                      OfxsFilterRowsScratch* scratch, // the arrays, kept by the caller from row to row
                      const OfxsFilterRowsCompatRow* compat = nullptr) // Rows (compat): the row, or nullptr
        : _srcImg(srcImg)
        , _blackOutside(blackOutside)
        , _clamp(clamp)
        , _perPass( clamp && (clampMode == FilterClampEnum::eFilterClampNegative) )
        , _clipNegative(clipNegative)
        , _clampMode(clampMode)
        , _bounds( srcImg->getBounds() )
        , _rod( srcImg->getRegionOfDefinition() )
        , _data( (const char*)srcImg->getPixelData() )
        , _rowBytes( srcImg->getRowBytes() )
        , _scratch(scratch)
        , _compat(compat)
    {
        static_assert(ofxsFilterRadius(filter) > 0, "Rows' row buffer is for kernel filters");
        assert( !clipNegative || (clampMode == FilterClampEnum::eFilterClampNegative) );
        if ( (scratch->filter != filter) || (scratch->mitchell033 != Traits::mitchell033) ) {
            for (std::vector<OfxsFilterRowsScratch::Phase>& phases : scratch->phases) {
                phases.clear();
            }
            scratch->filter = filter;
            scratch->mitchell033 = Traits::mitchell033;
        }
        _blackAlong = ofxsFilterRowsBlackAlong<Traits>(blackOutside, compat);
        _perColumn = Traits::perspectiveLine && compat && compat->cross.on;
        for (int a = 0; a < 2; ++a) {
            // (a caller may keep one scratch across renders with another number of components, or without clamp)
            Store& st = scratch->axes[a];
            st.v.resize(st.flags.size() * nComponents);
            if (clamp) {
                st.lo.resize( st.v.size() );
                st.hi.resize( st.v.size() );
            }
            _runs[a].store = &st;
        }
        // the row's line, through the centre of its pixel x = 0, as ofxsFilterTransformPixel computes it
        const OFX::Point3D t = H * OFX::Point3D(0.5, y + 0.5, 1.);
        if (t.z * t.z != 0.) {
            const double fx = t.x / t.z, fy = t.y / t.z;
            double J[4];
            ofxsFilterHomographyJacobian(H, t, J);
            const double Jxx = J[0], Jyx = J[2];
            for (int a = 0; a < 2; ++a) {
                Line& ln = _lines[a];
                const double along = a ? Jyx : Jxx;
                ln.fa = a ? fy : fx;
                ln.fc = a ? fx : fy;
                ln.slope = (a ? Jxx : Jyx) / along;
                ln.ok = (along != 0.) && std::isfinite(ln.fa) && std::isfinite(ln.fc) && std::isfinite(ln.slope);
            }
        }
    }

    OfxsFilterRowsRow(const OfxsFilterRowsRow&) = delete;
    OfxsFilterRowsRow& operator=(const OfxsFilterRowsRow&) = delete;

    // ofxsFilterInterpolate2DRows<PIX, nComponents, filter, clamp> at an output pixel of the row, whose source position
    // (fx, fy) and derivatives J are ofxsFilterTransformPixel's
    void interpolate(double fx,
                     double fy,
                     const double J[4],
                     float* tmpPix)
    {
        if (_clamp) {
            pixel<true>(fx, fy, J, tmpPix);
        } else {
            pixel<false>(fx, fy, J, tmpPix);
        }
    }

    // The taps of the tables (tableTaps): the tap i at the pixel first + offset[i], with the weight k[i]
    struct Taps
    {
        int first = 0;
        int n = 0;
        const int* offset = nullptr;
        const double* k = nullptr;
    };

    // The taps along the row of the output pixels from x1 of an inverse transform that is affine and axis-aligned
    // (ofxsFilterIsAffine, ofxsFilterIsAxisAligned), where the source position fx of a pixel, and so its taps along the
    // row, are the same on every row, bit for bit: computed once for a window's rows (alongOf), from the tables of the
    // scratch, and read by the rows of that scratch (interpolateAligned). ok[i] 0: the pixel x1 + i has no tap from the
    // tables, and is rendered per pixel, as interpolate() renders it.
    struct Along
    {
        int x1 = 0;
        std::vector<double> fx;
        std::vector<Taps> taps;
        std::vector<unsigned char> ok;
    };

    // The taps along the row of its pixels [x1, x2) (Along), for an affine axis-aligned H; false where interpolate()
    // renders every pixel of the row per pixel (no line, or a step along the row wider than the widest filter)
    bool alongOf(const OFX::Matrix3x3& H,
                 int x1,
                 int x2,
                 int y,
                 Along* along)
    {
        double fx, fy, J[4];
        if ( !_lines[0].ok || !ofxsFilterTransformPixel(H, x1, y, kOfxsFilterAnywhere, false, &fx, &fy, J) || (std::abs(J[0]) < std::abs(J[2])) ||
             !(std::abs(J[0]) <= kOfxsFilterRowsMaxWidth) ) {
            return false;
        }
        const double wa = ofxsFilterPrefilterClampWidth(std::abs(J[0]), kOfxsFilterRowsMaxWidth);
        const int n = _entries[0].of(wa);
        const int W = (std::max)(0, x2 - x1);
        along->x1 = x1;
        along->fx.resize(W);
        along->taps.resize(W);
        along->ok.resize(W);
        for (int i = 0; i < W; ++i) {
            ofxsFilterTransformPixel(H, x1 + i, y, kOfxsFilterAnywhere, false, &along->fx[i], &fy, J);
            along->ok[i] = tableTaps(along->fx[i], n, wa, &along->taps[i]);
        }

        return true;
    }

    // interpolate() at the pixels [x1, x2) of the row, of an affine axis-aligned H whose taps along the row are along
    // (alongOf, with this row's scratch), into pixels: fy and J are those of every pixel of the row
    // (ofxsFilterTransformPixel). The same values as interpolate() within a few units in the last place, computed in
    // the same order: the columns that a run of pixels reads are computed together, and each pixel's taps along the row
    // are along's. black, if not nullptr: the pixels x with black[x - x1] nonzero are 0, and their columns are not
    // computed (the pixels beyond the edge with Black Outside, ofxsFilterEdgeBlack).
    void interpolateAligned(const Along& along,
                            int x1,
                            int x2,
                            double fy,
                            const double J[4],
                            const unsigned char* black,
                            float* pixels)
    {
        if (_clamp) {
            aligned<true>(along, x1, x2, fy, J, black, pixels);
        } else {
            aligned<false>(along, x1, x2, fy, J, black, pixels);
        }
    }

private:
    using Store = OfxsFilterRowsScratch::Axis;
    using Phase = OfxsFilterRowsScratch::Phase;

    // the row's line on an axis (0: along the source rows): the source position of the pixel x = 0, along the axis (fa)
    // and across it (fc), and the slope
    struct Line
    {
        bool ok = false;
        double fa = 0., fc = 0., slope = 0.;
    };

    // The run of an axis: the columns [lo, hi], computed at n entries per pixel, at lo - base in the store.
    // Invariant: base <= lo and hi < base + the store's size.
    struct Run
    {
        Store* store = nullptr;
        int n = 0; // 0: empty
        int base = 0;
        int lo = 0, hi = -1;
    };

    // The taps across the row of a column (columnTaps): n of them, the tap i at the pixel shift + index[i] from the
    // bounds' start (index -1 with black: outside the bounds), with the weight k[i]
    struct ColumnTaps
    {
        int n = 0;
        const double* k = nullptr;
        const int* index = nullptr;
        int shift = 0;
        bool black = false;
    };

    // ofxsFilterRowsEntries(w), kept while w doesn't change (along a row, it rarely does): measured, 5 to 30 % of the
    // time of the affine renders (Cubic, Lanczos4; Apple clang, GCC 13)
    struct Entries
    {
        double w = -1.;
        int n = 1;

        int of(double width)
        {
            if (width != w) {
                w = width;
                n = ofxsFilterRowsEntries(width);
            }

            return n;
        }
    };

    // how far from the run a pixel still extends it, and the columns kept on each side of a pixel's when the run is
    // moved in its store
    static constexpr int kMargin = 64;
    // the size of a new store, in columns
    static constexpr int kMinColumns = 256;
    // the columns that computeRange computes ahead of a pixel's, where they share their taps
    static constexpr int kAhead = 32;

    // interpolate(), with clamp known at compile time
    template <bool clamp>
    void pixel(double fx,
               double fy,
               const double J[4],
               float* tmpPix)
    {
        if constexpr (Traits::zeroTaps) {
            if ( zeroTaps() ) {
                // Rows (compat), where the source may hold a sample that is not finite: per pixel, which reads the
                // samples of weight 0 that the reference reads (ofxsFilterRowsZeroTapsPixel)
                perPixel<clamp>(fx, fy, J, tmpPix);

                return;
            }
        }
        const bool rows = !(std::abs(J[0]) < std::abs(J[2]));
        const double along = rows ? J[0] : J[2];
        const double wa = ofxsFilterPrefilterClampWidth(std::abs(along), kOfxsFilterRowsMaxWidth);
        Taps ta;
        if ( !_lines[rows ? 0 : 1].ok || !(std::abs(along) <= kOfxsFilterRowsMaxWidth) ||
             !tableTaps(rows ? fx : fy, _entries[0].of(wa), wa, &ta) ) {
            // no line, a step along the row wider than the widest filter (near a horizon: neighbouring pixels share no
            // column), no tap, or Rows (compat)'s taps along the row near a tie (tableTaps: rounded one by one)
            perPixel<clamp>(fx, fy, J, tmpPix);

            return;
        }
        const double wc = ofxsFilterPrefilterClampWidth(std::abs(rows ? J[3] : J[1]), kOfxsFilterRowsMaxWidth);
        Run& run = _runs[rows ? 0 : 1];
        // (Rows (compat) in perspective: each column has the width of the row's line, -1 in the run)
        const int nc = (perColumn(rows) ? -1 : _entries[1].of(wc));
        cover(run, rows, nc, wc, ta.first + ta.offset[0], ta.first + ta.offset[ta.n - 1]);
        sum<clamp>(run, ta, tmpPix);
    }

    // Rows (compat) (zeroTaps): whether the source may hold a sample that is not finite (OfxsFilterRowsCompatRow::finite)
    bool zeroTaps() const
    {
        return !(_compat && _compat->finite);
    }

    // a pixel: along the row, its taps ta over the column results of run (which holds them). Where a sum is NaN
    // (before its clamp), on their limits (OfxsFilterLimit), except Rows (compat) (Traits::plainSums)
    template <bool clamp>
    void sum(const Run& run,
             const Taps& ta,
             float* tmpPix) const
    {
        [[maybe_unused]] const bool nan = sumOf<clamp, double>(run, ta, tmpPix);
        if constexpr (!Traits::plainSums) {
            if ( UNLIKELY(nan) ) {
                sumLimit<clamp>(run, ta, tmpPix);
            }
        }
    }

    template <bool clamp>
    NEVER_INLINE void sumLimit(const Run& run,
                               const Taps& ta,
                               float* tmpPix) const
    {
        sumOf<clamp, OfxsFilterLimit>(run, ta, tmpPix);
    }

    // sum() on sums of type A (double, or OfxsFilterLimit): whether a sum was NaN before its clamp
    template <bool clamp, class A>
    bool sumOf(const Run& run,
               const Taps& ta,
               float* tmpPix) const
    {
        const Store& st = *run.store;
        A acc[nComponents];
        A vmin[nComponents];
        A vmax[nComponents];
        ofxsFilterFill<nComponents, A>( acc, A(0.) );
        ofxsFilterFill<nComponents, A>( vmin, A(HUGE_VAL) );
        ofxsFilterFill<nComponents, A>( vmax, A(-HUGE_VAL) );
        bool any = false;
        bool black = false;
        for (int i = 0; i < ta.n; ++i) {
            const size_t e = (size_t)(ta.first + ta.offset[i] - run.base);
            const unsigned char fl = st.flags[e];
            any = any || (fl & kOfxsFilterRowsAny);
            black = black || (fl & kOfxsFilterRowsBlack);
            if constexpr ( std::is_same<A, double>::value ) {
                ofxsFilterRowsAdd<nComponents, clamp>(ta.k[i], fl, &st.v[e * nComponents], clamp ? &st.lo[e * nComponents] : nullptr,
                                                      clamp ? &st.hi[e * nComponents] : nullptr, _perPass || _clipNegative, acc, vmin, vmax);
            } else {
                A v[nComponents], lo[nComponents], hi[nComponents];
                for (int c = 0; c < nComponents; ++c) {
                    v[c] = st.v[e * nComponents + c];
                    lo[c] = clamp ? st.lo[e * nComponents + c] : 0.;
                    hi[c] = clamp ? st.hi[e * nComponents + c] : 0.;
                }
                ofxsFilterRowsAdd<nComponents, clamp, A>(ta.k[i], fl, v, lo, hi, _perPass || _clipNegative, acc, vmin, vmax);
            }
        }
        return ofxsFilterRowsFinish<nComponents, clamp, A>(acc, vmin, vmax, any, black, _perPass || _clipNegative, tmpPix);
    }

    // interpolateAligned(), with clamp known at compile time: the pixels in chunks, each chunk's columns covered at once
    // (a chunk keeps the run's store small at large downscales)
    template <bool clamp>
    void aligned(const Along& along,
                 int x1,
                 int x2,
                 double fy,
                 const double J[4],
                 const unsigned char* black,
                 float* pixels)
    {
        static constexpr int kChunk = 256;
        if constexpr (Traits::zeroTaps) {
            if ( zeroTaps() ) {
                // Rows (compat), where the source may hold a sample that is not finite: per pixel (pixel())
                for (int x = x1; x < x2; ++x) {
                    float* const pix = pixels + (size_t)(x - x1) * nComponents;
                    if (black && black[x - x1]) {
                        std::fill_n(pix, nComponents, 0.f);
                    } else {
                        perPixel<clamp>(along.fx[x - along.x1], fy, J, pix);
                    }
                }

                return;
            }
        }
        // (the row is axis-aligned, Jxy = Jyx = 0: its width across the row is |Jyy|)
        const double wc = ofxsFilterPrefilterClampWidth(std::abs(J[3]), kOfxsFilterRowsMaxWidth);
        const int nc = _entries[1].of(wc);
        Run& run = _runs[0];
        for (int a = x1; a < x2; a += kChunk) {
            const int b = (std::min)(x2, a + kChunk);
            int lo = INT_MAX, hi = INT_MIN;
            for (int x = a; x < b; ++x) {
                const int i = x - along.x1;
                if ( along.ok[i] && !(black && black[x - x1]) ) {
                    const Taps& ta = along.taps[i];
                    lo = (std::min)(lo, ta.first + ta.offset[0]);
                    hi = (std::max)(hi, ta.first + ta.offset[ta.n - 1]);
                }
            }
            if (lo <= hi) {
                cover(run, true, nc, wc, lo, hi);
            }
            for (int x = a; x < b; ++x) {
                const int i = x - along.x1;
                float* const pix = pixels + (size_t)(x - x1) * nComponents;
                if (black && black[x - x1]) {
                    std::fill_n(pix, nComponents, 0.f);
                } else if (along.ok[i]) {
                    sum<clamp>(run, along.taps[i], pix);
                } else {
                    perPixel<clamp>(along.fx[i], fy, J, pix);
                }
            }
        }
    }

    // ofxsFilterInterpolate2DRows at the pixel
    template <bool clamp>
    void perPixel(double fx,
                  double fy,
                  const double J[4],
                  float* tmpPix) const
    {
        ofxsFilterInterpolate2DRows<PIX, nComponents, filter, clamp, Traits>(fx, fy, J[0], J[1], J[2], J[3], _srcImg, _blackOutside, tmpPix,
                                                                             _clampMode, _clipNegative, _compat);
    }

    // with Black Outside, whether the columns along the row beyond the source are black (else they repeat its edge:
    // Rows (compat) on a translation or a skew)
    bool blackAlong() const
    {
        if constexpr (Traits::repeatEdgeX) {
            return _blackAlong;
        } else {
            return _blackOutside;
        }
    }

    // The column (or source row) where the row's line is crossed for the result of col (ofxsFilterRowsCrossColumn)
    int crossColumn(bool rows,
                    int col) const
    {
        return rows ? ofxsFilterRowsCrossColumn<Traits>(col, blackAlong(), _blackOutside, _bounds.x1, _bounds.x2) :
               ofxsFilterRowsCrossColumn<Traits>(col, blackAlong(), _blackOutside, _bounds.y1, _bounds.y2);
    }

    // Rows (compat) in perspective, a row along the source rows: each column has the width of the row's line
    bool perColumn(bool rows) const
    {
        if constexpr (Traits::perspectiveLine) {
            return rows && _perColumn;
        } else {
            return false;
        }
    }

    int size(const Run& run) const
    {
        return (int)run.store->flags.size();
    }

    // The columns [a, b] of a pixel in its axis' run, at n entries per pixel (the width w across the row): those that
    // the run doesn't hold are computed
    void cover(Run& run,
               bool rows,
               int n,
               double w,
               int a,
               int b)
    {
        if ( (run.n != n) || (b < run.lo - kMargin) || (a > run.hi + kMargin) ) {
            // a new run: the first pixel, another n, or far from the run (the columns between are not computed)
            run.n = n;
            run.lo = a;
            run.hi = a - 1;
        } else if ( ( (std::min)(a, run.lo) < run.base ) || ( (std::max)(b, run.hi) >= run.base + size(run) ) ) {
            // the run leaves its store: only its columns near [a, b] are kept (the pixels move along the row)
            run.lo = (std::max)(run.lo, a - kMargin);
            run.hi = (std::min)(run.hi, b + kMargin);
            if (run.lo > run.hi) {
                run.lo = a;
                run.hi = a - 1;
            }
        }
        const int lo = (std::min)(a, run.lo), hi = (std::max)(b, run.hi);
        if ( (lo < run.base) || ( hi >= run.base + size(run) ) ) {
            place(run, lo, hi);
        }
        // where the row follows the source rows without a slope (an axis-aligned scale), every column has the same taps:
        // the new columns are computed together, and a few ahead for the next pixels (up to the source's edge: beyond it
        // with Black Outside, a column only has flags)
        const bool uniform = rows && (_lines[0].slope == 0.) && !perColumn(rows);
        if (b > run.hi) {
            if (uniform) {
                const int to = (std::max)( b, (std::min)( { b + kAhead, _bounds.x2 - 1, run.base + size(run) - 1 } ) );
                computeRange(run, run.hi + 1, to, n, w);
                run.hi = to;
            } else {
                for (int col = run.hi + 1; col <= b; ++col) {
                    compute(run, rows, col, n, w);
                }
                run.hi = b;
            }
        }
        if (a < run.lo) {
            if (uniform) {
                const int from = (std::min)( a, (std::max)( { a - kAhead, _bounds.x1, run.base } ) );
                computeRange(run, from, run.lo - 1, n, w);
                run.lo = from;
            } else {
                for (int col = run.lo - 1; col >= a; --col) {
                    compute(run, rows, col, n, w);
                }
                run.lo = a;
            }
        }
    }

    // The store of the run moved (and grown if needed) to hold [lo, hi] and the run's columns, in its middle
    void place(Run& run,
               int lo,
               int hi)
    {
        Store& st = *run.store;
        const int span = hi - lo + 1;
        int newSize = (std::max)(size(run), kMinColumns);
        while (newSize < span + 2 * kMargin) {
            newSize *= 2;
        }
        const int newBase = lo - (newSize - span) / 2;
        const bool used = (run.lo <= run.hi);
        if ( newSize != size(run) ) {
            Store nst;
            nst.v.resize( (size_t)newSize * nComponents );
            nst.flags.resize(newSize);
            if (_clamp) {
                nst.lo.resize( (size_t)newSize * nComponents );
                nst.hi.resize( (size_t)newSize * nComponents );
            }
            if (used) {
                move(st, run.lo - run.base, nst, run.lo - newBase, run.hi - run.lo + 1);
            }
            std::swap(st, nst);
        } else if (used) {
            move(st, run.lo - run.base, st, run.lo - newBase, run.hi - run.lo + 1);
        }
        run.base = newBase;
    }

    // count column results from src at i to dst at j (they may overlap)
    void move(Store& src,
              int i,
              Store& dst,
              int j,
              int count) const
    {
        std::memmove( &dst.v[(size_t)j * nComponents], &src.v[(size_t)i * nComponents], sizeof(double) * nComponents * count );
        std::memmove( &dst.flags[j], &src.flags[i], count );
        if (_clamp) {
            std::memmove( &dst.lo[(size_t)j * nComponents], &src.lo[(size_t)i * nComponents], sizeof(double) * nComponents * count );
            std::memmove( &dst.hi[(size_t)j * nComponents], &src.hi[(size_t)i * nComponents], sizeof(double) * nComponents * count );
        }
    }

    // where the row's line crosses the centre of the column (or source row) col, as ofxsFilterInterpolate2DRows draws
    // the line from each pixel
    double cross(bool rows,
                 int col) const
    {
        const Line& ln = _lines[rows ? 0 : 1];

        return ln.fc + ln.slope * (col + 0.5 - ln.fa);
    }

    // The column (or source row) col of the run: the filter across the row where the row's line crosses it, at n entries
    // per pixel (the width w)
    void compute(Run& run,
                 bool rows,
                 int col,
                 int n,
                 double w)
    {
        Store& st = *run.store;
        const size_t e = (size_t)(col - run.base);
        double* const r = &st.v[e * nComponents];
        if constexpr (Traits::perspectiveLine) {
            if ( perColumn(rows) ) {
                // the width of the row's line at the column
                w = ofxsFilterRowsColumnWidth<Traits>(_compat, true, col, w);
                n = _entries[1].of(w);
            }
        }
        const int index = rows ? ofxsFilterPrefilterTapIndex(col, blackAlong(), _bounds.x1, _bounds.x2, _rod.x1, _rod.x2) :
                          ofxsFilterPrefilterTapIndex(col, blackAlong(), _bounds.y1, _bounds.y2, _rod.y1, _rod.y2);
        if ( !columnTaps(rows, cross( rows, crossColumn(rows, col) ), n, w, index >= 0) ) {
            st.flags[e] = 0;
            for (int c = 0; c < nComponents; ++c) {
                r[c] = 0.;
            }

            return;
        }
        constexpr std::ptrdiff_t pixelBytes = nComponents * sizeof(PIX);
        const std::ptrdiff_t step = rows ? _rowBytes : pixelBytes;
        const char* const base = (index < 0) ? nullptr :
                                 ( rows ? _data + (std::ptrdiff_t)index * pixelBytes : _data + index * _rowBytes ) + _col.shift * step;
        if (_clamp) {
            st.flags[e] = ofxsFilterRowsColumn<PIX, nComponents, true>(base, step, _col.k, _col.index, _col.n, _col.black, _perPass, _clipNegative,
                                                                       r, &st.lo[e * nComponents], &st.hi[e * nComponents]);
        } else {
            st.flags[e] = ofxsFilterRowsColumn<PIX, nComponents, false>(base, step, _col.k, _col.index, _col.n, _col.black, false, _clipNegative,
                                                                        r, nullptr, nullptr);
        }
        if constexpr (!Traits::plainSums) {
            const bool nan = ofxsFilterAnyNaN<nComponents>(r);
            if ( UNLIKELY(nan) ) {
                columnLimit(base, step, r);
            }
        }
    }

    // the column result r of compute() (the taps _col from base), on the limits of the samples (OfxsFilterLimit), in
    // its channels that the double sums made NaN
    NEVER_INLINE void columnLimit(const char* base,
                                  std::ptrdiff_t step,
                                  double* r) const
    {
        OfxsFilterLimit v[nComponents], lo[nComponents], hi[nComponents];
        if (_clamp) {
            ofxsFilterRowsColumn<PIX, nComponents, true, OfxsFilterLimit>(base, step, _col.k, _col.index, _col.n, _col.black, _perPass, _clipNegative,
                                                                          v, lo, hi);
        } else {
            ofxsFilterRowsColumn<PIX, nComponents, false, OfxsFilterLimit>(base, step, _col.k, _col.index, _col.n, _col.black, false, _clipNegative,
                                                                           v, nullptr, nullptr);
        }
        for (int c = 0; c < nComponents; ++c) {
            if ( std::isnan(r[c]) ) {
                r[c] = v[c].value();
            }
        }
    }

    // compute(run, true, col, n, w) for the columns [c1, c2], where the row's line has no slope on the rows axis: the
    // same taps for every column, applied row by row of the source to all the columns at once. Each column adds its
    // taps in the same order as ofxsFilterRowsColumn, so the same values within a few units in the last place. Measured
    // with kAhead: without it, an axis-aligned downscale by 3 takes 1.2 to 1.9 times as long (Cubic, Lanczos4; GCC 13,
    // Apple clang), and without kAhead alone, 1.2 to 2 times.
    void computeRange(Run& run,
                      int c1,
                      int c2,
                      int n,
                      double w)
    {
        // the columns beyond the source (Black Outside) are computed one by one: the others, [d1, d2], together
        int d1 = c1, d2 = c2;
        while ( (d1 <= d2) && (ofxsFilterPrefilterTapIndex(d1, blackAlong(), _bounds.x1, _bounds.x2, _rod.x1, _rod.x2) < 0) ) {
            compute(run, true, d1++, n, w);
        }
        while ( (d2 >= d1) && (ofxsFilterPrefilterTapIndex(d2, blackAlong(), _bounds.x1, _bounds.x2, _rod.x1, _rod.x2) < 0) ) {
            compute(run, true, d2--, n, w);
        }
        if (d1 > d2) {
            return;
        }
        Store& st = *run.store;
        const int count = d2 - d1 + 1;
        unsigned char* const F = &st.flags[d1 - run.base];
        double* const V = &st.v[(size_t)(d1 - run.base) * nComponents];
        double* const L = _clamp ? &st.lo[(size_t)(d1 - run.base) * nComponents] : nullptr;
        double* const Hi = _clamp ? &st.hi[(size_t)(d1 - run.base) * nComponents] : nullptr;
        const size_t values = (size_t)count * nComponents;
        if ( !columnTaps(true, cross(true, d1), n, w, true) ) {
            std::fill(V, V + values, 0.);
            std::fill(F, F + count, 0);

            return;
        }
        // the pixel of each column in a source row (inside the bounds: consecutive, but at the clamped edges)
        if ( (int)st.index.size() < count ) {
            st.index.resize(count);
        }
        int* const index = st.index.data();
        for (int i = 0; i < count; ++i) {
            index[i] = ofxsFilterPrefilterTapIndex(d1 + i, blackAlong(), _bounds.x1, _bounds.x2, _rod.x1, _rod.x2) * nComponents;
        }
        const unsigned char flags = _clamp ? columnsSum<true>(index, count, V, L, Hi) : columnsSum<false>(index, count, V, nullptr, nullptr);
        std::fill(F, F + count, flags);
        if (_perPass || _clipNegative) {
            for (size_t i = 0; i < values; ++i) {
                V[i] = ofxsFilterRowsColumnEnd(V[i], _clamp ? L[i] : 0., _clamp ? Hi[i] : 0., _perPass, _clipNegative);
            }
        }
        if constexpr (!Traits::plainSums) {
            const bool nan = ofxsFilterAnyNaN( V, (size_t)values );
            if ( UNLIKELY(nan) ) {
                rangeLimit(run, d1, count, n, w);
            }
        }
    }

    // The sums of computeRange: the taps _col of the columns whose pixel in a source row is at index[i] (in PIX, from
    // the row's start), count of them, into V, and with clamp the range of what each read into L and Hi (nComponents
    // per column); returns their flags (ofxsFilterRowsColumn). Each column adds its taps in the order of
    // ofxsFilterRowsColumn, so the same values within a few units in the last place. The columns go in blocks of B,
    // whose sums (and with clamp, ranges) stay in registers over a group of G taps, instead of going through memory at
    // every tap: renders of axis-aligned downscales by 2 to 50 with Lanczos4 were 1.25 to 1.35 times as fast without Clamp
    // and about twice as fast with it (Apple clang, arm64), and 1.15 to 1.4 times as fast without Clamp and 0.9 to 1.1
    // times with it (GCC 13, x86-64, where a sum and a range per channel fill the 16 vector registers).
    template <bool clamp>
    unsigned char columnsSum(const int* index,
                             int count,
                             double* V,
                             double* L,
                             double* Hi) const
    {
        // the values of a block (B columns of nComponents sums): half the doubles that the vector registers hold (32
        // registers of 2 doubles on arm64, 16 on x86-64 up to SSE4.2), a quarter of those with clamp (a sum and a range
        // per channel); larger blocks spill to memory (measured: no-clamp blocks of 32 values were 1.5 to 2.6 times
        // as slow as blocks of 16 with GCC 13 on x86-64-v2, and 1.1 times as fast with Apple clang on arm64)
#if defined(__aarch64__) || defined(_M_ARM64)
        constexpr int lanes = 32;
#else
        constexpr int lanes = 16;
#endif
        constexpr int B = (std::max)(1, (clamp ? lanes / 4 : lanes) / nComponents);
        constexpr int G = 8;
        constexpr int capacity = OfxsFilterRowsTaps<filter>::capacity;
        // the taps whose weight is not 0: their weight and source row; nullptr: outside the bounds, a zero sample, kept
        // only where it is in the range (Deringing's passes)
        double tk[capacity];
        const PIX* trow[capacity];
        int m = 0;
        unsigned char flags = 0;
        for (int j = 0; j < _col.n; ++j) {
            const double k = _col.k[j];
            if (k == 0.) {
                continue;
            }
            if ( _col.black && (_col.index[j] < 0) ) {
                flags |= kOfxsFilterRowsBlack;
                if (clamp && _perPass) {
                    tk[m] = k;
                    trow[m++] = nullptr;
                }
                continue;
            }
            flags |= kOfxsFilterRowsAny;
            tk[m] = k;
            trow[m++] = reinterpret_cast<const PIX*>( _data + (std::ptrdiff_t)(_col.shift + _col.index[j]) * _rowBytes );
        }
        if (m == 0) {
            std::fill(V, V + (size_t)count * nComponents, 0.);
            if (clamp) {
                std::fill(L, L + (size_t)count * nComponents, HUGE_VAL);
                std::fill(Hi, Hi + (size_t)count * nComponents, -HUGE_VAL);
            }
        }
        // the taps in groups of G, each over all the columns: a group reads G source rows at once, which the
        // processor's prefetch follows (all the taps of a wide filter at once, it doesn't)
        for (int t1 = 0; t1 < m; t1 += G) {
            const int t2 = (std::min)(m, t1 + G);
            int i = 0;
            for (; i + B <= count; i += B) {
                double* const v = V + (size_t)i * nComponents;
                double* const lo = clamp ? L + (size_t)i * nComponents : nullptr;
                double* const hi = clamp ? Hi + (size_t)i * nComponents : nullptr;
                if (index[i + B - 1] - index[i] == (B - 1) * nComponents) {
                    columnsBlock<clamp, B, true>(tk, trow, t1, t2, index + i, v, lo, hi);
                } else {
                    columnsBlock<clamp, B, false>(tk, trow, t1, t2, index + i, v, lo, hi);
                }
            }
            for (; i < count; ++i) {
                columnsBlock<clamp, 1, true>(tk, trow, t1, t2, index + i, V + (size_t)i * nComponents, clamp ? L + (size_t)i * nComponents : nullptr,
                                             clamp ? Hi + (size_t)i * nComponents : nullptr);
            }
        }

        return flags;
    }

    // The taps [t1, t2) of columnsSum (their weights tk and source rows trow, nullptr for a zero sample) of the b
    // columns whose pixels in a row are at index[0], ..., index[b - 1] (contiguous: consecutive, from index[0]), added
    // to their sums v (and with clamp, ranges lo and hi) so far, or from 0 (and an empty range) at the first tap
    template <bool clamp, int b, bool contiguous>
    static ALWAYS_INLINE void columnsBlock(const double* tk,
                                           const PIX* const* trow,
                                           int t1,
                                           int t2,
                                           const int* index,
                                           double* v,
                                           double* vlo,
                                           double* vhi)
    {
        constexpr int nv = b * nComponents;
        // written before they are read: from the start values at the first tap, else from v (and vlo, vhi)
        double a[nv];
        [[maybe_unused]] double lo[nv]; // (clamp only)
        [[maybe_unused]] double hi[nv];
        if (t1 == 0) {
            ofxsFilterFill<nv>(a, 0.);
            if constexpr (clamp) {
                ofxsFilterFill<nv>(lo, HUGE_VAL);
                ofxsFilterFill<nv>(hi, -HUGE_VAL);
            }
        } else {
            for (int e = 0; e < nv; ++e) {
                a[e] = v[e];
                if constexpr (clamp) {
                    lo[e] = vlo[e];
                    hi[e] = vhi[e];
                }
            }
        }
        for (int t = t1; t < t2; ++t) {
            const PIX* const row = trow[t];
            if constexpr (clamp) {
                if (!row) {
                    // a zero sample in the range
                    for (int e = 0; e < nv; ++e) {
                        lo[e] = (std::min)(lo[e], 0.);
                        hi[e] = (std::max)(hi[e], 0.);
                    }
                    continue;
                }
            }
            const double k = tk[t];
            const PIX* const first = row + index[0];
            for (int e = 0; e < nv; ++e) {
                // (contiguous: the pixels from the first one, which the compiler loads as one vector)
                const double p = contiguous ? first[e] : row[index[e / nComponents] + e % nComponents];
                a[e] += k * p;
                if constexpr (clamp) {
                    lo[e] = (std::min)(lo[e], p);
                    hi[e] = (std::max)(hi[e], p);
                }
            }
        }
        for (int e = 0; e < nv; ++e) {
            v[e] = a[e];
            if constexpr (clamp) {
                vlo[e] = lo[e];
                vhi[e] = hi[e];
            }
        }
    }

    // the columns [d1, d1 + count) of computeRange whose result is NaN, again one by one, on the limits (compute(),
    // columnLimit). Never inlined: with this loop in computeRange, GCC 13 no longer inlined compute() in its callers,
    // a call per column in a rotation
    NEVER_INLINE void rangeLimit(Run& run,
                                 int d1,
                                 int count,
                                 int n,
                                 double w)
    {
        const double* const V = &run.store->v[(size_t)(d1 - run.base) * nComponents];
        for (int i = 0; i < count; ++i) {
            // each channel's isnan, not ofxsFilterAnyNaN<nComponents> (a test of their sum): opposite infinities in a
            // pixel would make the sum NaN, and the column would be computed again for nothing
            bool col = false;
            for (int c = 0; c < nComponents; ++c) {
                col |= std::isnan(V[(size_t)i * nComponents + c]);
            }
            if (col) {
                compute(run, true, d1 + i, n, w);
            }
        }
    }

    // The taps across the row where the row's line crosses a column at f, at n entries per pixel (the width w), into
    // _col. False if there is no tap. pixels false: a column beyond the source along the row (Black Outside), whose
    // taps are all zero samples, read for their weights alone (ofxsFilterRowsColumn without base): the taps from the
    // tables then get no pixels (measured: numbering them took three quarters of the time of a keystone with Black
    // Outside, whose taps across the row near its horizon are wide and partly beyond the source).
    ALWAYS_INLINE bool columnTaps(bool rows,
                                  double f,
                                  int n,
                                  double w,
                                  bool pixels)
    {
        const int b1 = rows ? _bounds.y1 : _bounds.x1, b2 = rows ? _bounds.y2 : _bounds.x2;
        const int r1 = rows ? _rod.y1 : _rod.x1, r2 = rows ? _rod.y2 : _rod.x2;
        Taps t;
        bool ok = true;
        if ( !tableTaps(f, n, w, &t) ) {
            // beyond the tables, or a phase with no tap (then ofxsFilterRowsTaps finds none either), or Rows (compat)'s
            // taps near a tie (ofxsFilterRowsNearTie)
            ok = ofxsFilterRowsTaps<filter, Traits>(f, w, _blackOutside, b1, b2, r1, r2, &_tc);
            _col = { _tc.n, _tc.k, _tc.index, 0, _tc.black }; // (no tap: _tc.n is 0)
        } else if ( (t.first + t.offset[0] >= b1) && (t.first + t.offset[t.n - 1] < b2) ) {
            // every tap in the bounds: the table's offsets from the first pixel (measured: numbering each tap instead
            // takes 12 to 45 % more time on perspectives and rotations)
            _col = { t.n, t.k, t.offset, t.first - b1, false };
        } else if (!pixels) {
            _col = { t.n, t.k, nullptr, 0, true };
        } else {
            bool black = false;
            for (int i = 0; i < t.n; ++i) {
                _tc.index[i] = ofxsFilterPrefilterTapIndex(t.first + t.offset[i], _blackOutside, b1, b2, r1, r2);
                black = black || (_tc.index[i] < 0);
            }
            _col = { t.n, t.k, _tc.index, 0, black };
        }

        return ok;
    }

    // The taps of ofxsFilterRowsTaps<filter>(f, w) whose weight is not 0, n = ofxsFilterRowsEntries(w), from the
    // scratch's tables. The tap at the pixel i reads the entry i n + Q, Q = ceil(n / 2 - 0.5 - f n) (as
    // ofxsFilterRowsTaps computes it): with Q = p - m n (p in [0, n)), the tap m + j reads the entry j n + p, so its
    // weight depends on n and the phase p alone. False if there is no tap, or if f n is beyond the tables (|Q| >= 1e9),
    // or with Rows (compat), if the taps are near a tie (ofxsFilterRowsNearTie: they are rounded one by one). w: the
    // width (Rows (compat): ofxsFilterRowsEntryOffsetOf).
    ALWAYS_INLINE bool tableTaps(double f,
                                 int n,
                                 [[maybe_unused]] double w,
                                 Taps* t)
    {
        if constexpr (Traits::floatTaps) {
            if ( ofxsFilterRowsNearTie<Traits, filter>(f, n, w) ) {
                return false;
            }
        }
        const double y = ofxsFilterRowsEntryOffsetOf<Traits>(f, n, w); // Q, as ofxsFilterRowsTaps computes it
        if ( !(std::abs(y) < 1e9) ) {
            return false;
        }
        const int Q = (int)y;
        const std::vector<Phase>& phs = phases(n);
        int q, p;
        ofxsFilterRowsPhase(Q, n, _inverse, &q, &p);
        const Phase& ph = phs[p];
        t->first = -q;
        t->n = (int)ph.k.size();
        t->offset = ph.offset.data();
        t->k = ph.k.data();

        return t->n > 0;
    }

    // The n phases of the taps at n entries per pixel (tableTaps), built at the first use: in phase p, the taps j whose
    // entry j n + p is within the filter's radius R (in entries), normalised as ofxsFilterRowsTaps normalises them (the
    // same sum: the taps that only one of them has are beyond R, with the weight 0); those whose weight is not 0 are kept
    ALWAYS_INLINE const std::vector<Phase>& phases(int n)
    {
        if (n == _phasesN) {
            return *_phases;
        }
        _phasesN = n;
        _inverse = 1. / n;
        _phases = &phasesOf(n);

        return *_phases;
    }

    // phases(), built where needed
    NEVER_INLINE std::vector<Phase>& phasesOf(int n)
    {
        std::vector<Phase>& phases = _scratch->phases[n];
        if ( phases.empty() ) {
            constexpr int R = (std::min)(ofxsFilterRadius(filter), kOfxsFilterRowsTableRadius) * kOfxsFilterRowsTable;
            static_assert(R >= kOfxsFilterRowsTable, "R + p and R - p are not negative");
            const double* table = ofxsFilterRowsTable<filter, Traits::mitchell033>();
            phases.resize(n);
            for (int p = 0; p < n; ++p) {
                const int j1 = -( (R + p) / n ), j2 = (R - p) / n;
                double sum = 0.;
                for (int j = j1; j <= j2; ++j) {
                    sum += table[j * n + p];
                }
                if (sum == 0.) {
                    continue; // no tap
                }
                for (int j = j1; j <= j2; ++j) {
                    if (table[j * n + p] != 0.) {
                        phases[p].offset.push_back(j);
                        phases[p].k.push_back(table[j * n + p] / sum);
                    }
                }
            }
        }

        return phases;
    }

    const OFX::Image* const _srcImg;
    const bool _blackOutside;
    const bool _clamp; // the result is clamped (the clamp of ofxsFilterInterpolate2DRows)
    const bool _perPass; // in passes (Deringing, eFilterClampNegative)
    const bool _clipNegative;
    const FilterClampEnum _clampMode;
    const OfxRectI _bounds;
    const OfxRectI _rod;
    const char* const _data;
    const std::ptrdiff_t _rowBytes;
    OfxsFilterRowsScratch* const _scratch;
    const OfxsFilterRowsCompatRow* const _compat; // Rows (compat): the row, or nullptr
    bool _blackAlong = true; // Rows (compat): blackAlong()
    bool _perColumn = false; // Rows (compat): perColumn()
    Line _lines[2]; // 0: along the source rows, 1: along the source columns
    Run _runs[2]; // the same
    Entries _entries[2]; // along the row, across it
    int _phasesN = 0; // phases(): the last n, its phases and 1 / n
    std::vector<Phase>* _phases = nullptr;
    double _inverse = 1.;
    ColumnTaps _col; // the taps across the row of the last column (columnTaps)
    OfxsFilterRowsTaps<filter> _tc; // _col's pixels (and weights beyond the tables), where they aren't the table's
};

// The image of the source RoD grown by grow (ofxsFilterOutputQuadOf), in output pixel coordinates: its corners, in
// order around it
struct OfxsFilterOutputQuad
{
    double x[4];
    double y[4];
};

// The corners of the source RoD grown by grow.x source pixels on each side in x and grow.y in y, mapped by the inverse
// of H, in order around its image (also the quad of the antialiased edge's box, ofxsFilterOutputRect). H is the inverse
// transform in pixel coordinates (output to source), rod the source RoD in pixels. False if H can't be inverted, or a
// corner maps to infinity or behind the camera.
inline bool
ofxsFilterOutputQuadOf(const OFX::Matrix3x3& H,
                       const OfxRectI& rod,
                       const OfxPointD& grow,
                       OfxsFilterOutputQuad* quad)
{
    OFX::Matrix3x3 F;
    if ( !H.inverse(&F) ) {
        return false;
    }
    for (int c = 0; c < 4; ++c) {
        // (x1, y1), (x2, y1), (x2, y2), (x1, y2): around the RoD, and around its image (a projective map with z > 0
        // keeps a convex quadrilateral convex, its corners in order)
        const bool right = (c == 1) || (c == 2);
        const OFX::Point3D p( right ? rod.x2 + grow.x : rod.x1 - grow.x, (c >= 2) ? rod.y2 + grow.y : rod.y1 - grow.y, 1. );
        const OFX::Point3D q = F * p;
        if ( !(q.z > 0.) || !(q.z < HUGE_VAL) ) {
            return false;
        }
        quad->x[c] = q.x / q.z;
        quad->y[c] = q.y / q.z;
        if ( !std::isfinite(quad->x[c]) || !std::isfinite(quad->y[c]) ) {
            return false;
        }
    }

    return true;
}

// The bounding box of quad's corners
inline OfxRectD
ofxsFilterOutputQuadBounds(const OfxsFilterOutputQuad& quad)
{
    OfxRectD r = { HUGE_VAL, HUGE_VAL, -HUGE_VAL, -HUGE_VAL };
    for (int c = 0; c < 4; ++c) {
        r.x1 = (std::min)(r.x1, quad.x[c]); r.x2 = (std::max)(r.x2, quad.x[c]);
        r.y1 = (std::min)(r.y1, quad.y[c]); r.y2 = (std::max)(r.y2, quad.y[c]);
    }

    return r;
}

// The image of the source RoD grown by grow.x source pixels on each side in x and grow.y in y, in output pixel
// coordinates: the bounding box of its corners mapped by the inverse of H (ofxsFilterOutputQuadOf, false where it is)
inline bool
ofxsFilterOutputRect(const OFX::Matrix3x3& H,
                     const OfxRectI& rod,
                     const OfxPointD& grow,
                     OfxRectD* rect)
{
    OfxsFilterOutputQuad quad = {};
    if ( !ofxsFilterOutputQuadOf(H, rod, grow, &quad) ) {
        return false;
    }
    *rect = ofxsFilterOutputQuadBounds(quad);

    return true;
}

// Rows (compat) with Black Outside: the output pixels that overlap the bounding box of quad (the image of the source
// grown by one source pixel, ofxsFilterRowsCompatMeets), those that it reaches into rounded out
inline void
ofxsFilterRowsCompatBox(const OfxsFilterOutputQuad& quad,
                        OfxRectI* box)
{
    const OfxRectD b = ofxsFilterOutputQuadBounds(quad);
    box->x1 = ofxsFloorToPixel(b.x1);
    box->y1 = ofxsFloorToPixel(b.y1);
    box->x2 = -ofxsFloorToPixel(-b.x2); // ceil
    box->y2 = -ofxsFloorToPixel(-b.y2);
}

// Rows (compat) with Black Outside: whether the output pixel (x, y) is rendered, as the reference renders it: it overlaps
// the image quad of the source RoD grown by one source pixel on each side (ofxsFilterOutputQuadOf with a grow of 1), by
// more than an edge (a pixel that only touches it is black, measured on translations by whole pixels along x); the
// others are black. box: the pixels that overlap the bounding box of quad (ofxsFilterRowsCompatBox). The separating
// axes of two convex polygons: those of the pixel are the box's, then the quad's edges.
inline bool
ofxsFilterRowsCompatMeets(const OfxsFilterOutputQuad& quad,
                          const OfxRectI& box,
                          int x,
                          int y)
{
    if ( (x < box.x1) || (x >= box.x2) || (y < box.y1) || (y >= box.y2) ) {
        return false;
    }
    const double cx = x + 0.5, cy = y + 0.5;
    for (int i = 0; i < 4; ++i) {
        const int j = (i + 1) & 3;
        // the normal of the edge from corner i to corner j, and the quad and the pixel projected on it, from the pixel's
        // centre
        const double nx = quad.y[i] - quad.y[j];
        const double ny = quad.x[j] - quad.x[i];
        const double r = 0.5 * ( std::abs(nx) + std::abs(ny) );
        double lo = HUGE_VAL, hi = -HUGE_VAL;
        for (int c = 0; c < 4; ++c) {
            const double d = nx * (quad.x[c] - cx) + ny * (quad.y[c] - cy);
            lo = (std::min)(lo, d);
            hi = (std::max)(hi, d);
        }
        if ( (lo >= r) || (hi <= -r) ) {
            return false;
        }
    }

    return true;
}

// Rows (compat) with Black Outside: the run [*xa, *xb) of the output pixels of [x1, x2) in the row y that
// ofxsFilterRowsCompatMeets renders (empty: *xa = *xb). Along a row, each of its tests is a bound on x (the quad's
// projections on an axis are monotonic in x, also as rounded), so the pixels it renders are one run: found from each
// end, a test per pixel outside it only.
inline void
ofxsFilterRowsCompatRun(const OfxsFilterOutputQuad& quad,
                        const OfxRectI& box,
                        int y,
                        int x1,
                        int x2,
                        int* xa,
                        int* xb)
{
    int a = (std::max)(x1, box.x1);
    int b = (std::min)(x2, box.x2);
    if ( (y < box.y1) || (y >= box.y2) || (a >= b) ) {
        *xa = *xb = x1;

        return;
    }
    while ( (a < b) && !ofxsFilterRowsCompatMeets(quad, box, a, y) ) {
        ++a;
    }
    while ( (b > a) && !ofxsFilterRowsCompatMeets(quad, box, b - 1, y) ) {
        --b;
    }
    *xa = a;
    *xb = b;
}

// The output pixels that the reference host renders with Black Outside (see the note on the reference host above
// ofxsFilterInterpolate2DRows): those that overlap the image of the source RoD grown by one source pixel on each
// side, as a box (Rows (compat) renders the pixels in it that meet that image, ofxsFilterRowsCompatMeets);
// ofxsFilterRowsCrossOfRow needs it to tell whether the reference's output passes the format. H is the inverse
// transform in pixel coordinates (output to source), rod the source RoD in pixels; quad, if given, receives that image
// (ofxsFilterOutputQuadOf). False if H can't be inverted, or a corner maps to infinity or behind the camera.
inline bool
ofxsFilterRowsReferenceBox(const OFX::Matrix3x3& H,
                           const OfxRectI& rod,
                           OfxRectI* box,
                           OfxsFilterOutputQuad* quad = nullptr)
{
    OfxsFilterOutputQuad q = {};
    const OfxPointD one = { 1., 1. };
    if ( !ofxsFilterOutputQuadOf(H, rod, one, &q) ) {
        return false;
    }
    ofxsFilterRowsCompatBox(q, box);
    if (quad) {
        *quad = q;
    }

    return true;
}

// The widths across the output row y of ofxsFilterInterpolate2DRows() when H (output to source, in pixels) has
// perspective, as the reference sizes them (measured: one white source pixel at a time through its corner pin,
// some 200 rows; doc/filtering.md). rod is the source RoD in pixels; format, if hasFormat, the output format in
// pixels. False (cross->on too) if H has no perspective or the row is not one the rule was measured for: the
// width is then |Jyy| at each pixel.
// - The row is the strip [y, y + 1] of the output. pL and pR are the pixels of the lowest and highest x of its
//   part inside the source RoD grown by one pixel. When the output box (ofxsFilterRowsReferenceBox) passes the
//   format on the right, both are kept inside the format.
// - wL and wR are |Jyy| at the centres of pL and pR.
// - The reference filters a buffer of source columns [A, B]: two output pixels of source (one source pixel at
//   least each) beyond the centres of pL and pR, and one column more. The width of a column is the line from
//   wL to wR over B - A columns, counted from the first column of the buffer that exists (the source RoD's
//   first one, or the first one that the format needs).
// reference: the reference's box of the output for H and rod (ofxsFilterRowsReferenceBox), or nullptr where there is
// none; it doesn't depend on the row, so a caller of many rows computes it once.
inline bool
ofxsFilterRowsCrossOfRow(const OFX::Matrix3x3& H,
                         int y,
                         const OfxRectI& rod,
                         bool hasFormat,
                         const OfxRectI& format,
                         const OfxRectI* reference,
                         OfxsFilterRowsCross* cross)
{
    cross->on = false;
    const double g = H(2,0), h = H(2,1);
    if ( ( (g == 0.) && (h == 0.) ) || (rod.x1 >= rod.x2) || (rod.y1 >= rod.y2) ) {
        return false;
    }
    const double reach = 1e6; // an x beyond it is "no end"
    const double s0 = rod.x1 - 1., s1 = rod.x2 + 1., t0 = rod.y1 - 1., t1 = rod.y2 + 1.;
    double xlo = HUGE_VAL, xhi = -HUGE_VAL;
    for (int k = 0; k < 3; ++k) {
        // the part of the line y + k / 2 inside the grown RoD: between two of the places where it meets an edge
        const double yy = y + 0.5 * k;
        const double w0 = h * yy + H(2,2);
        double cuts[5];
        int n = 0;
        for (int e = 0; e < 4; ++e) {
            const double v = (e == 0) ? s0 : (e == 1) ? s1 : (e == 2) ? t0 : t1;
            const int r = (e < 2) ? 0 : 1;
            const double den = H(r,0) - g * v;
            if (den != 0.) {
                const double x = (v * w0 - H(r,1) * yy - H(r,2)) / den;
                if ( (x > -reach) && (x < reach) ) {
                    // kept sorted
                    int i = n++;
                    for (; (i > 0) && (cuts[i - 1] > x); --i) {
                        cuts[i] = cuts[i - 1];
                    }
                    cuts[i] = x;
                }
            }
        }
        cuts[n] = reach;
        for (int i = 0; i < n; ++i) {
            const double mid = 0.5 * ( cuts[i] + (std::min)(cuts[i + 1], cuts[i] + 4.) );
            const double z = g * mid + w0;
            if (z <= 0.) {
                continue;
            }
            const double u = (H(0,0) * mid + H(0,1) * yy + H(0,2)) / z;
            const double v = (H(1,0) * mid + H(1,1) * yy + H(1,2)) / z;
            if ( (u >= s0) && (u <= s1) && (v >= t0) && (v <= t1) ) {
                xlo = (std::min)(xlo, cuts[i]);
                xhi = (std::max)(xhi, cuts[i + 1]);
            }
        }
    }
    if ( !(xlo <= xhi) ) {
        return false;
    }
    const bool boxed = (reference != nullptr);
    const OfxRectI box = boxed ? *reference : OfxRectI{0, 0, 0, 0};
    const bool past = hasFormat && ( !boxed || (box.x2 > format.x2) );
    if ( (xhi >= reach) && !hasFormat ) {
        return false;
    }
    double pL = std::floor(xlo), pR = std::floor(xhi);
    if (hasFormat) {
        pR = (std::min)(pR, format.x2 - 1.);
    }
    if (past) {
        pL = (std::max)(pL, (double)format.x1);
    }
    if ( !(pR > pL) ) {
        return false;
    }
    // the source x and the derivatives at the centre of the row
    const double yc = y + 0.5;
    const double x4[4] = { pL + 0.5, pL + 1.5, pR - 0.5, pR + 0.5 };
    double u4[4];
    double jyy[4], jxx[4], jyx[4];
    for (int i = 0; i < 4; ++i) {
        const OFX::Point3D t = H * OFX::Point3D(x4[i], yc, 1.);
        if ( !(t.z > 0.) ) {
            return false;
        }
        double J[4];
        ofxsFilterHomographyJacobian(H, t, J);
        u4[i] = t.x / t.z;
        jxx[i] = J[0];
        jyx[i] = J[2];
        jyy[i] = J[3];
    }
    // measured for rows that follow the rows of the source, from left to right
    if ( !(u4[1] > u4[0]) || !(u4[3] > u4[2]) || (std::abs(jxx[0]) < std::abs(jyx[0])) || (std::abs(jxx[3]) < std::abs(jyx[3])) ) {
        return false;
    }
    const double dL = (std::max)(1., u4[1] - u4[0]);
    const double dR = (std::max)(1., u4[3] - u4[2]);
    const double a = std::floor(u4[0] - 2. * dL + 0.5) - 1.;
    const double b = std::floor(u4[3] + 2. * dR + 0.5) + 1.;
    if ( !(b > a) || !(std::abs(a) < 1e9) || !(std::abs(b) < 1e9) ) {
        return false;
    }
    double first = (std::max)(a, (double)rod.x1);
    if (past) {
        // the source columns that the output cut at the format needs: from the image of its left edge
        const double ex = boxed ? (std::max)(box.x1, format.x1) : format.x1;
        const double ey[2] = { (double)( boxed ? (std::max)(box.y1, format.y1) : format.y1 ),
                               (double)( boxed ? (std::min)(box.y2, format.y2) : format.y2 ) };
        double umin = HUGE_VAL;
        for (int i = 0; i < 2; ++i) {
            const double z = g * ex + h * ey[i] + H(2,2);
            if (z > 0.) {
                umin = (std::min)( umin, (H(0,0) * ex + H(0,1) * ey[i] + H(0,2)) / z );
            }
        }
        if ( (umin < HUGE_VAL) && (std::abs(umin) < 1e9) ) {
            first = (std::max)(first, std::floor(umin) - 1.);
        }
    }
    cross->wL = std::abs(jyy[0]);
    cross->wR = std::abs(jyy[3]);
    cross->first = (int)first;
    cross->count = (int)(b - a);
    cross->on = true;

    return true;
} // ofxsFilterRowsCrossOfRow

// The output pixels whose widths bound those of ofxsFilterInterpolate2DRows() at the output pixels dstRect (both in
// the output pixel coordinates of H), for the source RoI: in perspective the width across a row comes from the two
// ends of the row inside the source (ofxsFilterRowsCrossOfRow), which may be outside dstRect (a tile). The ends are
// inside the image of the source RoD grown by one pixel, so dstRect is widened in x to it (ofxsFilterRowsReferenceBox),
// and without bound where that image has none, or where the source RoD is not known (rod nullptr: an infinite or empty
// RoD; ofxsFilterPrefilterWidthsBound then gives the cap). Without perspective, dstRect.
inline OfxRectD
ofxsFilterRowsWidthsRegion(const OFX::Matrix3x3& H,
                           const OfxRectD& dstRect,
                           const OfxRectI* rod)
{
    OfxRectD r = dstRect;
    if ( !ofxsFilterHasPerspective(H) ) {
        return r;
    }
    OfxRectI box = {0, 0, 0, 0};
    if ( rod && ofxsFilterRowsReferenceBox(H, *rod, &box) ) {
        r.x1 = (std::min)(r.x1, (double)box.x1);
        r.x2 = (std::max)(r.x2, (double)box.x2);
    } else {
        r.x1 = -HUGE_VAL;
        r.x2 = HUGE_VAL;
    }

    return r;
}

// ofxsFilterRowsCrossOfRow with the reference's box computed here
inline bool
ofxsFilterRowsCrossOfRow(const OFX::Matrix3x3& H,
                         int y,
                         const OfxRectI& rod,
                         bool hasFormat,
                         const OfxRectI& format,
                         OfxsFilterRowsCross* cross)
{
    OfxRectI box = {0, 0, 0, 0};
    const bool boxed = ofxsFilterRowsReferenceBox(H, rod, &box);

    return ofxsFilterRowsCrossOfRow(H, y, rod, hasFormat, format, boxed ? &box : nullptr, cross);
}

// Rows (compat) with Black Outside: whether the taps along the output rows repeat the edge pixels of the source instead
// of black, as the reference does where a step along the output row is one source pixel along x (measured on sub-pixel
// translations of a card along x, y and both, and on a skew: beyond the source, its edge column repeated along x, black
// along y; not on scales by 0.9 and 1.2 or a rotation by 5 degrees). H (output to source, in pixels, up to its scale) is
// affine with H(0,0) = H(2,2), its rows follow the source rows (|H(1,0)| <= |H(0,0)|, as measured: one step along the
// output row is one source pixel along x, and Rows filters along x first), and it is not a translation by whole pixels (a copy, black beyond the
// source). Within 1e-9: H is computed (from four pins, through the pixel aspect ratio), and a translation by four pins
// renders as the Transform's.
inline bool
ofxsFilterRowsRepeatsEdge(const OFX::Matrix3x3& H)
{
    const double z = H(2,2);
    if ( !(z != 0.) ) {
        return false;
    }
    const auto at = [&](int i, int j) {
        return H(i, j) / z;
    };
    const auto is = [](double v, double to) {
        return std::abs(v - to) <= 1e-9;
    };
    const bool copy = is(at(0, 1), 0.) && is(at(1, 0), 0.) && is(at(1, 1), 1.) && is( at(0, 2), std::round( at(0, 2) ) ) &&
                      is( at(1, 2), std::round( at(1, 2) ) );

    return is(at(2, 0), 0.) && is(at(2, 1), 0.) && is(at(0, 0), 1.) && !( std::abs( at(1, 0) ) > 1. ) && !copy;
}

// ofxsFilterInterpolate2DPrefilter() for a filter and Clamp known at run time: the per-pixel fallback of
// OfxsFilterPrefilterSeparable, which is not templated on the filter. clamp applies only to the filters that
// ofxsFilterUsesClamp lists, as in ofxsFilterDispatch, which instantiates Clamp for those only: for the others
// it is ignored (their weights are not negative, so the result is within the taps' range, up to rounding). The
// output is 0 for a filter outside FilterEnum.
template <class PIX, int nComponents>
void
ofxsFilterInterpolate2DPrefilterOf(FilterEnum filter,
                                   bool clamp,
                                   double fx,
                                   double fy,
                                   double Jxx,
                                   double Jxy,
                                   double Jyx,
                                   double Jyy,
                                   const OFX::Image *srcImg,
                                   bool blackOutside,
                                   float *tmpPix,
                                   FilterClampEnum clampMode = FilterClampEnum::eFilterClampSourceRange)
{
    if ( !ofxsFilterDispatch<eFilterSetSinc>(filter, clamp, [&](auto f, auto c) {
        ofxsFilterInterpolate2DPrefilter<PIX, nComponents, decltype(f)::value, decltype(c)::value>(fx, fy, Jxx, Jxy, Jyx, Jyy, srcImg, blackOutside, tmpPix,
                                                                                                   clampMode);
    }) ) {
        std::fill(tmpPix, tmpPix + nComponents, 0.f);
    }
}

// The source position (fx, fy) of the centre of the output pixel (x, y) for the inverse transform H (in pixel
// coordinates, from the output to the source), and its homogeneous coordinates t, without the derivatives
// (ofxsFilterTransformPixel, which computes them from t): false where the point is at infinity or behind the camera
// (z <= 0).
inline bool
ofxsFilterTransformCentre(const OFX::Matrix3x3& H,
                          int x,
                          int y,
                          double* fx,
                          double* fy,
                          OFX::Point3D* t)
{
    // the coordinates of the center of the pixel
    *t = H * OFX::Point3D( (double)x + 0.5, (double)y + 0.5, 1. );
    if (t->z <= 0.) {
        return false;
    }
    *fx = t->x / t->z;
    *fy = t->y / t->z;

    return true;
}

// The source position (fx, fy) of the centre of the output pixel (x, y) for the inverse transform H (in
// pixel coordinates, from the output to the source), and the derivatives J = (dfx/dx, dfx/dy, dfy/dx,
// dfy/dy) that ofxsFilterInterpolate2DPrefilter() and ofxsFilterInterpolate2DSuper() take, as
// Transform3x3Processor renders: false where the point is at infinity or behind the camera (z <= 0; a
// NaN z is not, and gives NaN coordinates), with J then 0. The
// derivatives of fx are 0 where fx is outside bounds in x, those of fy where fy is outside in y, and with
// blackOutside all of them where either is outside (the exact RoD of Transform3x3Plugin relies on this: no
// derivative, so no prefilter widening). zz underflows to 0 for 0 < z < ~1.6e-162 (~1.5e-154 with
// flush-to-zero): no derivative then (plain interpolation), instead of a division by 0.
inline bool
ofxsFilterTransformPixel(const OFX::Matrix3x3& H,
                         int x,
                         int y,
                         const OfxRectI& bounds,
                         bool blackOutside,
                         double* fx,
                         double* fy,
                         double J[4])
{
    OFX::Point3D t;
    if ( !ofxsFilterTransformCentre(H, x, y, fx, fy, &t) ) {
        J[0] = J[1] = J[2] = J[3] = 0.;

        return false;
    }
    bool xinside = (bounds.x1 <= *fx + 0.5 && *fx - 0.5 < bounds.x2);
    bool yinside = (bounds.y1 <= *fy + 0.5 && *fy - 0.5 < bounds.y2);
    if ( blackOutside && !(xinside && yinside) ) {
        xinside = yinside = false;
    }
    const bool derivable = (t.z * t.z != 0.);
    ofxsFilterHomographyJacobian(H, t, J);
    if (!xinside || !derivable) {
        J[0] = J[1] = 0.;
    }
    if (!yinside || !derivable) {
        J[2] = J[3] = 0.;
    }

    return true;
}

// True if the inverse transform H only scales and translates along the axes: then fx depends on x only and
// fy on y only, bit for bit (the other terms are 0).
inline bool
ofxsFilterIsAxisAligned(const OFX::Matrix3x3& H)
{
    return (H(0,1) == 0.) && (H(1,0) == 0.) && !ofxsFilterHasPerspective(H);
}

// True if the inverse transform H swaps the axes, then scales and translates (a rotation by 90 or 270
// degrees, with or without flips): then fx depends on y only and fy on x only, bit for bit.
inline bool
ofxsFilterIsAxisSwapped(const OFX::Matrix3x3& H)
{
    return (H(0,0) == 0.) && (H(1,1) == 0.) && !ofxsFilterHasPerspective(H);
}

// True if the inverse transform H is affine (finite, its last row (0, 0, z), z > 0): then the derivatives
// are the same at every pixel.
inline bool
ofxsFilterIsAffine(const OFX::Matrix3x3& H)
{
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            if ( !std::isfinite( H(i, j) ) ) {
                return false;
            }
        }
    }

    return !ofxsFilterHasPerspective(H) && (H(2,2) > 0.);
}

// True if OfxsFilterPrefilterSeparable renders the transform H: it is axis-aligned or swaps the axes.
inline bool
ofxsFilterPrefilterIsSeparable(const OFX::Matrix3x3& H)
{
    return ofxsFilterIsAxisAligned(H) || ofxsFilterIsAxisSwapped(H);
}

// Feline (Fast Elliptical Lines, McCormack, Perry, Farkas and Jouppi, SIGGRAPH 1999), Downscale Filtering's
// Feline (#292): where the transform scales the image down, the chosen filter interpolates the source filtered
// by Gaussians along the footprint, which approximate the elliptical Gaussian (EWA) of the footprint's
// prefilter, c^2 max(J J^T - I, 0), by Feline's probes along its major axis, laid out on the footprint's total
// size, reconstruction included. Where it doesn't scale down (both singular values of J at most 1), this is
// the chosen filter. See doc/filtering.md for the definition, its deviations from the paper and the
// measurements.
constexpr int kOfxsFilterFelineMaxProbes = 16;

// The standard deviation c of the output pixel's prefilter, the Gaussian of radius 1 exp(-2 x^2) - exp(-2)
// on |x| < 1 of EWA and Feline
constexpr double kOfxsFilterFelineGaussianSigma = 0.39055;

// The spread of the filter's interpolation, sigma_recon, in units of c (the radius of an equivalent Gaussian
// of radius 1 scaled): sigma_recon is the fit of exp(-2 pi^2 sigma^2 f^2) to its transfer function averaged
// over sub-pixel phases, on [0, 0.5] cycles per pixel (doc/filtering.md). It sizes Feline's probes: the
// footprint's total size includes it, so that the probes are not more, nor closer, than the reconstruction
// needs.
constexpr double
ofxsFilterFelineRecon(FilterEnum filter)
{
    // every FilterEnum, and no default, so that the compiler flags a filter appended to FilterEnum (-Wswitch)
    double s = 0.298; // (set below for every filter)
    switch (filter) {
    case eFilterImpulse: s = 0.298; break;
    case eFilterBox: s = 0.298; break;
    case eFilterBilinear: s = 0.420; break;
    case eFilterCubic: s = 0.374; break;
    case eFilterKeys: s = 0.325; break;
    case eFilterSimon: s = 0.301; break;
    case eFilterRifman: s = 0.277; break;
    case eFilterMitchell: s = 0.409; break;
    case eFilterParzen: s = 0.591; break;
    case eFilterNotch: s = 0.759; break;
    case eFilterLanczos4: s = 0.321; break;
    case eFilterLanczos6: s = 0.266; break;
    case eFilterSinc4: s = 0.149; break;
    }

    return s / kOfxsFilterFelineGaussianSigma;
}

// The discrete Gaussian of variance v: the Gaussian sampled at the integers, q^(n^2) for the taps -N..N,
// N = ceil(4 sqrt(v)) (at most kMaxN), normalised, with q = exp(-1 / (2 s^2)) chosen so that its variance, over
// those taps, is v. Its transfer function is the continuous Gaussian's of standard deviation s, periodised: from
// v = 1/2 on (downscales of about 1/2 and beyond), close to the continuous Gaussian of variance v up to about 1/3
// cycle per pixel, and weaker near the source's Nyquist frequency, where its periodic copy overlaps it. Lindeberg's
// discrete Gaussian exp(-v) I_n(v), which Feline used before, has the transfer function exp(-v (1 - cos(2 pi f))),
// much weaker at those frequencies (at 1/3 cycle per pixel and v = 1.2, the variance of a downscale by 3: 0.16
// against 0.07), which let the star's moire through at downscales of about 1/2.5 to 1/4 (#458).
// The identity at v = 0; for v <= 1/16 (N = 1), the three taps (v / 2, 1 - v, v / 2), of variance v.
struct OfxsFilterFelineGauss
{
    static constexpr int kMaxN = 26; // ceil(4 c sqrt(16^2 - 1)) = 25 (the largest variance, at the cap), plus one
    int N;
    double k[2 * kMaxN + 1]; // k[N + n] for the offset n
};

// The sum of q^(n^2) for |n| <= N (s0), and its moments sum n^2 q^(n^2) (s2) and sum n^4 q^(n^2) (s4), q = exp(t),
// with q^(n^2) by the recurrence q^((n+1)^2) = q^(n^2) q^(2 n + 1); with k, the terms q^(n^2) into k[N + n], k[N - n]
inline void
ofxsFilterFelineGaussMoments(int N,
                             double t,
                             double* s0,
                             double* s2,
                             double* s4,
                             double* k = nullptr)
{
    const double q = std::exp(t);
    const double q2 = q * q;
    double w = 1.; // q^(n^2)
    double step = q; // q^(2 n + 1)
    double a = 1., b = 0., c = 0.;
    if (k) {
        k[N] = 1.;
    }
    for (int n = 1; n <= N; ++n) {
        w *= step;
        step *= q2;
        const double n2 = (double)n * n;
        a += 2. * w;
        b += 2. * n2 * w;
        c += 2. * n2 * n2 * w;
        if (k) {
            k[N + n] = w;
            k[N - n] = w;
        }
    }
    *s0 = a;
    *s2 = b;
    *s4 = c;
}

inline void
ofxsFilterFelineGaussCompute(double v,
                             OfxsFilterFelineGauss* g)
{
    if ( !(v > 0.) ) {
        g->N = 0;
        g->k[0] = 1.;

        return;
    }
    const int N = (std::min)( (int)std::ceil( 4. * std::sqrt(v) ), (int)OfxsFilterFelineGauss::kMaxN );
    g->N = N;
    if (N == 1) {
        // v <= 1/16: the taps (v / 2, 1 - v, v / 2), of variance v
        g->k[0] = 0.5 * v;
        g->k[1] = 1. - v;
        g->k[2] = 0.5 * v;

        return;
    }
    // Newton's method on t = log q for the variance m(t) = s2 / s0, which increases with t, of derivative
    // s4 / s0 - m^2 (the variance of n^2), kept within a bracket: t = -1 / v (the Gaussian of variance v / 2,
    // whose sampled and truncated variance is below v / 2) and t = 0 (the uniform weights, of variance
    // N (N + 1) / 3 > v, as N >= 4 sqrt(v) >= 2). It starts at t = -1 / (2 v), the Gaussian of variance v, which
    // its sampling and truncation bring just below v; with five taps (N = 2, 1/16 < v <= 1/4), where sampling
    // takes most of the variance away, at the three taps' root log(v / (2 (1 - v))) instead, which the taps at
    // +-2 bring just above v (also the bracket's upper end). It stops within 1e-14 of v, above the rounding of m:
    // 3.75 evaluations on average, 5 at most, over 40000 variances from 1/16 to 40.
    double lo = -1. / v;
    double hi = 0.;
    double t = -0.5 / v;
    if (N == 2) {
        t = hi = std::log( v / ( 2. * (1. - v) ) );
    }
    double s0 = 1., s2 = 0., s4 = 0.;
    for (int it = 0; it < 64; ++it) {
        ofxsFilterFelineGaussMoments(N, t, &s0, &s2, &s4, g->k);
        const double m = s2 / s0;
        const double e = m - v;
        if ( !(std::abs(e) > 1e-14 * v) ) {
            break;
        }
        if (e < 0.) {
            lo = t;
        } else {
            hi = t;
        }
        double next = t - e / (s4 / s0 - m * m);
        if ( !(next > lo && next < hi) ) {
            next = 0.5 * (lo + hi);
        }
        if (next == t) {
            break;
        }
        t = next;
    }
    const double inv = 1. / s0;
    for (int i = 0; i <= 2 * N; ++i) {
        g->k[i] *= inv;
    }
}

// The last Gaussian computed, kept by its caller (per row, per render, per object): an affine transform has the
// same variance at every pixel. Not in thread-local storage, which would make every module that renders Feline
// unloadable on macOS (#263).
struct OfxsFilterFelineGaussCache
{
    double v = -1.;
    OfxsFilterFelineGauss g;
};

// The discrete Gaussian of variance v (ofxsFilterFelineGaussCompute): the one in cache if it has it, else computed
// into cache (and kept there), or into g if cache is NULL. Returns where it is, in cache or g, without copying it.
inline const OfxsFilterFelineGauss&
ofxsFilterFelineGauss(double v,
                      OfxsFilterFelineGaussCache* cache,
                      OfxsFilterFelineGauss* g)
{
    if (!cache) {
        ofxsFilterFelineGaussCompute(v, g);

        return *g;
    }
    if (v != cache->v) {
        ofxsFilterFelineGaussCompute(v, &cache->g);
        cache->v = v;
    }

    return cache->g;
}

// The probes of a footprint of prefilter radii R1 >= R2 >= 0 (in units of the Gaussian of radius 1: R =
// sqrt(max(s^2 - 1, 0)) for the singular value s), for a filter of reconstruction rho (ofxsFilterFelineRecon):
// their positions t on the major axis, their weights w (normalised), and the variance of each probe's
// Gaussian. The paper's rule on the footprint's total radii T = sqrt(R^2 + rho^2): the probes are T2 apart on
// a line of length 2 (T1 - T2), weighted exp(-2 d^2), d the distance from the sample relative to T1; there are
// 2 T1 / T2 - 1 of them, at most kOfxsFilterFelineMaxProbes, beyond which the spacing T2 is widened to
// 2 T1 / (cap + 1). Each probe is the interpolation (of total radius rho) of a Gaussian of radius
// sqrt(max(T2^2 - rho^2, R2^2)): R2, or the widening beyond what the reconstruction covers. Unlike the paper,
// the count is continuous: the probes are at the multiples k T2, |k T2| <= T1 - T2, and the count's
// fractional part weighs the two beyond.
struct OfxsFilterFelineLine
{
    static constexpr int kMax = kOfxsFilterFelineMaxProbes + 1; // the cap, and two fractional ends
    double variance; // of each probe's Gaussian
    int n;
    double t[kMax];
    double w[kMax];
};

inline void
ofxsFilterFelineLine(double R1,
                     double R2,
                     double rho,
                     OfxsFilterFelineLine* line)
{
    if ( !(R1 > 0.) ) {
        line->variance = 0.;
        line->n = 1;
        line->t[0] = 0.;
        line->w[0] = 1.;

        return;
    }
    const double T1 = std::sqrt(R1 * R1 + rho * rho);
    const double Dr = std::sqrt(R2 * R2 + rho * rho); // T2
    const double Dc = 2. * T1 / (kOfxsFilterFelineMaxProbes + 1); // the spacing at the cap
    const double D = (std::max)(Dr, Dc);
    // R2^2 itself where D is T2, not T2^2 - rho^2, whose rounding gives a footprint of R2 = 0 (a minor axis not scaled
    // down) a Gaussian of variance about 1e-17, whose taps read the infinities and NaNs next to its probes
    const double r2 = (Dr < Dc) ? (std::max)(Dc * Dc - rho * rho, R2 * R2) : R2 * R2;
    line->variance = kOfxsFilterFelineGaussianSigma * kOfxsFilterFelineGaussianSigma * r2;
    const double count = (std::max)(2. * T1 / D - 1., 1.);
    // the probes k = -m..m, and the fraction f of the two at +-(m + 1)
    const int m = (int)std::floor( (count - 1.) / 2. );
    const double f = (count - (2 * m + 1)) / 2.;
    const int M = (f > 0.) ? m + 1 : m;
    // exp(-2 (k D / T1)^2) = q^(k^2), q = exp(-2 (D / T1)^2): by recurrence from k = 0
    double wk[kOfxsFilterFelineMaxProbes / 2 + 2];
    {
        const double q = std::exp(-2. * (D / T1) * (D / T1));
        double w = 1.;
        double step = q; // q^(2 k + 1)
        for (int k = 0; k <= M; ++k) {
            wk[k] = w;
            w *= step;
            step *= q * q;
        }
    }
    line->n = 0;
    double sum = 0.;
    for (int k = -M; k <= M; ++k) {
        double w = wk[k < 0 ? -k : k];
        if ( (M > m) && ( (k == -M) || (k == M) ) ) {
            w *= f;
        }
        line->t[line->n] = k * D;
        line->w[line->n] = w;
        sum += w;
        ++line->n;
    }
    for (int k = 0; k < line->n; ++k) {
        line->w[k] /= sum;
    }
}

// A source coordinate of Feline's probes, clamped to +-2^30: so far beyond any image's bounds, it renders the same
// (the edge pixels, or black), and the pixel offsets of its taps stay in the int range (ES.103)
inline double
ofxsFilterFelineCoordinate(double p)
{
    constexpr double kFar = 1073741824.; // 2^30

    return (std::max)( -kFar, (std::min)(p, kFar) );
}

// The weights of the chosen filter's interpolation at the coordinate p along one axis: the taps i1 .. i1 + 2 R
// - 1 (R the filter's radius), ofxsFilterKernel at their distances, normalised
inline int
ofxsFilterFelineInterpTaps(FilterEnum filter,
                           double p,
                           double* w)
{
    const int R = ofxsFilterRadius(filter);
    const int c = ofxsFloorToPixel(p - 0.5);
    const int i1 = c - R + 1;
    // the sinc-based filters' weights, already normalised, from one sine and cosine (ofxsFilterSincWeights)
    const double d = (std::max)( 0., (std::min)(p - 0.5 - c, 1.) );
    switch (filter) {
    case eFilterLanczos4:
        ofxsFilterSincWeights<eFilterLanczos4>(d, w);

        return i1;
    case eFilterLanczos6:
        ofxsFilterSincWeights<eFilterLanczos6>(d, w);

        return i1;
    case eFilterSinc4:
        ofxsFilterSincWeights<eFilterSinc4>(d, w);

        return i1;
    default:
        break;
    }
    double s = 0.;
    for (int k = 0; k < 2 * R; ++k) {
        w[k] = ofxsFilterKernel(filter, i1 + k + 0.5 - p);
        s += w[k];
    }
    for (int k = 0; k < 2 * R; ++k) {
        w[k] /= s;
    }

    return i1;
}

// The taps along one axis, at the source coordinate f, of the probes at f + t[k] (the line's, or one probe at
// t = 0): sum_k w[k] (the chosen filter's interpolation at f + t[k] of the source filtered by the Gaussian g).
// False if there is no tap.
inline bool
ofxsFilterFelineTaps(FilterEnum filter,
                     double f,
                     const OfxsFilterFelineLine& line,
                     const OfxsFilterFelineGauss& g,
                     bool blackOutside,
                     int b1,
                     int b2,
                     int r1,
                     int r2,
                     OfxsFilterPrefilterTaps* taps)
{
    f = ofxsFilterFelineCoordinate(f);
    const int R = ofxsFilterRadius(filter);
    const int N = g.N;
    const int i1 = ofxsFloorToPixel(f + line.t[0] - 0.5) - R + 1 - N;
    const int n = (std::min)(ofxsFloorToPixel(f + line.t[line.n - 1] - 0.5) + R + N - i1 + 1, OfxsFilterPrefilterTaps::capacity);
    if (n <= 0) {
        return false;
    }
    for (int i = 0; i < n; ++i) {
        taps->k[i] = 0.;
    }
    double w[2 * 3];
    for (int k = 0; k < line.n; ++k) {
        const int j1 = ofxsFilterFelineInterpTaps(filter, f + line.t[k], w);
        for (int j = 0; j < 2 * R; ++j) {
            const double wj = line.w[k] * w[j];
            const int o = j1 + j - N - i1; // the first tap of the Gaussian around the interpolation's tap
            for (int m = 0; m <= 2 * N; ++m) {
                if ( (o + m >= 0) && (o + m < n) ) {
                    taps->k[o + m] += wj * g.k[m];
                }
            }
        }
    }
    taps->first = i1;
    taps->n = n;
    taps->black = false;
    for (int i = 0; i < n; ++i) {
        taps->index[i] = ofxsFilterPrefilterTapIndex(i1 + i, blackOutside, b1, b2, r1, r2);
        taps->black |= (taps->index[i] < 0);
    }

    return true;
}

// The prefilter radius sqrt(max(s^2 - 1, 0)) of an axis of singular value (or, for an aligned footprint,
// prefilter width) s, capped at Feline's cap (kOfxsFilterFelineMaxWidth)
inline double
ofxsFilterFelineRadius(double s)
{
    const double w = (std::min)(s, kOfxsFilterFelineMaxWidth);

    return (w > 1.) ? std::sqrt(w * w - 1.) : 0.;
}

// The taps along one source axis of an aligned footprint (the rows of J orthogonal), at the source coordinate
// f, w the prefilter width of this axis and wOther that of the other: the probes along this axis if it is the
// major one, else the single probe at f, both with the Gaussian of the probes (from cache, see
// ofxsFilterFelineGauss)
inline bool
ofxsFilterFelineAxisTaps(FilterEnum filter,
                         double f,
                         double w,
                         double wOther,
                         bool blackOutside,
                         int b1,
                         int b2,
                         int r1,
                         int r2,
                         OfxsFilterPrefilterTaps* taps,
                         OfxsFilterFelineGaussCache* cache)
{
    OfxsFilterFelineLine line;
    ofxsFilterFelineLine( ofxsFilterFelineRadius( (std::max)(w, wOther) ), ofxsFilterFelineRadius( (std::min)(w, wOther) ),
                          ofxsFilterFelineRecon(filter), &line );
    OfxsFilterFelineGauss own;
    const OfxsFilterFelineGauss& g = ofxsFilterFelineGauss(line.variance, cache, &own);
    if ( !(w > wOther) ) {
        line.n = 1;
        line.t[0] = 0.;
        line.w[0] = 1.;
    }

    return ofxsFilterFelineTaps(filter, f, line, g, blackOutside, b1, b2, r1, r2, taps);
}

// J J^T, [[a, b], [b, c]], whose eigenvalues m + d and m - d are the squares of the singular values of J
struct OfxsFilterFelineNorm
{
    double a, b, c, m, d;
};

inline OfxsFilterFelineNorm
ofxsFilterFelineNorm(double Jxx,
                     double Jxy,
                     double Jyx,
                     double Jyy)
{
    OfxsFilterFelineNorm n;
    n.a = Jxx * Jxx + Jxy * Jxy;
    n.b = Jxx * Jyx + Jxy * Jyy;
    n.c = Jyx * Jyx + Jyy * Jyy;
    n.m = 0.5 * (n.a + n.c);
    n.d = std::sqrt(0.25 * (n.a - n.c) * (n.a - n.c) + n.b * n.b);

    return n;
}

// Whether Feline scales down for the derivatives of norm n: a singular value of J is above 1, with the tolerance of
// ofxsFilterWidthScalesDown (squared here), so that a rounded rotation at scale 1 renders as an exact one
inline bool
ofxsFilterFelineScalesDown(const OfxsFilterFelineNorm& n)
{
    return n.m + n.d > (1. + kOfxsFilterScalesDownTolerance) * (1. + kOfxsFilterScalesDownTolerance);
}

// Feline's footprint for the derivatives J, where it scales down (false otherwise: both singular values of J at
// most 1, with the tolerance of ofxsFilterWidthScalesDown): its line of probes along the major axis (ux, uy), from
// the radii of the singular values (ofxsFilterFelineLine). Aligned (the rows of J orthogonal, to 1e-12 of their
// norms): the singular values are the norms of the rows, and the major axis is an axis.
struct OfxsFilterFelineFootprint
{
    bool aligned;
    double ux, uy;
    OfxsFilterFelineLine line;
};

inline bool
ofxsFilterFelineFootprint(FilterEnum filter,
                          double Jxx,
                          double Jxy,
                          double Jyx,
                          double Jyy,
                          OfxsFilterFelineFootprint* fp)
{
    const OfxsFilterFelineNorm norm = ofxsFilterFelineNorm(Jxx, Jxy, Jyx, Jyy);
    if ( !ofxsFilterFelineScalesDown(norm) ) {
        return false;
    }
    const double a = norm.a, b = norm.b, c = norm.c, m = norm.m, d = norm.d;
    double R1, R2;
    fp->aligned = std::abs(b) <= 1e-12 * (a + c);
    if (fp->aligned) {
        const double wx = ofxsFilterPrefilterWidth(Jxx, Jxy);
        const double wy = ofxsFilterPrefilterWidth(Jyx, Jyy);
        R1 = ofxsFilterFelineRadius( (std::max)(wx, wy) );
        R2 = ofxsFilterFelineRadius( (std::min)(wx, wy) );
        fp->ux = (wx > wy) ? 1. : 0.;
        fp->uy = (wx > wy) ? 0. : 1.;
    } else {
        R1 = ofxsFilterFelineRadius( std::sqrt(m + d) );
        R2 = ofxsFilterFelineRadius( std::sqrt( (std::max)(m - d, 0.) ) );
        // the major axis: the eigenvector of J J^T for its larger eigenvalue m + d, (b, m + d - a) or
        // (m + d - c, b), whichever is longer (b != 0 here)
        const double l = m + d;
        const double x1 = b, y1 = l - a;
        const double x2 = l - c, y2 = b;
        const double n1 = x1 * x1 + y1 * y1, n2 = x2 * x2 + y2 * y2;
        const double inv = 1. / std::sqrt( (std::max)(n1, n2) );
        fp->ux = (n1 >= n2 ? x1 : x2) * inv;
        fp->uy = (n1 >= n2 ? y1 : y2) * inv;
    }
    ofxsFilterFelineLine(R1, R2, ofxsFilterFelineRecon(filter), &fp->line);

    return true;
}

// The chosen filter's interpolation, of radius R and weights wx, wy (ofxsFilterFelineInterpTaps), of its taps
// in F, whose tap (i, j) is F[(j * stride + i) * nComponents], into v; with clamp, as ofxsFilterInterpolate2D
// clamps (each row of its taps to its two nearest values, then the column to its two nearest rows). With keepNaN
// (eFilterClampNegative's Deringing), a NaN result is not clamped and stays NaN, as ofxsFilterClampVal keeps it;
// without (eFilterClampSourceRange), the clamp gives a NaN the smaller of the two values. A is the type of the sums
// (double, or OfxsFilterLimit for their limits); nan, if given, is set where a sum was NaN before its clamp.
template <class T, int nComponents, class A = double>
void
ofxsFilterFelineInterpolate(int R,
                            const double* wx,
                            const double* wy,
                            bool clamp,
                            const T* F,
                            int stride,
                            A* v,
                            bool keepNaN = false,
                            bool* nan = nullptr)
{
    // with clamp, which may turn a NaN into a number, the rows are tested before it (keepNaN included: a branch on it
    // costs more than the test); without, a NaN reaches v, which the caller tests
    const bool hides = clamp;
    bool anyNaN = false; // in a register, not through nan
    for (int ch = 0; ch < nComponents; ++ch) {
        A rows[2 * 3];
        for (int j = 0; j < 2 * R; ++j) {
            const T* fr = &F[(size_t)j * stride * nComponents + ch];
            A I = 0.;
            for (int i = 0; i < 2 * R; ++i) {
                I += wx[i] * ofxsFilterAcc<A>(fr[i * nComponents]);
            }
            if (hides) {
                anyNaN |= ofxsFilterIsNaN(I);
            }
            if ( clamp && !( keepNaN && ofxsFilterIsNaN(I) ) ) {
                const A f0 = ofxsFilterAcc<A>(fr[(R - 1) * nComponents]), f1 = ofxsFilterAcc<A>(fr[R * nComponents]);
                I = (std::max)( (std::min)(f0, f1), (std::min)( I, (std::max)(f0, f1) ) );
            }
            rows[j] = ofxsFilterPassLimit(I); // on limits, each row its limit, as ofxsFilterLinearCubic2D takes it
        }
        A I = 0.;
        for (int j = 0; j < 2 * R; ++j) {
            I += wy[j] * rows[j];
        }
        if (hides) {
            anyNaN |= ofxsFilterIsNaN(I);
        }
        if ( clamp && !( keepNaN && ofxsFilterIsNaN(I) ) ) {
            I = (std::max)( (std::min)(rows[R - 1], rows[R]), (std::min)( I, (std::max)(rows[R - 1], rows[R]) ) );
        }
        v[ch] = I;
    }
    if (nan) {
        *nan |= anyNaN;
    }
}

// Feline's probe at (px, py) with Clamp: the chosen filter's interpolation, clamped, of the source filtered by
// the Gaussian g, into v. The filtered source F is computed on the 2R x 2R taps of the interpolation, in two
// passes (rows, then columns), the source pixels as Feline's taps read them (ofxsFilterPrefilterTapIndex). False if no
// source row is read. keepNaN, A and nan: see ofxsFilterFelineInterpolate.
template <class PIX, int nComponents, FilterEnum filter, class A = double>
bool
ofxsFilterFelineProbeClamped(double px,
                             double py,
                             const OfxsFilterFelineGauss& g,
                             const OFX::Image* srcImg,
                             bool blackOutside,
                             A* v,
                             bool keepNaN = false,
                             bool* nan = nullptr)
{
    const OfxRectI& b = srcImg->getBounds();
    const OfxRectI& rod = srcImg->getRegionOfDefinition();
    const int R = ofxsFilterRadius(filter);
    const int N = g.N;
    double wx[2 * 3];
    double wy[2 * 3];
    const int x1 = ofxsFilterFelineInterpTaps(filter, ofxsFilterFelineCoordinate(px), wx);
    const int y1 = ofxsFilterFelineInterpTaps(filter, ofxsFilterFelineCoordinate(py), wy);
    const int n = 2 * R;
    const char* data = (const char*)srcImg->getPixelData();
    const std::ptrdiff_t rowBytes = srcImg->getRowBytes();
    int cols[2 * 3 + 2 * OfxsFilterFelineGauss::kMaxN];
    for (int i = 0; i < n + 2 * N; ++i) {
        cols[i] = ofxsFilterPrefilterTapIndex(x1 - N + i, blackOutside, b.x1, b.x2, rod.x1, rod.x2);
    }
    // H(i, j) = sum_m g(m) S(x1 + i - N + m, y1 + j - N), then F(i, j) = sum_l g(l) H(i, j + l)
    A H[(2 * 3 + 2 * OfxsFilterFelineGauss::kMaxN) * 2 * 3 * nComponents];
    bool rowIn[2 * 3 + 2 * OfxsFilterFelineGauss::kMaxN];
    bool any = false;
    for (int j = 0; j < n + 2 * N; ++j) {
        const int row = ofxsFilterPrefilterTapIndex(y1 - N + j, blackOutside, b.y1, b.y2, rod.y1, rod.y2);
        rowIn[j] = (row >= 0);
        if (row < 0) {
            continue;
        }
        any = true;
        const PIX* p = (const PIX*)(data + (std::ptrdiff_t)row * rowBytes);
        for (int i = 0; i < n; ++i) {
            A* h = &H[( (size_t)j * n + i ) * nComponents];
            for (int ch = 0; ch < nComponents; ++ch) {
                h[ch] = 0.;
            }
            for (int m = 0; m <= 2 * N; ++m) {
                const int c = cols[i + m];
                if (c < 0) {
                    continue;
                }
                for (int ch = 0; ch < nComponents; ++ch) {
                    h[ch] += g.k[m] * ofxsFilterAcc<A>(p[(size_t)c * nComponents + ch]);
                }
            }
            for (int ch = 0; ch < nComponents; ++ch) {
                h[ch] = ofxsFilterPassLimit(h[ch]); // each pass its limit, as OfxsFilterFelineLazy stores it
            }
        }
    }
    if (!any) {
        return false;
    }
    A F[2 * 3 * 2 * 3 * nComponents];
    bool anyNaN = false; // in a register, not through nan
    for (int j = 0; j < n; ++j) {
        for (int i = 0; i < n * nComponents; ++i) {
            A s = 0.;
            for (int l = 0; l <= 2 * N; ++l) {
                if (rowIn[j + l]) {
                    s += g.k[l] * H[(size_t)(j + l) * n * nComponents + i];
                }
            }
            F[(size_t)j * n * nComponents + i] = ofxsFilterPassLimit(s);
            anyNaN |= ofxsFilterIsNaN(s);
        }
    }
    if (nan) {
        *nan |= anyNaN;
    }
    ofxsFilterFelineInterpolate<A, nComponents, A>(R, wx, wy, true, F, n, v, keepNaN, nan);

    return true;
}

// The taps of a footprint's probes (ofxsFilterFelineFootprint) along one source axis: probe k reads the n = 2 R + 2 N
// pixels from first[k] with the weights k[k], the chosen filter's interpolation at its coordinate merged with the
// Gaussian (ofxsFilterFelineTaps for one probe)
struct OfxsFilterFelineProbeTaps
{
    static constexpr int kMaxTaps = 2 * ofxsFilterSincRadius(eFilterLanczos6) + 2 * OfxsFilterFelineGauss::kMaxN;
    int n;
    int first[OfxsFilterFelineLine::kMax];
    double k[OfxsFilterFelineLine::kMax][kMaxTaps];
};

// The taps of the probes along the axis of the source coordinate f, the probes at f + line.t[k] u
template <FilterEnum filter>
void
ofxsFilterFelineProbeTaps(double f,
                          double u,
                          const OfxsFilterFelineLine& line,
                          const OfxsFilterFelineGauss& g,
                          OfxsFilterFelineProbeTaps* taps)
{
    constexpr int R = ofxsFilterRadius(filter);
    const int N = g.N;
    taps->n = 2 * R + 2 * N;
    for (int p = 0; p < line.n; ++p) {
        double w[2 * ofxsFilterSincRadius(eFilterLanczos6)]; // the largest radius
        taps->first[p] = ofxsFilterFelineInterpTaps(filter, ofxsFilterFelineCoordinate(f + line.t[p] * u), w) - N;
        // k = w * g: k[i] = sum_j w[j] g[i - j], j ascending, as ofxsFilterFelineTaps sums them
        double* k = taps->k[p];
        for (int i = 0; i < taps->n; ++i) {
            double s = 0.;
            for (int j = (std::max)(0, i - 2 * N); j <= (std::min)(2 * R - 1, i); ++j) {
                s += w[j] * g.k[i - j];
            }
            k[i] = s;
        }
    }
}

// The probes of line, with the taps tx and ty (ofxsFilterFelineProbeTaps), summed with their weights on the
// source, into v: each probe sum_j ty[j] sum_i tx[i] S(i, j), the source pixels as Feline's taps read them
// (ofxsFilterPrefilterTapIndex, a black tap a zero sample), looked up once for all the probes, which read
// mostly the same pixels.
template <class PIX, int nComponents, class A = double>
void
ofxsFilterFelineProbesSum(const OfxsFilterFelineLine& line,
                          const OfxsFilterFelineProbeTaps& tx,
                          const OfxsFilterFelineProbeTaps& ty,
                          const OFX::Image* srcImg,
                          bool blackOutside,
                          A* v)
{
    // The probes are within T1 = sqrt(R1^2 + rho^2) of the sample (ofxsFilterFelineLine): R1 <= sqrt(16^2 - 1),
    // the prefilter radius at the cap (ofxsFilterFelineRadius at kOfxsFilterFelineMaxWidth), and rho <= 1.95, the
    // largest reconstruction (Notch's ofxsFilterFelineRecon), so T1 < 16.1 and their first taps are at most
    // 2 T1 + 1 < 2 * 17 apart, plus a probe's taps. A change to those constants must keep the assert below.
    constexpr int kSpan = 2 * 17 + OfxsFilterFelineProbeTaps::kMaxTaps;
    const OfxRectI& b = srcImg->getBounds();
    const OfxRectI& rod = srcImg->getRegionOfDefinition();
    const int n = tx.n;
    int x0 = tx.first[0];
    int x1 = tx.first[0];
    int y0 = ty.first[0];
    int y1 = ty.first[0];
    for (int p = 1; p < line.n; ++p) {
        x0 = (std::min)(x0, tx.first[p]);
        x1 = (std::max)(x1, tx.first[p]);
        y0 = (std::min)(y0, ty.first[p]);
        y1 = (std::max)(y1, ty.first[p]);
    }
    const int W = x1 + n - x0;
    assert(W <= kSpan && y1 + n - y0 <= kSpan);
    int cols[kSpan];
    for (int i = 0; i < W; ++i) {
        cols[i] = ofxsFilterPrefilterTapIndex(x0 + i, blackOutside, b.x1, b.x2, rod.x1, rod.x2) * nComponents;
    }
    const bool inside = (b.x1 <= x0) && (x0 + W <= b.x2); // no column clamped or black
    const char* data = (const char*)srcImg->getPixelData();
    const std::ptrdiff_t rowBytes = srcImg->getRowBytes();
    for (int c = 0; c < nComponents; ++c) {
        v[c] = 0.;
    }
    const PIX* rows[kSpan];
    for (int j = 0; j < y1 + n - y0; ++j) {
        const int row = ofxsFilterPrefilterTapIndex(y0 + j, blackOutside, b.y1, b.y2, rod.y1, rod.y2);
        rows[j] = (row >= 0) ? (const PIX*)(data + (std::ptrdiff_t)row * rowBytes) : NULL;
    }
    for (int p = 0; p < line.n; ++p) {
        const int ox = tx.first[p] - x0;
        const int oy = ty.first[p] - y0;
        const double* kx = tx.k[p];
        const double* ky = ty.k[p];
        A a[nComponents];
        for (int c = 0; c < nComponents; ++c) {
            a[c] = 0.;
        }
        for (int j = 0; j < n; ++j) {
            const PIX* src = rows[oy + j];
            if (!src) {
                continue;
            }
            A s0[nComponents];
            A s1[nComponents];
            for (int c = 0; c < nComponents; ++c) {
                s0[c] = 0.;
                s1[c] = 0.;
            }
            if (inside) {
                const PIX* q = src + cols[ox];
                int i = 0;
                for (; i + 1 < n; i += 2) {
                    for (int c = 0; c < nComponents; ++c) {
                        s0[c] += kx[i] * ofxsFilterAcc<A>(q[i * nComponents + c]);
                        s1[c] += kx[i + 1] * ofxsFilterAcc<A>(q[(i + 1) * nComponents + c]);
                    }
                }
                if (i < n) {
                    for (int c = 0; c < nComponents; ++c) {
                        s0[c] += kx[i] * ofxsFilterAcc<A>(q[i * nComponents + c]);
                    }
                }
            } else {
                for (int i = 0; i < n; ++i) {
                    if (cols[ox + i] >= 0) {
                        for (int c = 0; c < nComponents; ++c) {
                            s0[c] += kx[i] * ofxsFilterAcc<A>(src[cols[ox + i] + c]);
                        }
                    }
                }
            }
            for (int c = 0; c < nComponents; ++c) {
                a[c] += ky[j] * ofxsFilterPassLimit(s0[c] + s1[c]);
            }
        }
        for (int c = 0; c < nComponents; ++c) {
            v[c] += line.w[p] * a[c];
        }
    }
}

// The probes of Feline's footprint fp at (fx, fy) (ofxsFilterInterpolate2DFeline), summed with their weights into
// acc, on sums of type A (double, or OfxsFilterLimit for their limits): with clampProbes, each probe's interpolation
// clamped (ofxsFilterFelineProbeClamped), else all of them at once (ofxsFilterFelineProbesSum). Returns whether a sum
// was NaN (before its clamp).
template <class PIX, int nComponents, FilterEnum filter, class A>
bool
ofxsFilterFelineProbes(double fx,
                       double fy,
                       const OfxsFilterFelineFootprint& fp,
                       const OfxsFilterFelineGauss& g,
                       const OFX::Image *srcImg,
                       bool blackOutside,
                       bool clampProbes,
                       FilterClampEnum clampMode,
                       A* acc)
{
    bool nan = false;
    if (!clampProbes) {
        OfxsFilterFelineProbeTaps tapsX;
        OfxsFilterFelineProbeTaps tapsY;
        ofxsFilterFelineProbeTaps<filter>(fx, fp.ux, fp.line, g, &tapsX);
        ofxsFilterFelineProbeTaps<filter>(fy, fp.uy, fp.line, g, &tapsY);
        ofxsFilterFelineProbesSum<PIX, nComponents, A>(fp.line, tapsX, tapsY, srcImg, blackOutside, acc);
    } else {
        for (int k = 0; k < nComponents; ++k) {
            acc[k] = 0.;
        }
        for (int p = 0; p < fp.line.n; ++p) {
            A v[nComponents];
            if ( ofxsFilterFelineProbeClamped<PIX, nComponents, filter, A>( fx + fp.line.t[p] * fp.ux, fy + fp.line.t[p] * fp.uy, g, srcImg,
                                                                         blackOutside, v, clampMode == FilterClampEnum::eFilterClampNegative, &nan ) ) {
                for (int k = 0; k < nComponents; ++k) {
                    acc[k] += fp.line.w[p] * v[k];
                }
            }
        }
    }

    return nan || ofxsFilterAnyNaN<nComponents>(acc);
}

// ofxsFilterFelineProbes on the limits of the samples (OfxsFilterLimit), into acc
template <class PIX, int nComponents, FilterEnum filter>
NEVER_INLINE
void
ofxsFilterFelineProbesLimit(double fx,
                            double fy,
                            const OfxsFilterFelineFootprint& fp,
                            const OfxsFilterFelineGauss& g,
                            const OFX::Image *srcImg,
                            bool blackOutside,
                            bool clampProbes,
                            FilterClampEnum clampMode,
                            double* acc)
{
    OfxsFilterLimit lim[nComponents];
    ofxsFilterFelineProbes<PIX, nComponents, filter, OfxsFilterLimit>(fx, fy, fp, g, srcImg, blackOutside, clampProbes, clampMode, lim);
    for (int k = 0; k < nComponents; ++k) {
        acc[k] = lim[k].value();
    }
}

// Feline at the source position (fx, fy) with the derivatives J (see ofxsFilterInterpolate2DPrefilter):
// - not scaled down (both singular values of J at most 1), Impulse and Box: the chosen filter's per-pixel
//   prefilter, which then interpolates;
// - an aligned footprint (ofxsFilterFelineFootprint), without Clamp or with a nonnegative kernel: the separable
//   product of the taps along each axis (ofxsFilterFelineAxisTaps), summed as the prefilter
//   (ofxsFilterPrefilterSum), so that OfxsFilterPrefilterSeparable renders it in two passes with the same taps;
// - otherwise the probes of the footprint, summed with their weights: each the chosen filter's interpolation of
//   the source filtered by the probes' Gaussian, its taps along each axis merged with the Gaussian's
//   (ofxsFilterFelineProbeTaps, ofxsFilterFelineProbesSum). With Clamp and a kernel with negative weights, each
//   probe's interpolation clamps, on the filtered source (ofxsFilterFelineProbeClamped). The Gaussian stages have nonnegative weights: they
//   need no Clamp (#304).
// With clampMode eFilterClampNegative (clamp is then Deringing), a probe whose interpolation is NaN stays NaN.
template <class PIX, int nComponents, FilterEnum filter, bool clamp>
void
ofxsFilterInterpolate2DFeline(double fx,
                              double fy,
                              double Jxx,
                              double Jxy,
                              double Jyx,
                              double Jyy,
                              const OFX::Image *srcImg,
                              bool blackOutside,
                              float *tmpPix,
                              OfxsFilterFelineGaussCache* cache = NULL,
                              FilterClampEnum clampMode = FilterClampEnum::eFilterClampSourceRange)
{
    OfxsFilterFelineFootprint fp;
    if ( !ofxsFilterIsKernel(filter) || !srcImg || !srcImg->getPixelData() ||
         !ofxsFilterFelineFootprint(filter, Jxx, Jxy, Jyx, Jyy, &fp) ) {
        ofxsFilterInterpolate2DPrefilter<PIX, nComponents, filter, clamp>(fx, fy, Jxx, Jxy, Jyx, Jyy, srcImg, blackOutside, tmpPix);

        return;
    }
    const bool clampProbes = clamp && ofxsFilterUsesClamp(filter);
    if (fp.aligned && !clampProbes) {
        const OfxRectI& bounds = srcImg->getBounds();
        const OfxRectI& rod = srcImg->getRegionOfDefinition();
        OfxsFilterPrefilterTaps tx;
        OfxsFilterPrefilterTaps ty;
        const double wx = ofxsFilterPrefilterWidth(Jxx, Jxy);
        const double wy = ofxsFilterPrefilterWidth(Jyx, Jyy);
        if ( !ofxsFilterFelineAxisTaps(filter, fx, wx, wy, blackOutside, bounds.x1, bounds.x2, rod.x1, rod.x2, &tx, cache) ||
             !ofxsFilterFelineAxisTaps(filter, fy, wy, wx, blackOutside, bounds.y1, bounds.y2, rod.y1, rod.y2, &ty, cache) ) {
            ofxsFilterInterpolate2DPrefilter<PIX, nComponents, filter, clamp>(fx, fy, Jxx, Jxy, Jyx, Jyy, srcImg, blackOutside, tmpPix);

            return;
        }
        ofxsFilterPrefilterSum<PIX, nComponents, false>(tx, ty, srcImg, tmpPix);

        return;
    }
    OfxsFilterFelineGauss own;
    const OfxsFilterFelineGauss& g = ofxsFilterFelineGauss(fp.line.variance, cache, &own);
    double acc[nComponents];
    const bool nan = ofxsFilterFelineProbes<PIX, nComponents, filter, double>(fx, fy, fp, g, srcImg, blackOutside, clampProbes,
                                                                             clampMode, acc);
    if ( UNLIKELY(nan) ) {
        ofxsFilterFelineProbesLimit<PIX, nComponents, filter>(fx, fy, fp, g, srcImg, blackOutside, clampProbes, clampMode, acc);
    }
    for (int k = 0; k < nComponents; ++k) {
        tmpPix[k] = (float)acc[k];
    }
} // ofxsFilterInterpolate2DFeline

// ofxsFilterInterpolate2DFeline() for a filter and Clamp known at run time (OfxsFilterPrefilterSeparable);
// the output is 0 for a filter outside FilterEnum
template <class PIX, int nComponents>
void
ofxsFilterInterpolate2DFelineOf(FilterEnum filter,
                                bool clamp,
                                double fx,
                                double fy,
                                double Jxx,
                                double Jxy,
                                double Jyx,
                                double Jyy,
                                const OFX::Image *srcImg,
                                bool blackOutside,
                                float *tmpPix,
                                OfxsFilterFelineGaussCache* cache = NULL,
                                FilterClampEnum clampMode = FilterClampEnum::eFilterClampSourceRange)
{
    if ( !ofxsFilterDispatch<eFilterSetSinc>(filter, clamp, [&](auto f, auto c) {
        ofxsFilterInterpolate2DFeline<PIX, nComponents, decltype(f)::value, decltype(c)::value>(fx, fy, Jxx, Jxy, Jyx, Jyy, srcImg, blackOutside, tmpPix, cache,
                                                                                               clampMode);
    }) ) {
        std::fill(tmpPix, tmpPix + nComponents, 0.f);
    }
}

// How far from its source position Feline reads the source, in source pixels, at most, for the filter of
// radius R and reconstruction rho, where the prefilter widths (the norms of the rows of the derivatives, as
// ofxsFilterPrefilterWidthsBound gives them) are at most (wx, wy): the chosen filter's prefilter where the
// image is not scaled down, R wx; else the probes are within T1 = sqrt(R1^2 + rho^2) <= R1 + rho of the
// sample along the major axis, so within wx + rho along x, and each reads the interpolation's R taps around
// it, each the Gaussian's N = ceil(4 c r) taps, the Gaussian's radius r at most the spacing D, at most
// max(sqrt(min(wx, wy)^2 + rho^2), 2 (|w| + rho) / (cap + 1)). The same in y.
inline OfxPointD
ofxsFilterPrefilterFelineReach(FilterEnum filter,
                               double wx,
                               double wy)
{
    const int R = ofxsFilterRadius(filter);
    const double rho = ofxsFilterFelineRecon(filter);
    const double mn = (std::min)(wx, wy);
    const double r = (std::max)( std::sqrt(mn * mn + rho * rho), 2. * (std::sqrt(wx * wx + wy * wy) + rho) / (kOfxsFilterFelineMaxProbes + 1) );
    const double N = std::ceil(4. * kOfxsFilterFelineGaussianSigma * r);
    const OfxPointD reach = {
        (std::max)(R * wx, wx + rho + R + N),
        (std::max)(R * wy, wy + rho + R + N)
    };

    return reach;
}

// The antialiased edge of Supersampling, Exact, Feline and Rows with Black Outside (transform3x3InterpolateRow,
// OfxsFilterPrefilterSeparable, OfxsFilterFelineLazy): the derivatives are kept outside the source, so that the output
// pixels near the image of the source get the widened filter, also where they are outside it, and the edge fades out as
// it fades in. Where the image is scaled down (ofxsFilterScalesDown), those are the output pixels whose footprint grown
// by the reach of the widened filter meets the source RoD (ofxsFilterEdgeReach: R output pixels for Exact, R the
// filter's radius), the others are black, which the widened filter would give them: the whole fade is rendered. Where
// it is not scaled down, those are the output pixels that the image covers (their footprint meets the RoD), and the
// others keep the plain filter, as before the edge (Rows keeps its own, with the derivatives). The footprint of an
// output pixel is the pixel mapped by the derivatives: in the source, a parallelogram of half-extents (|Jxx| + |Jxy|) /
// 2 and (|Jyx| + |Jyy|) / 2 about its source position; with the bounding box of the image grown the same way
// (ofxsFilterEdgeBox), the separating axes of the pixel and of the image, exact for an affine transform
// (ofxsFilterEdgeCovers). The box is rounded outward, and the footprint taken, to just under one output pixel
// (kOfxsFilterEdgeMargin), so that a pixel that only touches the image (an edge on a pixel boundary) is not taken,
// whatever the rounding of the transform.
constexpr double kOfxsFilterEdgeMargin = 0.999999999;

// How far beyond its footprint (see kOfxsFilterEdgeMargin) the filter of Supersampling, Exact, Feline or Rows
// (downscale) reads the source, in source pixels on each axis, where the prefilter widths are w (clamped,
// ofxsFilterPrefilterClampWidth, or a bound of them, ofxsFilterPrefilterWidthsBound): an output pixel whose footprint
// is farther than that outside the source RoD reads only black. Exact: R w - 0.5, R the filter's radius (its taps are
// the pixels whose centre is within R w of the position, ofxsFilterPrefilterTaps), R output pixels where the image is
// scaled down by 1/w. Box: 0, it integrates the source over the footprint (ofxsFilterInterpolate2DSuper); Impulse: 0,
// it reads the pixel under the position. Feline: its reach (ofxsFilterPrefilterFelineReach, for the widths clamped to
// kOfxsFilterFelineMaxWidth) and a pixel, as ofxsFilterInterpolate2DFeline tells. Supersampling: its samples are within
// the footprint, each bilinear (half a pixel beyond its position), the centre one the filter (its support,
// ofxsFilterSupport): the larger of the two. Rows: reach(wx) + reach(wy) - 0.5 on both axes (ofxsFilterRowsReach, for
// the widths clamped to kOfxsFilterRowsMaxWidth): the taps along the row are within the reach of its width of the
// position, and those across it within the reach of their width of the row's line, which the slope (at most 1) shifts
// by up to the reach along the row; each width is at most the norm of its row of J (ofxsFilterInterpolate2DRows, as
// Transform3x3Plugin::getPrefilterRoIExpansion bounds them).
inline OfxPointD
ofxsFilterEdgeReach(FilterEnum filter,
                    FilterDownscaleEnum downscale,
                    const OfxPointD& w)
{
    const int R = ofxsFilterRadius(filter);
    if (R == 0) {
        const OfxPointD none = { 0., 0. };

        return none;
    }
    if ( ofxsFilterDownscaleIsRows(downscale) ) {
        const double r = ofxsFilterRowsReach( filter, ofxsFilterPrefilterClampWidth(w.x, kOfxsFilterRowsMaxWidth) ) +
                         ofxsFilterRowsReach( filter, ofxsFilterPrefilterClampWidth(w.y, kOfxsFilterRowsMaxWidth) ) - 0.5;
        const OfxPointD reach = { r, r };

        return reach;
    }
    if (downscale == eFilterDownscaleSupersampling) {
        const double r = (std::max)(0.5, ofxsFilterSupport(filter));
        const OfxPointD reach = { r, r };

        return reach;
    }
    if (downscale == eFilterDownscaleFeline) {
        // Feline's widths stop at its own cap
        const OfxPointD f = ofxsFilterPrefilterFelineReach( filter, (std::min)(w.x, kOfxsFilterFelineMaxWidth),
                                                            (std::min)(w.y, kOfxsFilterFelineMaxWidth) );
        const OfxPointD reach = { f.x + 1., f.y + 1. };

        return reach;
    }
    const OfxPointD reach = { R * w.x - 0.5, R * w.y - 0.5 };

    return reach;
}

// How far beyond the source RoD, in source pixels on each axis, the source positions of the output pixels that the
// filter of Supersampling, Exact, Feline or Rows (downscale) reaches the RoD from are, where the widths are at most w
// (see ofxsFilterEdgeReach): its reach and the footprint, which is bounded with the pixel by rounding the box outward
// (see ofxsFilterEdgeBox), but for Box, which integrates the bounding box of the footprint in the source
// (ofxsFilterInterpolate2DSuper): its half-extents (|Jxx| + |Jxy|) / 2 and the same in y, at most sqrt(1/2) w. Box's
// grow follows Exact's cap (kOfxsFilterPrefilterMaxWidth, the default of ofxsFilterPrefilterWidthsBound) under every
// downscale, Supersampling, Feline and Rows included; on rotated constant images scaled down to 1/128, the render of
// the RoD then sums to the image's area within 0.01 % (doc/filtering.md).
inline OfxPointD
ofxsFilterEdgeGrow(FilterEnum filter,
                   FilterDownscaleEnum downscale,
                   const OfxPointD& w)
{
    if (filter == eFilterBox) {
        const OfxPointD grow = { std::sqrt(0.5) * w.x, std::sqrt(0.5) * w.y };

        return grow;
    }

    return ofxsFilterEdgeReach(filter, downscale, w);
}

// Whether the inverse transform H (in pixel coordinates) scales the image of the source RoD rod down somewhere, for the
// edge of filter (ofxsFilterEdgeBox): the widths bounded over the image of the source grown by the support
// (ofxsFilterPrefilterWidthsBound) in w, if given. False, and w unset, where ofxsFilterOutputRect is.
inline bool
ofxsFilterEdgeScalesDown(const OFX::Matrix3x3& H,
                         const OfxRectI& rod,
                         FilterEnum filter,
                         OfxPointD* w = NULL)
{
    OfxRectD region = { 0., 0., 0., 0. };
    const OfxPointD support = { ofxsFilterSupport(filter), ofxsFilterSupport(filter) };
    if ( !ofxsFilterOutputRect(H, rod, support, &region) ) {
        return false;
    }
    const OfxPointD b = ofxsFilterPrefilterWidthsBound(H, region);
    if (w) {
        *w = b;
    }

    return ofxsFilterWidthScalesDown(b.x) || ofxsFilterWidthScalesDown(b.y);
}

// The antialiased edge of a render (ofxsFilterEdgeBox), for ofxsFilterEdgeCovers and ofxsFilterEdgeBlack
struct OfxsFilterEdge
{
    OfxRectI box = { 0, 0, 0, 0 }; // the output pixels that may get the filter at the edge
    OfxRectI rod = { 0, 0, 0, 0 }; // the source RoD
    FilterEnum filter = eFilterImpulse;
    FilterDownscaleEnum downscale = eFilterDownscaleSupersampling; // Supersampling, Exact, Feline or Rows
    bool grows = true; // the edge grows where scaled down; else everywhere as where not scaled down
};

// The edge of Supersampling, Exact, Feline or Rows (downscale) for the inverse transform H, the source RoD rod and
// filter, in edge (see kOfxsFilterEdgeMargin): the output pixels that may get the filter there are the bounding box of
// the image of rod (ofxsFilterOutputRect), grown, where the image is scaled down (ofxsFilterEdgeScalesDown) and grows
// is true, by the reach of the filter (ofxsFilterEdgeGrow, for the widths bounded there), and rounded outward by just
// under one output pixel. grows is false where the render decides "scaled down" on another transform: a fielded render,
// whose transform in field lines scales an axis down by up to 2 where the frame's is at scale 1, decides on the frame's
// (Transform3x3Plugin), so that its edge stays within the RoD. False where ofxsFilterOutputRect is: then the pixels
// outside the source keep the plain filter (no edge).
inline bool
ofxsFilterEdgeBox(const OFX::Matrix3x3& H,
                  const OfxRectI& rod,
                  FilterEnum filter,
                  FilterDownscaleEnum downscale,
                  bool grows,
                  OfxsFilterEdge* edge)
{
    OfxPointD w = { 1., 1. };
    const bool down = ofxsFilterEdgeScalesDown(H, rod, filter, &w);
    OfxPointD grow = { 0., 0. };
    if (down && grows) {
        grow = ofxsFilterEdgeGrow(filter, downscale, w);
    }
    OfxRectD r = { 0., 0., 0., 0. };
    if ( !ofxsFilterOutputRect(H, rod, grow, &r) ) {
        return false;
    }
    // [ceil(x1 - m), floor(x2 + m)): ceil(v) = -floor(-v)
    edge->box.x1 = -ofxsFloorToPixel(kOfxsFilterEdgeMargin - r.x1);
    edge->box.y1 = -ofxsFloorToPixel(kOfxsFilterEdgeMargin - r.y1);
    edge->box.x2 = ofxsFloorToPixel(r.x2 + kOfxsFilterEdgeMargin);
    edge->box.y2 = ofxsFloorToPixel(r.y2 + kOfxsFilterEdgeMargin);
    edge->rod = rod;
    edge->filter = filter;
    edge->downscale = downscale;
    edge->grows = grows;

    return true;
}

// Whether the output pixel (x, y), of source position (fx, fy) and derivatives J (kept outside the source), gets the
// filter at the edge (ofxsFilterEdgeBox, see kOfxsFilterEdgeMargin): it is in its box, and its footprint (that of just
// under the whole pixel), grown by the reach of the filter where J scales the image down and the edge grows
// (ofxsFilterEdgeReach), meets the source RoD
inline bool
ofxsFilterEdgeCovers(const OfxsFilterEdge& edge,
                     int x,
                     int y,
                     double fx,
                     double fy,
                     const double J[4])
{
    const OfxRectI& box = edge.box;
    const OfxRectI& rod = edge.rod;
    if ( (x < box.x1) || (x >= box.x2) || (y < box.y1) || (y >= box.y2) ) {
        return false;
    }
    double hx = 0.5 * kOfxsFilterEdgeMargin * ( std::abs(J[0]) + std::abs(J[1]) );
    double hy = 0.5 * kOfxsFilterEdgeMargin * ( std::abs(J[2]) + std::abs(J[3]) );
    if ( edge.grows && ofxsFilterScalesDown(J) ) {
        const OfxPointD w = { ofxsFilterPrefilterClampWidth( ofxsFilterPrefilterWidth(J[0], J[1]) ),
                              ofxsFilterPrefilterClampWidth( ofxsFilterPrefilterWidth(J[2], J[3]) ) };
        const OfxPointD reach = ofxsFilterEdgeReach(edge.filter, edge.downscale, w);
        hx += reach.x;
        hy += reach.y;
    }

    return (fx + hx > rod.x1) && (fx - hx < rod.x2) && (fy + hy > rod.y1) && (fy - hy < rod.y2);
}

// Whether an output pixel of derivatives J that the edge doesn't cover (ofxsFilterEdgeCovers) is black: where J scales
// the image down and the edge grows (the filter gives it 0). Else it gets the plain filter, as before the edge.
inline bool
ofxsFilterEdgeBlack(const OfxsFilterEdge& edge,
                    const double J[4])
{
    return edge.grows && ofxsFilterScalesDown(J);
}

// Where OfxsFilterPrefilterSeparable writes its output: rows of float pixels
// (nComponents floats each). An interface, so that the renders are not instantiated per caller (e.g. per
// masked, for Transform3x3Processor's ofxsMaskMix).
class OfxsFilterPrefilterOutput
{
public:
    virtual ~OfxsFilterPrefilterOutput() {}

    // the output pixels [x1, x2) of row y
    virtual void row(int y, int x1, int x2, const float* pixels) = 0;

    // true if the render must stop (e.g. ImageEffect::abort())
    virtual bool abort() = 0;
};

// Downscale Filtering Exact (ofxsFilterInterpolate2DPrefilter) of a window of the output, for a transform
// that is axis-aligned (ofxsFilterIsAxisAligned) or swaps the axes (ofxsFilterIsAxisSwapped). Then the
// taps and weights along the source y axis are those of an output line (a row when axis-aligned, a column
// when swapped), and along the source x axis those of the position on that line (the column, or the
// row). Each output line is rendered in two passes: a vertical pass sums the source rows under the line's
// taps into one line of the source, for every source column that the window's taps along x read, then a
// horizontal pass sums that line under the taps of each pixel. That is about 2 R wy wx + 2 R wx taps per
// output pixel instead of (2 R wx) (2 R wy), R the filter radius, with the same result: the same taps,
// weights and black taps, only summed in another order in double: the float output may differ by one unit
// in the last place, rarely (#316: functional_prefilter_roi measures at most 1 ulp, on a few pixels of the
// case where it was found, and allows 2). The pixels where the derivatives are 0 or that are not scaled down are
// rendered by ofxsFilterInterpolate2DPrefilter() itself. With Feline (downscale), the same for Feline
// (ofxsFilterInterpolate2DFeline), whose footprints are then aligned: the taps are Feline's
// (ofxsFilterFelineAxisTaps), unclamped (nonnegative), and the pixels not scaled down are the filter's. With
// Deringing (clampMode eFilterClampNegative) and a kernel with negative weights, which clamps the rows before the
// columns, the passes are the other way round: the source rows under each line are summed at every position, each
// clamped to its taps, once per source row (rowsPass, a ring of about 2 R wy + 17 rows of the window's positions),
// then each position sums them with the line's taps, as ofxsFilterPrefilterSum does per pixel (within a few units in
// the last place).
// Exact and Feline with Black Outside render the antialiased edge, as Transform3x3Processor does
// (transform3x3InterpolateRow, see ofxsFilterEdgeCovers).
// Its memory, about (2 R w + 1) doubles per position on a line plus one line of the source in doubles
// (three with clamp; with Deringing, the ring of about 2 R wy + 17 rows of nComponents doubles per position
// instead of the line), is per object: use one per thread.
template <class PIX, int nComponents>
class OfxsFilterPrefilterSeparable
{
public:
    // srcImg has pixel data, ofxsFilterPrefilterIsSeparable(H), filter is a kernel filter (not Impulse
    // or Box); clamp is the range clamp (ofxsFilterClampsRange), with its neighbourhood clampMode; downscale is
    // Exact (the filter's taps) or Feline; with Black Outside, edgeGrows tells whether the edge grows where scaled
    // down (OfxsFilterEdge::grows: false in a fielded render that the frame doesn't scale down)
    OfxsFilterPrefilterSeparable(const OFX::Matrix3x3& H,
                                 const OFX::Image* srcImg,
                                 bool blackOutside,
                                 FilterEnum filter,
                                 bool clamp,
                                 const OfxRectI& window,
                                 FilterDownscaleEnum downscale,
                                 bool edgeGrows,
                                 FilterClampEnum clampMode = FilterClampEnum::eFilterClampSourceRange)
        : _H(H)
        , _swapped( !ofxsFilterIsAxisAligned(H) )
        , _srcImg(srcImg)
        , _blackOutside(blackOutside)
        , _filter(filter)
        , _feline(downscale == eFilterDownscaleFeline)
        , _clampFilter( clamp && ofxsFilterUsesClamp(filter) )
        , _clampMode(clampMode)
        , _perPixel(_clampFilter && _feline)
        , _perPass( _clampFilter && !_feline && (clampMode == FilterClampEnum::eFilterClampNegative) )
        , _clamp(_clampFilter && !_feline && !_perPass)
        , _window(window)
        , _bounds( srcImg->getBounds() )
        , _rod( srcImg->getRegionOfDefinition() )
        , _edgeRule()
        , _edge( blackOutside && ofxsFilterEdgeBox(H, _rod, filter, downscale, edgeGrows, &_edgeRule) )
        , _line1(0)
        , _line2(0)
    {
        assert( ofxsFilterPrefilterIsSeparable(H) && srcImg->getPixelData() && ofxsFilterIsKernel(filter) );
        assert( (downscale == eFilterDownscaleExact) || (downscale == eFilterDownscaleFeline) );
        // the taps along x of each position on a line (from fx and its derivatives, which depend on the
        // output x only, or y only when swapped), without the Black Outside coupling: where it applies,
        // the render uses ofxsFilterInterpolate2DPrefilter()
        const int p1 = _swapped ? window.y1 : window.x1;
        const int p2 = _swapped ? window.y2 : window.x2;
        _taps.resize( (std::max)(p2 - p1, 0) );
        OfxsFilterPrefilterTaps t;
        int l1 = INT_MAX;
        int l2 = INT_MIN;
        for (int p = p1; p < p2; ++p) {
            Taps& tp = _taps[p - p1];
            tp.start = -1;
            double fx, fy, J[4];
            if ( ofxsFilterTransformPixel(H, _swapped ? 0 : p, _swapped ? p : 0, (_feline || _edge) ? kAll : _bounds, false, &fx, &fy, J) &&
                 taps(fx, J[0], J[1], J[2], J[3], _bounds.x1, _bounds.x2, _rod.x1, _rod.x2, &t) ) {
                tp.start = (int)_k.size();
                tp.n = t.n;
                tp.black = t.black;
                tp.any = false;
                for (int i = 0; i < t.n; ++i) {
                    _k.push_back(t.k[i]);
                    _index.push_back(t.index[i]);
                    if (t.index[i] >= 0) {
                        tp.any = true;
                        l1 = (std::min)(l1, t.index[i]);
                        l2 = (std::max)(l2, t.index[i] + 1);
                    }
                }
            }
        }
        if (l1 < l2) {
            // the source columns of the line, from the start of the bounds
            _line1 = l1;
            _line2 = l2;
        }
        const size_t n = (size_t)(_line2 - _line1) * nComponents;
        if (!_perPass) {
            _v.resize(n);
        }
        if (_clamp) {
            _vmin.resize(n);
            _vmax.resize(n);
        }
    }

    // Render the window into out, row by row. When swapped, the lines are columns: they are rendered by
    // blocks of kBlock columns, then given as rows. Stops when out.abort() is true.
    void render(OfxsFilterPrefilterOutput& out)
    {
        const int l1 = _swapped ? _window.x1 : _window.y1; // the output lines
        const int l2 = _swapped ? _window.x2 : _window.y2;
        const int p1 = _swapped ? _window.y1 : _window.x1; // the positions on a line
        const int p2 = _swapped ? _window.y2 : _window.x2;
        const int block = _swapped ? kBlock : 1; // the lines rendered before they are given as rows
        _out.resize( (size_t)block * (std::max)(p2 - p1, 0) * nComponents );
        for (int b1 = l1; b1 < l2; b1 += block) {
            if ( out.abort() ) {
                return;
            }
            const int b2 = (std::min)(b1 + block, l2);
            for (int l = b1; l < b2; ++l) {
                renderLine(l, l - b1, block, p1, p2);
            }
            if (_swapped) {
                for (int y = p1; y < p2; ++y) {
                    out.row(y, b1, b2, &_out[(size_t)(y - p1) * block * nComponents]);
                }
            } else {
                out.row(b1, p1, p2, &_out[0]);
            }
        }
    }

private:
    // the bounds of Feline's taps: every pixel (no derivative is zeroed), the derivatives being the same at
    // every pixel of a separable transform
    static constexpr OfxRectI kAll = { INT_MIN, INT_MIN, INT_MAX, INT_MAX };

    // The output columns rendered before they are given as rows when the axes are swapped: a row of the
    // block is 64 pixels (1 KB with float RGBA), so that the output gets rows of a useful length, at a
    // memory cost of 64 window columns per thread. Writing the block column by column is strided: the
    // cheapest 90-degree renders (Cubic, scales 1 to 1/2) were 7 to 15% slower on one thread than when
    // each pixel was written directly, up to 34% (about 2 ms) on four (#294).
    static constexpr int kBlock = 64;

    // render the output line l (the k-th line of its block of block lines), positions [p1, p2), into _out
    void renderLine(int l,
                    int k,
                    int block,
                    int p1,
                    int p2)
    {
        // the taps along y of the line (from fy and its derivatives, which do not depend on the
        // position on the line)
        OfxsFilterPrefilterTaps ty;
        bool lineOk = false;
        double lineJ[4] = { 0., 0., 0., 0. }; // the derivatives of Feline's taps (not zeroed outside the bounds)
        {
            double fx, fy, J[4];
            lineOk = ofxsFilterTransformPixel(_H, _swapped ? l : p1, _swapped ? p1 : l, (_feline || _edge) ? kAll : _bounds, false, &fx, &fy, J) &&
                     taps(fy, J[2], J[3], J[0], J[1], _bounds.y1, _bounds.y2, _rod.y1, _rod.y2, &ty);
            for (int i = 0; i < 4; ++i) {
                lineJ[i] = J[i];
            }
        }
        bool line = false; // the vertical pass is done
        bool lineLimits = false; // its NaN values are replaced by their limits (verticalPassLimit)
        bool anyRow = false; // a tap row is inside the bounds
        for (int p = p1; p < p2; ++p) {
            const int x = _swapped ? l : p;
            const int y = _swapped ? p : l;
            float* tmpPix = &_out[( (size_t)(p - p1) * block + k ) * nComponents];
            double fx, fy, J[4];
            bool ok = ofxsFilterTransformPixel(_H, x, y, _edge ? kAll : _bounds, !_edge && _blackOutside, &fx, &fy, J);
            if ( ok && _edge && !ofxsFilterEdgeCovers(_edgeRule, x, y, fx, fy, J) ) {
                // beyond the edge: black where it is scaled down (the widened filter gives 0), else the plain filter, as
                // before the edge (then rendered per pixel below)
                ok = !ofxsFilterEdgeBlack(_edgeRule, J) && ofxsFilterTransformPixel(_H, x, y, _bounds, _blackOutside, &fx, &fy, J);
            }
            if (!ok) {
                for (int c = 0; c < nComponents; ++c) {
                    tmpPix[c] = 0.f;
                }
                continue;
            }
            const Taps& tp = _taps[p - p1];
            // the derivatives were zeroed (Black Outside) or the pixel is not scaled down: the
            // per-pixel render, as well as where there is no tap
            // with Feline, also where the derivatives were zeroed outside the bounds: its taps along each
            // axis depend on both widths, and those of the pixel are not the line's
            const bool zeroed = _feline && ( (J[0] != lineJ[0]) || (J[1] != lineJ[1]) || (J[2] != lineJ[2]) || (J[3] != lineJ[3]) );
            // the pixels not scaled down, and with Feline, Clamp and a kernel with negative weights every pixel
            // (its probes clamp, so their taps can't be merged per axis)
            const bool down = ofxsFilterScalesDown(J);
            if ( !lineOk || (tp.start < 0) || zeroed || !down || _perPixel ) {
                if (_feline) {
                    ofxsFilterInterpolate2DFelineOf<PIX, nComponents>(_filter, _clampFilter, fx, fy, J[0], J[1], J[2], J[3], _srcImg, _blackOutside, tmpPix, &_gauss,
                                                                      _clampMode);
                } else {
                    ofxsFilterInterpolate2DPrefilterOf<PIX, nComponents>(_filter, _clampFilter, fx, fy, J[0], J[1], J[2], J[3], _srcImg, _blackOutside, tmpPix,
                                                                         _clampMode);
                }
                continue;
            }
            if (_perPass) {
                // Deringing: the row results of the line's tap rows (rowsPass), each clamped to its taps, summed
                // and clamped to their range, as ofxsFilterPrefilterSum (within a few units in the last place)
                if (!line) {
                    anyRow = rowsPass(ty);
                    line = true;
                }
                const size_t o = (size_t)(p - p1) * nComponents;
                double acc[nComponents];
                double vmin[nComponents];
                double vmax[nComponents];
                rowResultsSum(ty, o, acc, vmin, vmax);
                const bool any = anyRow && tp.any;
                if ( UNLIKELY( ofxsFilterAnyNaN<nComponents>(acc) ) ) {
                    rowResultsPixelLimit(ty, o, any, tmpPix);
                    continue;
                }
                for (int c = 0; c < nComponents; ++c) {
                    tmpPix[c] = (float)( any ? ofxsFilterClampToPass(acc[c], vmin[c], vmax[c]) : 0. );
                }
                continue;
            }
            if (!line) {
                anyRow = verticalPass(ty);
                line = true;
            }
            const double* k = &_k[tp.start];
            const int* index = &_index[tp.start];
            const bool black = tp.black || ty.black;
            double acc[nComponents];
            double vmin[nComponents];
            double vmax[nComponents];
            const bool anyCol = lineSum(k, index, tp.n, black, acc, vmin, vmax);
            const bool any = anyRow && anyCol;
            // one test of the pixel, before the clamp, which gives a NaN the lower bound; the cold path computes the
            // pixel again from what is in memory, so that acc, vmin and vmax stay in vector registers
            if ( UNLIKELY( any && ofxsFilterAnyNaN<nComponents>(acc) ) ) {
                if (!lineLimits) {
                    verticalPassLimit(ty); // the line's NaN values, once per line
                    lineLimits = true;
                }
                pixelLimit(k, index, tp.n, black, tmpPix);
                continue;
            }
            for (int c = 0; c < nComponents; ++c) {
                double I = any ? acc[c] : 0.;
                if (_clamp && any) {
                    I = (std::max)( vmin[c], (std::min)(I, vmax[c]) );
                }
                tmpPix[c] = (float)I;
            }
        }
    }

    // the taps at the source coordinate f along the axis whose coordinate has the derivatives (Ja, Jb), the
    // other one (Jc, Jd): the filter's, or Feline's
    bool taps(double f,
              double Ja,
              double Jb,
              double Jc,
              double Jd,
              int b1,
              int b2,
              int r1,
              int r2,
              OfxsFilterPrefilterTaps* t) const
    {
        if (_feline) {
            return ofxsFilterFelineAxisTaps(_filter, f, ofxsFilterPrefilterWidth(Ja, Jb), ofxsFilterPrefilterWidth(Jc, Jd),
                                            _blackOutside, b1, b2, r1, r2, t, &_gauss);
        }

        return ofxsFilterPrefilterTaps(_filter, f, ofxsFilterPrefilterClampWidth( ofxsFilterPrefilterWidth(Ja, Jb) ),
                                       _blackOutside, b1, b2, r1, r2, t);
    }

    // the line: the sum of the tap rows weighted by ty.k, and their range (clamp); false if no tap
    // row is inside the bounds
    bool verticalPass(const OfxsFilterPrefilterTaps& ty)
    {
        std::fill(_v.begin(), _v.end(), 0.);
        if (_clamp) {
            std::fill(_vmin.begin(), _vmin.end(), HUGE_VAL);
            std::fill(_vmax.begin(), _vmax.end(), -HUGE_VAL);
        }

        return verticalSums(ty, &_v[0], _clamp);
    }

    // the sums of verticalPass on type A (double, or OfxsFilterLimit for their limits), into v (zeroed), and with range,
    // their range into _vmin and _vmax
    template <class A>
    bool verticalSums(const OfxsFilterPrefilterTaps& ty,
                      A* v,
                      bool range)
    {
        const int n = (_line2 - _line1) * nComponents;
        const char* data = (const char*)_srcImg->getPixelData();
        const std::ptrdiff_t rowBytes = _srcImg->getRowBytes();
        bool any = false;
        // by chunks of columns, so that the chunk of the line stays in the L1 cache over the tap rows
        const int kChunk = 1024 * nComponents;
        for (int i0 = 0; i0 < n; i0 += kChunk) {
            const int i1 = (std::min)(i0 + kChunk, n);
            for (int j = 0; j < ty.n; ++j) {
                if (ty.index[j] < 0) {
                    continue;
                }
                any = true;
                const PIX* row = (const PIX*)(data + ty.index[j] * rowBytes) + (size_t)_line1 * nComponents;
                const double kj = ty.k[j];
                for (int i = i0; i < i1; ++i) {
                    v[i] += kj * ofxsFilterAcc<A>(row[i]);
                }
                if (range) {
                    for (int i = i0; i < i1; ++i) {
                        _vmin[i] = (std::min)(_vmin[i], (double)row[i]);
                        _vmax[i] = (std::max)(_vmax[i], (double)row[i]);
                    }
                }
            }
        }

        return any;
    }

    // the values of the line (verticalPass) that the double sums made NaN, on the limits of the samples
    // (OfxsFilterLimit)
    NEVER_INLINE void verticalPassLimit(const OfxsFilterPrefilterTaps& ty)
    {
        std::vector<OfxsFilterLimit> v( _v.size() );
        verticalSums(ty, v.data(), false);
        for (size_t i = 0; i < _v.size(); ++i) {
            if ( std::isnan(_v[i]) ) {
                _v[i] = v[i].value();
            }
        }
    }

    // renderLine's sum of a pixel: the line's values _v under the taps (k, index), n of them, into acc, and with
    // _clamp their range into vmin and vmax (black: a black tap, a zero sample of the range), on type A (double, or
    // OfxsFilterLimit for their limits); false if no tap is inside the bounds. One function for both, the range
    // included: split in two, the double render is 12 % slower with Clamp (Apple clang).
    template <class A>
    bool lineSum(const double* k,
                 const int* index,
                 int n,
                 bool black,
                 A* acc,
                 A* vmin,
                 A* vmax) const
    {
        for (int c = 0; c < nComponents; ++c) {
            acc[c] = 0.;
            vmin[c] = black ? 0. : HUGE_VAL;
            vmax[c] = black ? 0. : -HUGE_VAL;
        }
        bool any = false;
        for (int i = 0; i < n; ++i) {
            if (index[i] < 0) {
                continue;
            }
            any = true;
            const size_t o = (size_t)(index[i] - _line1) * nComponents;
            for (int c = 0; c < nComponents; ++c) {
                acc[c] += k[i] * ofxsFilterAcc<A>(_v[o + c]);
            }
        }
        if (_clamp) {
            for (int i = 0; i < n; ++i) {
                if (index[i] < 0) {
                    continue;
                }
                const size_t o = (size_t)(index[i] - _line1) * nComponents;
                for (int c = 0; c < nComponents; ++c) {
                    vmin[c] = (std::min)( vmin[c], A(_vmin[o + c]) );
                    vmax[c] = (std::max)( vmax[c], A(_vmax[o + c]) );
                }
            }
        }

        return any;
    }

    // renderLine's pixel (lineSum) on the limits, clamped as renderLine clamps, into tmpPix: where a double
    // sum was NaN (a channel whose double sum was finite gets the same value, within a few units in the last place)
    NEVER_INLINE void pixelLimit(const double* k,
                                 const int* index,
                                 int n,
                                 bool black,
                                 float* tmpPix) const
    {
        OfxsFilterLimit acc[nComponents];
        OfxsFilterLimit vmin[nComponents];
        OfxsFilterLimit vmax[nComponents];
        lineSum(k, index, n, black, acc, vmin, vmax);
        for (int c = 0; c < nComponents; ++c) {
            OfxsFilterLimit I = acc[c];
            if (_clamp) {
                I = (std::max)( vmin[c], (std::min)(I, vmax[c]) );
            }
            tmpPix[c] = (float)I.value();
        }
    }

    // Deringing's sum of a pixel: the row results (rowsPass) of the position o (its offset in a row of _rows) under the
    // taps ty, and their range, on type A (double, or OfxsFilterLimit for their limits)
    template <class A>
    void rowResultsSum(const OfxsFilterPrefilterTaps& ty,
                       size_t o,
                       A* acc,
                       A* vmin,
                       A* vmax) const
    {
        for (int c = 0; c < nComponents; ++c) {
            acc[c] = 0.;
            vmin[c] = ty.black ? 0. : HUGE_VAL; // a black row is a zero result
            vmax[c] = ty.black ? 0. : -HUGE_VAL;
        }
        for (int j = 0; j < ty.n; ++j) {
            if (ty.index[j] < 0) {
                continue;
            }
            const double* r = &_rows[(size_t)(ty.index[j] % _rowSlots) * _taps.size() * nComponents + o];
            for (int c = 0; c < nComponents; ++c) {
                const A rc = r[c];
                acc[c] += ty.k[j] * rc;
                vmin[c] = (std::min)(vmin[c], rc);
                vmax[c] = (std::max)(vmax[c], rc);
            }
        }
    }

    // Deringing's pixel (rowResultsSum) on the limits, clamped to their range, into tmpPix: where a double sum was NaN
    NEVER_INLINE void rowResultsPixelLimit(const OfxsFilterPrefilterTaps& ty,
                                           size_t o,
                                           bool any,
                                           float* tmpPix) const
    {
        OfxsFilterLimit acc[nComponents];
        OfxsFilterLimit vmin[nComponents];
        OfxsFilterLimit vmax[nComponents];
        rowResultsSum(ty, o, acc, vmin, vmax);
        for (int c = 0; c < nComponents; ++c) {
            tmpPix[c] = (float)( any ? ofxsFilterClampToPass(acc[c], vmin[c], vmax[c]).value() : 0. );
        }
    }

    // Deringing's first pass: the row results (ofxsFilterPrefilterRowPass) of the source rows under the taps ty of a
    // line, at every position, into _rows, a ring of _rowSlots rows indexed by the source row (_rowTag), so that the
    // next lines reuse the rows they share; false if no tap row is inside the bounds
    bool rowsPass(const OfxsFilterPrefilterTaps& ty)
    {
        int r1 = INT_MAX;
        int r2 = INT_MIN;
        for (int j = 0; j < ty.n; ++j) {
            if (ty.index[j] >= 0) {
                r1 = (std::min)(r1, ty.index[j]);
                r2 = (std::max)(r2, ty.index[j]);
            }
        }
        if (r1 > r2) {
            return false;
        }
        const size_t w = _taps.size();
        if (r2 - r1 + 1 > _rowSlots) {
            // the line's rows, and those that the next line adds: a step of at most the prefilter width, which is at
            // most the line's span (2 R w rows) and the cap. The ring needs only the span (its rows are distinct); the
            // rest keeps the rows that the next line reuses. About 450 rows at the cap with Lanczos6.
            const int span = r2 - r1 + 1;
            _rowSlots = span + (std::min)(span, (int)kOfxsFilterPrefilterMaxWidth) + 1;
            _rows.assign( (size_t)_rowSlots * w * nComponents, 0. );
            _rowTag.assign(_rowSlots, -1);
        }
        const char* data = (const char*)_srcImg->getPixelData();
        const std::ptrdiff_t rowBytes = _srcImg->getRowBytes();
        for (int j = 0; j < ty.n; ++j) {
            const int y = ty.index[j];
            if ( (y < 0) || (_rowTag[y % _rowSlots] == y) ) {
                continue;
            }
            _rowTag[y % _rowSlots] = y;
            const PIX* row = (const PIX*)(data + y * rowBytes);
            double* out = &_rows[(size_t)(y % _rowSlots) * w * nComponents];
            for (size_t p = 0; p < w; ++p) {
                const Taps& tp = _taps[p];
                if (tp.start >= 0) {
                    ofxsFilterPrefilterRowPass<PIX, nComponents>(row, &_k[tp.start], &_index[tp.start], tp.n, tp.black, out + p * nComponents);
                }
            }
            const bool nan = ofxsFilterAnyNaN( out, (size_t)(w * nComponents) );
            if ( UNLIKELY(nan) ) {
                rowsPassLimit(row, out);
            }
        }

        return true;
    }

    // the row results out of the source row row (rowsPass) that the double sums made NaN, on the limits of the
    // samples (ofxsFilterPrefilterRowPass on OfxsFilterLimit)
    NEVER_INLINE void rowsPassLimit(const PIX* row,
                                    double* out) const
    {
        for (size_t p = 0; p < _taps.size(); ++p) {
            const Taps& tp = _taps[p];
            double* r = out + p * nComponents;
            const bool nan = ofxsFilterAnyNaN<nComponents>(r);
            if ( (tp.start < 0) || !nan ) {
                continue;
            }
            OfxsFilterLimit lim[nComponents];
            ofxsFilterPrefilterRowPass<PIX, nComponents, OfxsFilterLimit>(row, &_k[tp.start], &_index[tp.start], tp.n, tp.black, lim);
            for (int c = 0; c < nComponents; ++c) {
                if ( std::isnan(r[c]) ) {
                    r[c] = lim[c].value();
                }
            }
        }
    }

    struct Taps
    {
        int start; // the first tap in _k and _index, or -1 if no tap
        int n;
        bool black;
        bool any; // a tap is inside the bounds
    };

    const OFX::Matrix3x3 _H;
    const bool _swapped; // the transform swaps the axes (ofxsFilterIsAxisSwapped): the lines are columns
    const OFX::Image* const _srcImg;
    const bool _blackOutside;
    const FilterEnum _filter; // a kernel filter (not Impulse or Box)
    const bool _feline; // Feline's taps (else the filter's)
    const bool _clampFilter; // the range clamp, and the filter's kernel has negative weights (the per-pixel renders)
    const FilterClampEnum _clampMode; // the range clamp's neighbourhood (FilterClampEnum)
    const bool _perPixel; // _clampFilter with Feline: every pixel is rendered per pixel
    const bool _perPass; // _clampFilter with Deringing (not Feline): the rows first (rowsPass), then the columns
    const bool _clamp; // clamp to the range of the taps in the two passes (_clampFilter, and not Feline or Deringing)
    const OfxRectI _window;
    const OfxRectI _bounds;
    const OfxRectI _rod;
    // the edge (Black Outside, ofxsFilterEdgeCovers): _edge, and _edgeRule (ofxsFilterEdgeBox), which the initializer
    // of _edge writes: _edgeRule is declared before it
    OfxsFilterEdge _edgeRule;
    const bool _edge;
    std::vector<Taps> _taps; // the taps along x of the positions on a line
    std::vector<double> _k; // their weights
    std::vector<int> _index; // their taps (see OfxsFilterPrefilterTaps::index)
    int _line1; // the source columns of the line [_line1, _line2), from the start of the bounds
    int _line2;
    std::vector<double> _v; // the line
    std::vector<double> _vmin; // its range (clamp)
    std::vector<double> _vmax;
    std::vector<float> _out; // the output of a line, or of a block of columns when swapped
    std::vector<double> _rows; // Deringing: the row results of _rowSlots source rows, at each position (rowsPass)
    std::vector<int> _rowTag; // the source row in each slot of _rows, or -1
    int _rowSlots = 0;
    mutable OfxsFilterFelineGaussCache _gauss; // Feline's Gaussian
};

// Feline (ofxsFilterInterpolate2DFeline) of a window of the output, for an affine transform (ofxsFilterIsAffine)
// that is not separable (OfxsFilterPrefilterSeparable renders those). The derivatives J are then the same at
// every pixel, so are the footprint, its Gaussian and its line of probes: the probes of nearby pixels read the
// same values of the filtered source F, the source filtered by the probes' Gaussian. The render computes F,
// and its first pass along x, H, only where the probes' interpolation taps read them, once each: they are
// cached per tile of kTile x kTile output pixels, on the region of its taps. This is the same computation as
// per pixel, summed in another order, F and H stored in float: the output may differ from the per-pixel one
// by a few units in the last place. With Black Outside, the edge is antialiased as Transform3x3Processor renders it
// (transform3x3InterpolateRow, see ofxsFilterEdgeCovers); the pixels whose derivatives differ (zeroed outside the
// bounds, without that edge) are rendered per pixel. lazy() tells whether this is cheaper than per pixel (cost()). The
// memory is two regions of at most kMaxRegion source pixels, each nComponents floats and an int: about 10 MB with RGBA,
// per object: use one per thread.
template <class PIX, int nComponents>
class OfxsFilterFelineLazy
{
public:
    // srcImg has pixel data, H is affine, filter is a kernel filter (not Impulse or Box); clamp is the
    // range clamp (ofxsFilterClampsRange), with clampMode its mode (with eFilterClampNegative, a NaN probe stays NaN);
    // edgeGrows as for OfxsFilterPrefilterSeparable
    OfxsFilterFelineLazy(const OFX::Matrix3x3& H,
                         const OFX::Image* srcImg,
                         bool blackOutside,
                         FilterEnum filter,
                         bool clamp,
                         const OfxRectI& window,
                         bool edgeGrows,
                         FilterClampEnum clampMode = FilterClampEnum::eFilterClampSourceRange)
        : _H(H)
        , _srcImg(srcImg)
        , _blackOutside(blackOutside)
        , _filter(filter)
        , _R( ofxsFilterRadius(filter) )
        , _clamp( clamp && ofxsFilterUsesClamp(filter) )
        , _clampMode(clampMode)
        , _window(window)
        , _bounds( srcImg->getBounds() )
        , _rod( srcImg->getRegionOfDefinition() )
        , _edgeRule()
        , _edge( blackOutside && ofxsFilterEdgeBox(H, _rod, filter, eFilterDownscaleFeline, edgeGrows, &_edgeRule) )
    {
        assert( ofxsFilterIsAffine(H) && srcImg->getPixelData() && ofxsFilterIsKernel(filter) );
        double fx, fy;
        ofxsFilterTransformPixel(H, window.x1, window.y1, kAll, false, &fx, &fy, _J);
        if ( (window.x1 >= window.x2) || (window.y1 >= window.y2) ||
             !ofxsFilterFelineFootprint(filter, _J[0], _J[1], _J[2], _J[3], &_fp) ) {
            return;
        }
        ofxsFilterFelineGaussCompute(_fp.line.variance, &_g);
        const double t = std::abs(_fp.line.t[_fp.line.n - 1]);
        // the margins of a tile's region, each side: the probes, the interpolation's taps, one pixel for the
        // rounding
        _mx = (int)std::ceil( t * std::abs(_fp.ux) ) + _R + 1;
        _my = (int)std::ceil( t * std::abs(_fp.uy) ) + _R + 1;
        // the source span of a tile
        const double sx = kTile * ( std::abs(_J[0]) + std::abs(_J[1]) ) + 2 * _mx + 2;
        const double sy = kTile * ( std::abs(_J[2]) + std::abs(_J[3]) ) + 2 * _my + 2 + 2 * _g.N;
        _valid = (sx * sy <= kMaxRegion);
    }

    // The estimated cost of render() and of the per-pixel render, per output pixel, in multiply-adds per
    // component (measured, doc/filtering.md): per pixel, n ((2 R + 2 N)^2 + 2 (2 R) (2 N + 1) + kProbe), the
    // probes' merged taps and their construction; lazily, n (2 R)^2 for the interpolations, and the values of F
    // and H that a pixel computes, (2 N + 1 + kValue) each: F at most the n (2 R)^2 taps and the source area per
    // pixel |det J|, H at most (2 N + 1) per value of F and |det J|.
    void cost(double* lazy,
              double* perPixel) const
    {
        const double n = _fp.line.n;
        const double taps = 2. * _g.N + 1.;
        const double area = std::abs(_J[0] * _J[3] - _J[1] * _J[2]);
        const double F = (std::min)(n * 4. * _R * _R, area);
        const double H = (std::min)(F * taps, area);
        *lazy = n * 4. * _R * _R + (F + H) * (taps + kValue);
        *perPixel = n * ( (2. * _R + 2. * _g.N) * (2. * _R + 2. * _g.N) + 2. * (2 * _R) * taps + kProbe );
    }

    // true if render() is possible and cheaper than per pixel
    bool lazy() const
    {
        if (!_valid) {
            return false;
        }
        double l, p;
        cost(&l, &p);

        return l < p;
    }

    // Render the window into out, tile by tile, each row of a tile given to out. Stops when out.abort() is
    // true. False if not rendered (the transform doesn't scale down, or a tile's region is too large).
    bool render(OfxsFilterPrefilterOutput& out)
    {
        if (!_valid) {
            return false;
        }
        _out.resize( (size_t)kTile * nComponents );
        for (int ty = _window.y1; ty < _window.y2; ty += kTile) {
            for (int tx = _window.x1; tx < _window.x2; tx += kTile) {
                if ( out.abort() ) {
                    return true;
                }
                renderTile( tx, (std::min)(tx + kTile, _window.x2), ty, (std::min)(ty + kTile, _window.y2), out );
            }
        }

        return true;
    }

private:
    static constexpr OfxRectI kAll = { INT_MIN, INT_MIN, INT_MAX, INT_MAX };
    static constexpr int kTile = 16;
    static constexpr double kMaxRegion = 1 << 18; // source pixels
    static constexpr double kProbe = 64.; // the construction of a probe's taps, in multiply-adds (measured)
    static constexpr double kValue = 8.; // the cache of a value

    void renderTile(int x1,
                    int x2,
                    int y1,
                    int y2,
                    OfxsFilterPrefilterOutput& out)
    {
        // the region of the probes' taps: the source pixels of the tile's corners, widened by the margins
        double fx1 = HUGE_VAL, fx2 = -HUGE_VAL, fy1 = HUGE_VAL, fy2 = -HUGE_VAL;
        for (int y : { y1, y2 - 1 }) {
            for (int x : { x1, x2 - 1 }) {
                // H is affine (asserted in the constructor), so z = 1 and fx, fy are always written; set
                // for the compiler, which can't see that
                double fx = 0., fy = 0., J[4];
                ofxsFilterTransformPixel(_H, x, y, kAll, false, &fx, &fy, J);
                fx1 = (std::min)(fx1, fx); fx2 = (std::max)(fx2, fx);
                fy1 = (std::min)(fy1, fy); fy2 = (std::max)(fy2, fy);
            }
        }
        const double lim = 1e9; // far from the int limits
        const bool region = (std::abs(fx1) < lim) && (std::abs(fx2) < lim) && (std::abs(fy1) < lim) && (std::abs(fy2) < lim);
        if (region) {
            _x1 = (int)std::floor(fx1) - _mx;
            _y1 = (int)std::floor(fy1) - _my;
            _w = (int)std::floor(fx2) + 1 + _mx - _x1;
            _h = (int)std::floor(fy2) + 1 + _my - _y1;
            newRegion();
        }
        // the rows, with the filter and Clamp known at compile time (the interpolations unrolled), for the kernel
        // filters only: Impulse and Box never get here (see the constructor), and are not instantiated, since
        // with their radius 0 the interpolation would read taps and weights that nothing writes, which GCC
        // reports (maybe-uninitialized)
        bool rendered = false;
        if ( !ofxsFilterDispatch<eFilterSetSinc>(_filter, _clamp, [&](auto f, auto c) {
            constexpr FilterEnum kFilter = decltype(f)::value;
            if constexpr ( ofxsFilterIsKernel(kFilter) ) {
                renderRows<kFilter, decltype(c)::value>(x1, x2, y1, y2, region, out);
                rendered = true;
            }
        }) || !rendered ) {
            renderRows<eFilterCubic, false>(x1, x2, y1, y2, false, out); // (a kernel filter, see the constructor)
        }
    }

    template <FilterEnum filter, bool clamp>
    void renderRows(int x1,
                    int x2,
                    int y1,
                    int y2,
                    bool region,
                    OfxsFilterPrefilterOutput& out)
    {
        for (int y = y1; y < y2; ++y) {
            float* tmpPix = _out.data();
            for (int x = x1; x < x2; ++x, tmpPix += nComponents) {
                double fx, fy, J[4];
                bool ok = ofxsFilterTransformPixel(_H, x, y, _edge ? kAll : _bounds, !_edge && _blackOutside, &fx, &fy, J);
                if ( ok && _edge && !ofxsFilterEdgeCovers(_edgeRule, x, y, fx, fy, J) ) {
                    // beyond the edge: black where it is scaled down (Feline gives 0), else the plain filter (per pixel)
                    ok = !ofxsFilterEdgeBlack(_edgeRule, J) && ofxsFilterTransformPixel(_H, x, y, _bounds, _blackOutside, &fx, &fy, J);
                }
                if (!ok) {
                    for (int c = 0; c < nComponents; ++c) {
                        tmpPix[c] = 0.f;
                    }
                    continue;
                }
                if ( region && (J[0] == _J[0]) && (J[1] == _J[1]) && (J[2] == _J[2]) && (J[3] == _J[3]) &&
                     pixel<filter, clamp>(fx, fy, tmpPix) ) {
                    continue;
                }
                ofxsFilterInterpolate2DFeline<PIX, nComponents, filter, clamp>(fx, fy, J[0], J[1], J[2], J[3], _srcImg, _blackOutside, tmpPix, &_gauss,
                                                                               _clampMode);
            }
            out.row(y, x1, x2, _out.data());
        }
    }

    // a new region [_x1, _x1 + _w) x [_y1, _y1 + _h): no value of F or H is computed (a new stamp), and the
    // source columns of H's taps
    void newRegion()
    {
        const size_t nF = (size_t)_w * _h;
        const size_t nH = (size_t)_w * (_h + 2 * _g.N);
        if ( (_Fs.size() < nF) || (_Hs.size() < nH) || (_stamp == INT_MAX) ) {
            _Fs.assign( (std::max)(nF, _Fs.size()), 0 );
            _Hs.assign( (std::max)(nH, _Hs.size()), 0 );
            _F.resize(_Fs.size() * nComponents);
            _Hv.resize(_Hs.size() * nComponents);
            _stamp = 0;
        }
        ++_stamp;
        _cols.resize(_w + 2 * _g.N);
        for (int i = 0; i < _w + 2 * _g.N; ++i) {
            _cols[i] = ofxsFilterPrefilterTapIndex(_x1 - _g.N + i, _blackOutside, _bounds.x1, _bounds.x2, _rod.x1, _rod.x2);
        }
    }

    // H(x, y) = sum_m g(m) S(x - N + m, y), for x in [_x1, _x1 + _w) and y in [_y1 - N, _y1 + _h + N): the cached
    // value inline, the computation (computeH) out of line
    const float* valueH(int x,
                        int y)
    {
        const size_t k = (size_t)(y - _y1 + _g.N) * _w + (x - _x1);

        return (_Hs[k] == _stamp) ? &_Hv[k * nComponents] : computeH(x, y, k);
    }

    NEVER_INLINE const float* computeH(int x,
                                       int y,
                                       size_t k)
    {
        float* v = &_Hv[k * nComponents];
        _Hs[k] = _stamp;
        // the sums on doubles, then, where one is NaN, on the limits of the samples (sumH on OfxsFilterLimit)
        double acc[nComponents];
        sumH(x, y, acc);
        for (int c = 0; c < nComponents; ++c) {
            v[c] = (float)acc[c];
        }

        return v; // a NaN made from infinite samples is replaced when a pixel reads it (repairF)
    }

    // H(x, y) on sums of type A (double, or OfxsFilterLimit), into acc
    template <class A>
    void sumH(int x,
              int y,
              A* acc) const
    {
        for (int c = 0; c < nComponents; ++c) {
            acc[c] = 0.;
        }
        const int row = ofxsFilterPrefilterTapIndex(y, _blackOutside, _bounds.y1, _bounds.y2, _rod.y1, _rod.y2);
        if (row >= 0) {
            const PIX* p = (const PIX*)( (const char*)_srcImg->getPixelData() + (std::ptrdiff_t)row * _srcImg->getRowBytes() );
            const int* cols = &_cols[x - _x1];
            for (int m = 0; m <= 2 * _g.N; ++m) {
                if (cols[m] < 0) {
                    continue;
                }
                const PIX* q = p + (size_t)cols[m] * nComponents;
                for (int c = 0; c < nComponents; ++c) {
                    acc[c] += _g.k[m] * ofxsFilterAcc<A>(q[c]);
                }
            }
        }
    }

    // the limits of the NaN values v of H(x, y)
    NEVER_INLINE const float* limitH(int x,
                                     int y,
                                     float* v) const
    {
        OfxsFilterLimit acc[nComponents];
        sumH(x, y, acc);
        for (int c = 0; c < nComponents; ++c) {
            if ( std::isnan(v[c]) ) {
                v[c] = (float)acc[c].value();
            }
        }

        return v;
    }

    // F(x, y) = sum_l g(l) H(x, y - N + l), for (x, y) in the region: the cached value inline, the computation
    // (computeF) out of line
    const float* valueF(int x,
                        int y)
    {
        const size_t k = (size_t)(y - _y1) * _w + (x - _x1);

        return (_Fs[k] == _stamp) ? &_F[k * nComponents] : computeF(x, y, k);
    }

    NEVER_INLINE const float* computeF(int x,
                                       int y,
                                       size_t k)
    {
        float* v = &_F[k * nComponents];
        _Fs[k] = _stamp;
        // the sums on doubles, then, where one is NaN, on the limits of H (sumF on OfxsFilterLimit)
        double acc[nComponents];
        sumF(x, y, acc);
        for (int c = 0; c < nComponents; ++c) {
            v[c] = (float)acc[c];
        }

        return v; // a NaN made from infinite samples is replaced when a pixel reads it (repairF)
    }

    // F(x, y) on sums of type A (double, or OfxsFilterLimit), into acc
    template <class A>
    void sumF(int x,
              int y,
              A* acc)
    {
        for (int c = 0; c < nComponents; ++c) {
            acc[c] = 0.;
        }
        for (int l = 0; l <= 2 * _g.N; ++l) {
            const float* h = valueH(x, y - _g.N + l);
            for (int c = 0; c < nComponents; ++c) {
                acc[c] += _g.k[l] * ofxsFilterAcc<A>(h[c]);
            }
        }
    }

    // the limits of the NaN values v of F(x, y)
    // F(x, y), computed, and where it is NaN, its limit, after the limits of the NaN values of H that it reads
    NEVER_INLINE void repairF(int x,
                              int y)
    {
        float* v = const_cast<float*>( valueF(x, y) );
        if ( !ofxsFilterAnyNaN<nComponents>(v) ) {
            return;
        }
        for (int l = 0; l <= 2 * _g.N; ++l) {
            float* h = const_cast<float*>( valueH(x, y - _g.N + l) );
            if ( ofxsFilterAnyNaN<nComponents>(h) ) {
                limitH(x, y - _g.N + l, h);
            }
        }
        limitF(x, y, v);
    }

    NEVER_INLINE const float* limitF(int x,
                                     int y,
                                     float* v)
    {
        OfxsFilterLimit acc[nComponents];
        sumF(x, y, acc);
        for (int c = 0; c < nComponents; ++c) {
            if ( std::isnan(v[c]) ) {
                v[c] = (float)acc[c].value();
            }
        }

        return v;
    }

    // the pixel at (fx, fy) from the cached F; false if a tap is outside the region
    template <FilterEnum filter, bool clamp>
    bool pixel(double fx,
               double fy,
               float* tmpPix)
    {
        const int R = ofxsFilterRadius(filter);
        // the probes on doubles, then, where a sum was NaN, on the limits (OfxsFilterLimit)
        const auto probes = [&](auto zero, bool* nan) {
            typedef decltype(zero) A;
            A acc[nComponents];
            for (int c = 0; c < nComponents; ++c) {
                acc[c] = 0.;
            }
            for (int p = 0; p < _fp.line.n; ++p) {
                double wx[2 * 3];
                double wy[2 * 3];
                const int i1 = ofxsFilterFelineInterpTaps(filter, fx + _fp.line.t[p] * _fp.ux, wx);
                const int j1 = ofxsFilterFelineInterpTaps(filter, fy + _fp.line.t[p] * _fp.uy, wy);
                if ( (i1 < _x1) || (i1 + 2 * R > _x1 + _w) || (j1 < _y1) || (j1 + 2 * R > _y1 + _h) ) {
                    return false;
                }
                float taps[2 * 3 * 2 * 3 * nComponents];
                for (int j = 0; j < 2 * R; ++j) {
                    for (int i = 0; i < 2 * R; ++i) {
                        const float* f = valueF(i1 + i, j1 + j);
                        for (int c = 0; c < nComponents; ++c) {
                            taps[( j * 2 * R + i ) * nComponents + c] = f[c];
                        }
                    }
                }
                A v[nComponents];
                ofxsFilterFelineInterpolate<float, nComponents, A>( R, wx, wy, clamp, taps, 2 * R, v,
                                                                   _clampMode == FilterClampEnum::eFilterClampNegative, nan );
                for (int c = 0; c < nComponents; ++c) {
                    acc[c] += _fp.line.w[p] * v[c];
                }
            }
            if (nan) {
                *nan |= ofxsFilterAnyNaN<nComponents>(acc); // probes of opposite infinities
            }
            for (int c = 0; c < nComponents; ++c) {
                tmpPix[c] = (float)ofxsFilterLimitValue(acc[c]);
            }

            return true;
        };
        bool nan = false;
        if ( !probes(0., &nan) ) {
            return false;
        }
        if ( UNLIKELY(nan) ) {
            // the values of F that the pixel reads, made NaN from infinite samples, and the values of H that they read:
            // their limits, in the caches, then the pixel on the limits
            for (int p = 0; p < _fp.line.n; ++p) {
                double wx[2 * 3];
                double wy[2 * 3];
                const int i1 = ofxsFilterFelineInterpTaps(filter, fx + _fp.line.t[p] * _fp.ux, wx);
                const int j1 = ofxsFilterFelineInterpTaps(filter, fy + _fp.line.t[p] * _fp.uy, wy);
                for (int j = 0; j < 2 * R; ++j) {
                    for (int i = 0; i < 2 * R; ++i) {
                        repairF(i1 + i, j1 + j);
                    }
                }
            }
            ofxsFilterLimitCall( probes, static_cast<bool*>(nullptr) );
        }

        return true;
    }

    const OFX::Matrix3x3 _H;
    const OFX::Image* const _srcImg;
    const bool _blackOutside;
    const FilterEnum _filter; // a kernel filter (not Impulse or Box)
    const int _R; // its radius
    const bool _clamp; // Clamp, and the filter's kernel has negative weights
    const FilterClampEnum _clampMode; // the mode of the range clamp: with eFilterClampNegative, a NaN probe stays NaN
    const OfxRectI _window;
    const OfxRectI _bounds;
    const OfxRectI _rod;
    // the edge (Black Outside, ofxsFilterEdgeCovers): _edge, and _edgeRule (ofxsFilterEdgeBox), which the initializer
    // of _edge writes: _edgeRule is declared before it
    OfxsFilterEdge _edgeRule;
    const bool _edge;
    bool _valid = false; // the footprint scales down, and a tile's region is at most kMaxRegion
    double _J[4] = { 0., 0., 0., 0. }; // the derivatives of every pixel (not zeroed outside the bounds)
    OfxsFilterFelineFootprint _fp;
    OfxsFilterFelineGauss _g;
    int _mx = 0; // the margins of a tile's region, each side
    int _my = 0;
    int _x1 = 0; // the region of the tile
    int _y1 = 0;
    int _w = 0;
    int _h = 0;
    int _stamp = 0; // the values of F and H computed for the region
    std::vector<int> _cols; // the source columns of H's taps, -1 if black
    std::vector<float> _F;
    std::vector<int> _Fs;
    std::vector<float> _Hv;
    std::vector<int> _Hs;
    std::vector<float> _out; // the output of a row of a tile
    OfxsFilterFelineGaussCache _gauss; // the Gaussian of the pixels rendered per pixel
};

#undef OFXS_CLAMPXY


inline void
ofxsFilterExpandRoD(OFX::ImageEffect* /*effect*/,
                    double pixelAspectRatio,
                    const OfxPointD & renderScale,
                    bool blackOutside,
                    OfxRectD *rod)
{
    if ( (rod->x2 <= rod->x1) || (rod->y2 <= rod->y1) ) {
        // empty rod
        
        return;
    }

    // No need to round things up here, we must give the *actual* RoD

    // Without Black Outside, the RoD is not expanded (it used to contain the project, until 2014, but
    // the transformed object may have a size very different from the project size).
    if (blackOutside) {
        // expand the RoD to get at least one black pixel
        double pixelSizeX = pixelAspectRatio / renderScale.x;
        double pixelSizeY = 1. / renderScale.y;
        ofxsFilterExpandRect(pixelSizeX, pixelSizeY, rod);
    }
    assert(rod->x1 <= rod->x2 && rod->y1 <= rod->y2);
}

inline void
ofxsFilterExpandRoI(const OfxRectD &roi,
                    double pixelAspectRatio,
                    const OfxPointD & renderScale,
                    FilterEnum filter,
                    bool doMasking,
                    double mix,
                    OfxRectD *srcRoI)
{
    // No need to round things up here, we must give the *actual* RoI,
    // the host should compute the right image region from it (by rounding it up/down).

    if ( (roi.x2 <= roi.x1) || (roi.y2 <= roi.y1) ) {
        *srcRoI = roi;

        return;
    }

    double pixelSizeX = pixelAspectRatio / renderScale.x;
    double pixelSizeY = 1. / renderScale.y;

    // keep in sync with ofxsFilterSupport
    switch (filter) {
    case eFilterImpulse:
        // nearest neighbor, the exact region is OK
        break;
    case eFilterBox:
        // box filter, the exact region is OK
        break;
    case eFilterBilinear:
    case eFilterCubic:
        // bilinear or cubic, expand by 0.5 pixels
        if (srcRoI->x1 > kOfxFlagInfiniteMin) {
            srcRoI->x1 -= 0.5 * pixelSizeX;
        }
        if (srcRoI->x2 < kOfxFlagInfiniteMax) {
            srcRoI->x2 += 0.5 * pixelSizeX;
        }
        if (srcRoI->y1 > kOfxFlagInfiniteMin) {
            srcRoI->y1 -= 0.5 * pixelSizeY;
        }
        if (srcRoI->y2 < kOfxFlagInfiniteMax) {
            srcRoI->y2 += 0.5 * pixelSizeY;
        }
        break;
    case eFilterKeys:
    case eFilterSimon:
    case eFilterRifman:
    case eFilterMitchell:
    case eFilterParzen:
    case eFilterNotch:
        // bicubic, expand by 1.5 pixels
        if (srcRoI->x1 > kOfxFlagInfiniteMin) {
            srcRoI->x1 -= 1.5 * pixelSizeX;
        }
        if (srcRoI->x2 < kOfxFlagInfiniteMax) {
            srcRoI->x2 += 1.5 * pixelSizeX;
        }
        if (srcRoI->y1 > kOfxFlagInfiniteMin) {
            srcRoI->y1 -= 1.5 * pixelSizeY;
        }
        if (srcRoI->y2 < kOfxFlagInfiniteMax) {
            srcRoI->y2 += 1.5 * pixelSizeY;
        }
        break;
    case eFilterLanczos4:
    case eFilterLanczos6:
    case eFilterSinc4: {
        // 2R taps, expand by R - 0.5 pixels
        const double r = ofxsFilterRadius(filter) - 0.5;
        ofxsFilterExpandRect(r * pixelSizeX, r * pixelSizeY, srcRoI);
        break;
    }
    }
    if ( doMasking || (mix != 1.) ) {
        // for masking or mixing, we also need the source image for that same roi.
        // compute the union of both ROIs
        srcRoI->x1 = (std::min)(srcRoI->x1, roi.x1);
        srcRoI->x2 = (std::max)(srcRoI->x2, roi.x2);
        srcRoI->y1 = (std::min)(srcRoI->y1, roi.y1);
        srcRoI->y2 = (std::max)(srcRoI->y2, roi.y2);
    }
    // (empty for an output region that is all behind the camera of a perspective, e.g. with Impulse)
    assert(srcRoI->x1 <= srcRoI->x2 && srcRoI->y1 <= srcRoI->y2);
} // ofxsFilterExpandRoI
} // OFX

#endif // ifndef openfx_supportext_ofxsFilter_h
