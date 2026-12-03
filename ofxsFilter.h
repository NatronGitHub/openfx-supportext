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
#include <algorithm>
#include <cstddef> // std::ptrdiff_t
#include <climits> // INT_MIN, INT_MAX
#include <type_traits> // std::integral_constant
#include <vector>

#include "ofxsImageEffect.h"
#include "ofxsMacros.h" // OFXS_PI
#include "ofxsMatrix2D.h" // Matrix3x3

namespace OFX {
// GENERIC
#define kParamFilterType "filter"
#define kParamFilterTypeLabel "Filter"
#define kParamFilterTypeHint "Filtering algorithm - some filters may produce values outside of the initial range (*) or modify the values even if there is no movement (+)."
#define kParamFilterClamp "clamp"
#define kParamFilterClampLabel "Clamp"
#define kParamFilterClampHint "Clamp filter output within the original range - useful to avoid negative values in mattes"
#define kParamFilterBlackOutside "black_outside"
#define kParamFilterBlackOutsideLabel "Black outside"
#define kParamFilterBlackOutsideHint "Fill the area outside the source image with black"
#define kParamFilterDownscale "downscaleFiltering"
#define kParamFilterDownscaleLabel "Downscale Filtering"
#define kParamFilterDownscaleHint "How the image is filtered where the transform scales it down, so that the details too small " \
    "for the output blur instead of aliasing. Impulse and Box are not affected. Off in draft renders."
#define kParamFilterDownscaleOptionOff "Off", "Supersample with the bilinear filter.", "off"
#define kParamFilterDownscaleOptionExact "Exact", "Widen the filter by the inverse of the scale (up to 1/16) in each direction " \
    "of the source image. Slow when the scale is small, and with motion blur, whose cost is multiplied by the number of " \
    "samples.", "exact"
#define kParamFilterDownscaleOptionFeline "Feline", "Filter the footprint of each output pixel in the source, an ellipse, with an " \
    "elliptical Gaussian (EWA), approximated by Gaussian samples along its long axis (Feline, McCormack et al. 1999): " \
    "skews, rotations and perspectives are filtered along the directions they stretch and shrink the image. Where the " \
    "image is not scaled down, the filter interpolates it.", "feline"
#define kParamFilterDownscaleOptionGaussian "Gaussian", "Filter with a Gaussian widened by the inverse of the scale in each " \
    "direction of the source image (up to 1/16). Where the image is not scaled down, the filter interpolates it.", "feline"

// The options of Downscale Filtering (kParamFilterDownscale), in their order in the Choice
enum FilterDownscaleEnum
{
    eFilterDownscaleOff = 0, // supersampling (ofxsFilterInterpolate2DSuper)
    eFilterDownscaleExact, // the per-pixel prefilter of the filter (ofxsFilterInterpolate2DPrefilter)
    eFilterDownscaleFeline, // EWA by Feline (labelled Gaussian for the axis-aligned set, where it is one)
};

// Whether a Downscale Filtering value (kParamFilterDownscale) is a FilterDownscaleEnum: check it before the
// cast, as ofxsFilterIsValid (a corrupt project, a buggy host, an option of a later version)
constexpr bool
ofxsFilterDownscaleIsValid(int value)
{
    return (eFilterDownscaleOff <= value) && (value <= eFilterDownscaleFeline);
}

// The options a plug-in describes: Off, Exact and Feline, or, for a plug-in whose transform is always
// axis-aligned (Reformat), Off, Exact and Gaussian: Feline is then the separable Gaussian of the footprint,
// with the same value (a host that concatenates the transform with others, see kFnOfxImageEffectCanTransform,
// may render a transform that is not, which is then Feline)
enum FilterDownscaleSetEnum
{
    eFilterDownscaleSetAll = 0,
    eFilterDownscaleSetAxisAligned,
};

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
constexpr bool
ofxsFilterIsValid(int filter)
{
    return (eFilterImpulse <= filter) && (filter <= eFilterSinc4);
}

// Which filters a Filter parameter lists (ofxsFilterDescribeParamsInterpolate2D): the sinc-based ones
// are appended to the list of the plug-ins that render them.
enum FilterSetEnum
{
    eFilterSetCubic = 0, // Impulse to Notch
    eFilterSetSinc, // Impulse to Notch, then Lanczos4, Lanczos6 and Sinc4
};

// Clamp (kParamFilterClamp): with Clamp, every stage of a render whose kernel has negative weights clamps its
// result, and a stage whose kernel is nonnegative, which cannot overshoot, is not clamped (#304). Each stage
// clamps to the range of the samples it documents (the two nearest ones per pixel, the taps when prefiltered).
// ofxsFilterUsesClamp: whether the filter's kernel has negative weights, so that the stages that use it (per
// pixel, prefiltered, the grid points of Fast Prefiltering) clamp; the filters marked (*) in the Filter list.
// The Keys stage of Fast Prefiltering (OfxsFilterPrefilterGrid) has negative weights whatever the filter.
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
//   false. A render with another stage (the Keys stage of OfxsFilterPrefilterGrid) takes clamp itself;
// - filterSet is the plug-in's Filter list (ofxsFilterDescribeParamsInterpolate2D): with eFilterSetCubic,
//   the sinc-based filters, which it doesn't list, render as Cubic and are not instantiated;
// - a value outside FilterEnum calls nothing.
// Returns whether fn was called: if not, the render must fail with an error message rather than leave its
// output unwritten (Transform3x3Plugin::render, #306). The caller checks the param's int with
// ofxsFilterIsValid before casting it to FilterEnum.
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

#define kFilterImpulse "Impulse", "(nearest neighbor / box) Use original values.", "impulse"
#define kFilterBox "Box", "Integrate the source image over the bounding box of the back-transformed pixel.", "box"
#define kFilterBilinear "Bilinear", "(tent / triangle) Bilinear interpolation between original values.", "bilinear"
#define kFilterCubic "Cubic", "(cubic spline) Some smoothing.", "cubic"
#define kFilterKeys "Keys", "(Catmull-Rom / Hermite spline) Some smoothing, plus minor sharpening (*).", "keys"
#define kFilterSimon "Simon", "Some smoothing, plus medium sharpening (*).", "simon"
#define kFilterRifman "Rifman", "Some smoothing, plus significant sharpening (*).", "rifman"
#define kFilterMitchell "Mitchell", "Some smoothing, plus blurring to hide pixelation (*)(+).", "mitchell"
#define kFilterParzen "Parzen", "(cubic B-spline) Greatest smoothing of all filters (+).", "parzen"
#define kFilterNotch "Notch", "Flat smoothing (which tends to hide moire' patterns) (+).", "notch"
#define kFilterLanczos4 "Lanczos4", "(Lanczos, 4 taps) Some sharpening, useful when scaling down (*).", "lanczos4"
#define kFilterLanczos6 "Lanczos6", "(Lanczos, 6 taps) More sharpening than Lanczos4, useful when scaling down (*).", "lanczos6"
#define kFilterSinc4 "Sinc4", "(sinc, 4 taps) Greatest sharpening of all filters, useful when scaling down (*).", "sinc4"

inline
void
ofxsFilterDescribeParamsInterpolate2D(OFX::ImageEffectDescriptor &desc,
                                      OFX::PageParamDescriptor *page,
                                      bool blackOutsideDefault = true,
                                      FilterSetEnum filterSet = eFilterSetCubic)
{
    // GENERIC PARAMETERS
    //
    {
        OFX::ChoiceParamDescriptor* param = desc.defineChoiceParam(kParamFilterType);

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
        param->setAnimates(true);
#ifdef OFX_EXTENSIONS_NUKE
        param->setLayoutHint(OFX::eLayoutHintNoNewLine, 1);
#endif
        if (page) {
            page->addChild(*param);
        }
    }

    // clamp
    {
        OFX::BooleanParamDescriptor* param = desc.defineBooleanParam(kParamFilterClamp);
        param->setLabel(kParamFilterClampLabel);
        param->setHint(kParamFilterClampHint);
        param->setDefault(false);
        param->setAnimates(true);
#ifdef OFX_EXTENSIONS_NUKE
        param->setLayoutHint(OFX::eLayoutHintNoNewLine, 1);
#endif
        if (page) {
            page->addChild(*param);
        }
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

// The Downscale Filtering choice (kParamFilterDownscale), for the plug-ins whose render uses
// ofxsFilterInterpolate2DPrefilter(): define it right after ofxsFilterDescribeParamsInterpolate2D() (after
// Black Outside), so that the parameters that Nuke also has keep its order (Nuke has no such knob).
// options is eFilterDownscaleSetAll (Off, Exact, Feline) or eFilterDownscaleSetAxisAligned (Off, Exact,
// Gaussian: the same values, Feline labelled as what it is for an axis-aligned transform). defaultValue is
// Off unless given, the supersampling of the versions before this parameter, so that a plug-in that passes
// nothing renders its projects as before; the new versions of a plug-in pass their default (Exact for the
// plug-ins of openfx-misc), the released ones Off. The option indices are
// FilterDownscaleEnum: options are only ever appended. It animates, on purpose: a quality and speed switch
// can change along a shot.
inline
void
ofxsFilterDescribeParamDownscale(OFX::ImageEffectDescriptor &desc,
                                 OFX::PageParamDescriptor *page,
                                 FilterDownscaleEnum defaultValue = eFilterDownscaleOff,
                                 FilterDownscaleSetEnum options = eFilterDownscaleSetAll)
{
    OFX::ChoiceParamDescriptor* param = desc.defineChoiceParam(kParamFilterDownscale);
    param->setLabel(kParamFilterDownscaleLabel);
    param->setHint(kParamFilterDownscaleHint);
    assert(param->getNOptions() == eFilterDownscaleOff);
    param->appendOption(kParamFilterDownscaleOptionOff);
    assert(param->getNOptions() == eFilterDownscaleExact);
    param->appendOption(kParamFilterDownscaleOptionExact);
    assert(param->getNOptions() == eFilterDownscaleFeline);
    if (options == eFilterDownscaleSetAxisAligned) {
        param->appendOption(kParamFilterDownscaleOptionGaussian);
    } else {
        param->appendOption(kParamFilterDownscaleOptionFeline);
    }
    param->setDefault( (int)defaultValue );
    param->setAnimates(true);
    if (page) {
        page->addChild(*param);
    }
}

// Transitional source compatibility, until openfx-misc bumps SupportExt (openfx-misc#493; remove it then):
// openfx-misc master's Reformat still calls the Prefilter Downscaling checkbox's helper. It now describes the
// Downscale Filtering choice, with all its options: defaultValue true (the checkbox on) is Exact, false is
// Off, the checkbox's off.
inline
void
ofxsFilterDescribeParamPrefilter(OFX::ImageEffectDescriptor &desc,
                                 OFX::PageParamDescriptor *page,
                                 bool defaultValue = false)
{
    ofxsFilterDescribeParamDownscale(desc, page, defaultValue ? eFilterDownscaleExact : eFilterDownscaleOff);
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

inline
double
ofxsFilterLinear(double Ic,
                 double In,
                 double d)
{
    return Ic + d * (In - Ic);
}

inline
double
ofxsFilterCubic(double Ic,
                double In,
                double d,
                bool clamp)
{
    double I = Ic + d * d * ( (-3 * Ic + 3 * In ) + d * (2 * Ic - 2 * In ) );

    if (clamp) {
        I = ofxsFilterClampVal(I, Ic, In);
    }

    return I;
}

inline
double
ofxsFilterKeys(double Ip,
               double Ic,
               double In,
               double Ia,
               double d,
               bool clamp)
{
    double I = Ic  + d * ( (-Ip + In ) + d * ( (2 * Ip - 5 * Ic + 4 * In - Ia ) + d * (-Ip + 3 * Ic - 3 * In + Ia ) ) ) / 2;

    if (clamp) {
        I = ofxsFilterClampVal(I, Ic, In);
    }

    return I;
}

inline
double
ofxsFilterSimon(double Ip,
                double Ic,
                double In,
                double Ia,
                double d,
                bool clamp)
{
    double I = Ic  + d * ( (-3 * Ip + 3 * In ) + d * ( (6 * Ip - 9 * Ic + 6 * In - 3 * Ia ) + d * (-3 * Ip + 5 * Ic - 5 * In + 3 * Ia ) ) ) / 4;

    if (clamp) {
        I = ofxsFilterClampVal(I, Ic, In);
    }

    return I;
}

inline
double
ofxsFilterRifman(double Ip,
                 double Ic,
                 double In,
                 double Ia,
                 double d,
                 bool clamp)
{
    double I = Ic  + d * ( (-Ip + In ) + d * ( (2 * Ip - 2 * Ic + In - Ia ) + d * (-Ip + Ic - In + Ia ) ) );

    if (clamp) {
        I = ofxsFilterClampVal(I, Ic, In);
    }

    return I;
}

inline
double
ofxsFilterMitchell(double Ip,
                   double Ic,
                   double In,
                   double Ia,
                   double d,
                   bool clamp)
{
    double I = ( Ip + 16 * Ic + In + d * ( (-9 * Ip + 9 * In ) + d * ( (15 * Ip - 36 * Ic + 27 * In - 6 * Ia ) + d * (-7 * Ip + 21 * Ic - 21 * In + 7 * Ia ) ) ) ) / 18;

    if (clamp) {
        I = ofxsFilterClampVal(I, Ic, In);
    }

    return I;
}

inline
double
ofxsFilterParzen(double Ip,
                 double Ic,
                 double In,
                 double Ia,
                 double d,
                 bool /*clamp*/)
{
    double I = ( Ip + 4 * Ic + In + d * ( (-3 * Ip + 3 * In ) + d * ( (3 * Ip - 6 * Ic + 3 * In ) + d * (-Ip + 3 * Ic - 3 * In + Ia ) ) ) ) / 6;

    // clamp is not necessary for Parzen
    return I;
}

inline
double
ofxsFilterNotch(double Ip,
                double Ic,
                double In,
                double Ia,
                double d,
                bool /*clamp*/)
{
    double I = ( Ip + 2 * Ic + In + d * ( (-2 * Ip + 2 * In ) + d * ( (Ip - Ic - In + Ia ) ) ) ) / 4;

    // clamp is not necessary for Notch
    return I;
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
// Impulse and Box are not kernel filters (0).
inline int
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
    const double ax = std::abs(x);

    if (ax < 1.) {
        return ( (12. - 9. * B - 6. * C) * ax * ax * ax + (-18. + 12. * B + 6. * C) * ax * ax + (6. - 2. * B) ) / 6.;
    }
    if (ax < 2.) {
        return ( (-B - 6. * C) * ax * ax * ax + (6. * B + 30. * C) * ax * ax + (-12. * B - 48. * C) * ax + (8. * B + 24. * C) ) / 6.;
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
        return ofxsFilterBCKernel(0., 0.5, ax);
    case eFilterSimon:
        return ofxsFilterBCKernel(0., 0.75, ax);
    case eFilterRifman:
        return ofxsFilterBCKernel(0., 1., ax);
    case eFilterMitchell:
        return ofxsFilterBCKernel(1. / 3., 1. / 3., ax);
    case eFilterParzen:
        return ofxsFilterBCKernel(1., 0., ax);
    case eFilterNotch:
        return ofxsFilterBCKernel(1.5, -0.25, ax);
    case eFilterLanczos4:
        return (ax < 2.) ? ofxsFilterSinc(ax) * ofxsFilterSinc(ax / 2.) : 0.;
    case eFilterLanczos6:
        return (ax < 3.) ? ofxsFilterSinc(ax) * ofxsFilterSinc(ax / 3.) : 0.;
    case eFilterSinc4:
        return (ax < 2.) ? ofxsFilterSinc(ax) : 0.;
    }

    return 0.;
}

// The 2R weights of a sinc-based filter (R = ofxsFilterSincRadius(filter)) at the taps c-R+1 ... c+R,
// for a sample at c + d (0 <= d <= 1, in pixels from the centre of the tap c). The truncated kernels do
// not sum to 1: the weights are divided by their sum, as in ofxsFilterInterpolate2DPrefilter(), so that a
// constant image is unchanged. This is continuous and symmetric in d, and at an integer position (d = 0 or
// 1) the weights are exactly 1 and 0 (no change without movement, ofxsFilterSinc).
template <FilterEnum filter>
void
ofxsFilterSincWeights(double d,
                      double w[2 * ofxsFilterSincRadius(filter)])
{
    constexpr int R = ofxsFilterSincRadius(filter);
    double sum = 0.;

    for (int k = 0; k < 2 * R; ++k) {
        w[k] = ofxsFilterKernel(filter, d - (k - (R - 1)));
        sum += w[k];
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
///
template <class PIX>
void
ofxsFilterIntegrate1d(const PIX* l, // pointer to data start
                      const size_t nsamples,  // number of samples in the line
                      const size_t stride, // increment from one data point to the next
                      const size_t depth, // dimension of each sample, also the dimension of result vector v
                      const double x1,
                      const double x2,
                      const bool zeroOutside, // if true, outside of the data is zero. If false, use Neumann boundary conditions (outside is the closest data point)
                      float *v) // vector of dimension depth containing the result
{
    assert(x2 >= x1);
    assert(stride >= depth);
    // an interval wholly outside the data: zero, or the closest data point times its length
    // (the code below would add a whole edge pixel, and the Neumann border from the data's end)
    if ( (x2 < 0.) || (nsamples <= x1) ) {
        if (!zeroOutside) {
            const PIX* edge = (x2 < 0.) ? l : &l[(nsamples - 1) * stride];
            for (size_t j = 0; j < depth; ++j) {
                v[j] += edge[j] * static_cast<float>(x2 - x1);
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
            v[j] += l[ifirst * stride + j] * (float)(ifirst-x1);
        }
    }
    // pre-subtract partial first pixel
    if (fracfirst > 0.) {
        for (size_t j = 0; j < depth; ++j) {
            v[j] -= l[ifirst * stride + j] * (float)fracfirst;
        }
    }
    // sum all covered pixels
    for (size_t i = ifirst; i <= ilast; ++i) {
        for (size_t j = 0; j < depth; ++j) {
            v[j] += l[i * stride + j];
        }
    }
    // subtract partial last pixel
    if (fraclast > 0.) {
        for (size_t j = 0; j < depth; ++j) {
            v[j] -= l[ilast * stride + j] * (float)fraclast;
        }
    }
    // end border condition
    if (x2 > nsamples && !zeroOutside) {
        for (size_t j = 0; j < depth; ++j) {
            v[j] += l[ilast * stride + j] * (float)(x2 - nsamples);
        }
    }
}

/// @brief Compute the mean of the signal contained in l, seen as piecewise constant, in the rectangular area delimited by x1, x2, y1, y2.
/// x = 0 corresponds to the left of the first pixel, x = 1 corresponds to the right of the first pixel / left of the second pixel
///
/// Strides are in PIX units. The x stride is positive (OFX pixel bytes are); the y stride is signed, since OFX row
/// bytes may be negative (kOfxImagePropRowBytes), and must not be 0 unless there is a single line.
///
template <class PIX>
void
ofxsFilterIntegrate2d(const PIX* a, // pointer to the first sample of line 0 (not the lowest address if aystride < 0)
                      const size_t awidth,  // width of the array
                      const size_t aheight,  // height of the array
                      const size_t axstride, // increment from one data point to the next (must be >= depth)
                      const std::ptrdiff_t aystride, // increment from one data line to the next (usually awidth * axstride; may be negative, as kOfxImagePropRowBytes, but not 0 unless aheight == 1)
                      const size_t depth, // dimension of each sample, also the dimension of result vector v
                      const OfxRectD& area,
                      const bool zeroOutside, // if true, outside of the data is zero. If false, use Neumann boundary conditions (outside is the closest data point)
                      float *p, // temporary storage of size depth
                      float *v) // vector of dimension depth containing the result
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
         (from.x2 <= from.x1) || (from.y2 <= from.y1) || (to.x2 <= to.x1) || (to.y2 <= to.y1) ) {
        // nothing to draw: an empty source or destination (e.g. an image with empty bounds) would
        // give 0/0 below, and out-of-bounds reads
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
            for (size_t k = 0; k < depth; ++k) {
                v[k] /= vwidth * vheight;
            }
        }
    }
    delete [] p;
}

/////////////////////////////////////////////////
// BOX FILTER END
/////////////////////////////////////////////////


#define OFXS_APPLY4(f, j) double I ## j = f(Ip ## j, Ic ## j, In ## j, Ia ## j, dx, clamp)

#define OFXS_CUBIC2D(f)                                      \
    inline                                           \
    double                                                  \
    f ## 2D (double Ipp, double Icp, double Inp, double Iap, \
             double Ipc, double Icc, double Inc, double Iac, \
             double Ipn, double Icn, double Inn, double Ian, \
             double Ipa, double Ica, double Ina, double Iaa, \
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

#define OFXS_CLAMPXY(m) \
    m ## x = (std::max)( srcImg->getBounds().x1, (std::min)(m ## x, srcImg->getBounds().x2 - 1) ); \
    m ## y = (std::max)( srcImg->getBounds().y1, (std::min)(m ## y, srcImg->getBounds().y2 - 1) )

#define OFXS_GETPIX(i, j) PIX * P ## i ## j = (PIX *)srcImg->getPixelAddress(i ## x, j ## y)

#define OFXS_GETI(i, j)   const double I ## i ## j = ofxsGetPixComp(P ## i ## j, c)

#define OFXS_GETPIX4(i)  OFXS_GETPIX(i, p); OFXS_GETPIX(i, c); OFXS_GETPIX(i, n); OFXS_GETPIX(i, a);

#define OFXS_GETI4(i)    OFXS_GETI(i, p); OFXS_GETI(i, c); OFXS_GETI(i, n); OFXS_GETI(i, a);


#define OFXS_I44         Ipp, Icp, Inp, Iap, \
    Ipc, Icc, Inc, Iac, \
    Ipn, Icn, Inn, Ian, \
    Ipa, Ica, Ina, Iaa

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
    const int cx = ofxsFloorToPixel(fx - 0.5);
    const int cy = ofxsFloorToPixel(fy - 0.5);
    const double dx = (std::max)( 0., (std::min)(fx - 0.5 - cx, 1.) );
    const double dy = (std::max)( 0., (std::min)(fy - 0.5 - cy, 1.) );
    double wx[N];
    double wy[N];

    ofxsFilterSincWeights<filter>(dx, wx);
    ofxsFilterSincWeights<filter>(dy, wy);

    // the taps (cx - R + 1 ... cx + R), clamped to the image without Black Outside. ofxsFloorToPixel()
    // only leaves room for the taps -1 ... +2 in int, so compute them in 64 bits (ES.103) and clamp them
    // to the image (no Black Outside) or to the int range (outside any image: black)
    const OfxRectI& bounds = srcImg->getBounds();
    int tx[N];
    int ty[N];
    for (int k = 0; k < N; ++k) {
        long long x = (long long)cx + k - (R - 1);
        long long y = (long long)cy + k - (R - 1);
        if (!blackOutside) {
            x = (std::max)( (long long)bounds.x1, (std::min)(x, (long long)bounds.x2 - 1) );
            y = (std::max)( (long long)bounds.y1, (std::min)(y, (long long)bounds.y2 - 1) );
        }
        tx[k] = (int)(std::max)( (long long)INT_MIN, (std::min)(x, (long long)INT_MAX) );
        ty[k] = (int)(std::max)( (long long)INT_MIN, (std::min)(y, (long long)INT_MAX) );
    }
    const PIX* P[N][N];
    bool any = false;
    for (int j = 0; j < N; ++j) {
        for (int i = 0; i < N; ++i) {
            P[j][i] = (const PIX*)srcImg->getPixelAddress(tx[i], ty[j]);
            any = any || P[j][i];
        }
    }
    if (!any) {
        for (int c = 0; c < nComponents; ++c) {
            tmpPix[c] = 0;
        }

        return false;
    }
    for (int c = 0; c < nComponents; ++c) {
        double row[N];
        for (int j = 0; j < N; ++j) {
            double I = 0.;
            for (int i = 0; i < N; ++i) {
                I += wx[i] * ofxsGetPixComp(P[j][i], c);
            }
            if (clamp) {
                I = ofxsFilterClampVal(I, ofxsGetPixComp(P[j][R - 1], c), ofxsGetPixComp(P[j][R], c));
            }
            row[j] = I;
        }
        double I = 0.;
        for (int j = 0; j < N; ++j) {
            I += wy[j] * row[j];
        }
        if (clamp) {
            I = ofxsFilterClampVal(I, row[R - 1], row[R]);
        }
        tmpPix[c] = (float)I;
    }

    return true;
} // ofxsFilterInterpolate2DSinc

// note that the center of pixel (0,0) has pixel coordinates (0.5,0.5)
// Transform3x3AxisOf (ofxsTransform3x3Processor.h) repeats its taps, positions and 1D formulas, along x then y, for
// the two-pass render of the axis-aligned transforms (#314), which must give the same output bit for bit: keep
// them in step (functional_transform3x3_paths checks it).
template <class PIX, int nComponents, FilterEnum filter, bool clamp>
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
        int mx = ofxsFloorToPixel(fx);     // don't add 0.5
        int my = ofxsFloorToPixel(fy);     // don't add 0.5

        if (!blackOutside) {
            OFXS_CLAMPXY(m);
        }
        OFXS_GETPIX(m, m);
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

        OFXS_GETPIX(c, c); OFXS_GETPIX(n, c); OFXS_GETPIX(c, n); OFXS_GETPIX(n, n);
        if (Pcc || Pnc || Pcn || Pnn) {
            for (int c = 0; c < nComponents; ++c) {
                OFXS_GETI(c, c); OFXS_GETI(n, c); OFXS_GETI(c, n); OFXS_GETI(n, n);
                if (filter == eFilterBilinear) {
                    double Ic = ofxsFilterLinear(Icc, Inc, dx);
                    double In = ofxsFilterLinear(Icn, Inn, dx);
                    tmpPix[c] = (float)ofxsFilterLinear(Ic, In, dy);
                } else if (filter == eFilterCubic) {
                    double Ic = ofxsFilterCubic(Icc, Inc, dx, clamp);
                    double In = ofxsFilterCubic(Icn, Inn, dx, clamp);
                    tmpPix[c] = (float)ofxsFilterCubic(Ic, In, dy, clamp);
                } else {
                    assert(0);
                }
            }
        } else {
            for (int c = 0; c < nComponents; ++c) {
                tmpPix[c] = 0;
            }
            inside = false;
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

        OFXS_GETPIX4(p); OFXS_GETPIX4(c); OFXS_GETPIX4(n); OFXS_GETPIX4(a);
        if (Ppp || Pcp || Pnp || Pap || Ppc || Pcc || Pnc || Pac || Ppn || Pcn || Pnn || Pan || Ppa || Pca || Pna || Paa) {
            for (int c = 0; c < nComponents; ++c) {
                //double Ipp = get(Ppp,c);, etc.
                OFXS_GETI4(p); OFXS_GETI4(c); OFXS_GETI4(n); OFXS_GETI4(a);
                double I = 0.;
                switch (filter) {
                case eFilterKeys:
                    I = ofxsFilterKeys2D(OFXS_I44, dx, dy, clamp);
                    break;
                case eFilterSimon:
                    I = ofxsFilterSimon2D(OFXS_I44, dx, dy, clamp);
                    break;
                case eFilterRifman:
                    I = ofxsFilterRifman2D(OFXS_I44, dx, dy, clamp);
                    break;
                case eFilterMitchell:
                    I = ofxsFilterMitchell2D(OFXS_I44, dx, dy, clamp);
                    break;
                case eFilterParzen:
                    I = ofxsFilterParzen2D(OFXS_I44, dx, dy, false);
                    break;
                case eFilterNotch:
                    I = ofxsFilterNotch2D(OFXS_I44, dx, dy, false);
                    break;
                default:
                    assert(0);
                }
                tmpPix[c] = (float)I;
            }
        } else {
            for (int c = 0; c < nComponents; ++c) {
                tmpPix[c] = 0;
            }
            inside = false;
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

   The first implementation was interpolating accross scales between supersampled pixels (see OFX_FILTER_SUPERSAMPLING_TRILINEAR below), but since we noticed that using the highest scale produces less moire, and it even costs a bit less (less tests in the processing).

   We also noticed that supersampled pixels don't need to use anything better than bilinear filter. The impulse filter still produces moire, and other filters are overkill or may even produce more moire.

 */

#ifdef DEBUG
#define _DBG_COUNT(x) (x)
#else
#define _DBG_COUNT(x) ( (void)0 )
#endif

// Internal function for supersampling (should never be called by the user)
// note that the center of pixel (0,0) has pixel coordinates (0.5,0.5)
template <class PIX, int nComponents, FilterEnum filter, int subx, int suby>
void
ofxsFilterInterpolate2DSuperInternal(double fx,
                                     double fy,            //!< coordinates of the pixel to be interpolated in srcImg in pixel coordinates
                                     double Jxx, //!< derivative of fx over x
                                     double Jxy, //!< derivative of fx over y
                                     double Jyx, //!< derivative of fy over x
                                     double Jyy, //!< derivative of fy over y
                                     double sx, //!< scale over x as a power of 3
                                     double sy, //!< scale over y as a power of 3
                                     int isx, //!< floor(sx)
                                     int isy,  //!< floor(sy)
                                     const OFX::Image *srcImg, //!< image to be transformed
                                     bool blackOutside,
                                     float *tmpPix) //!< input: interpolated center filter. output: destination pixel in float format
{
    // do supersampling.
    // All values are computed using nearest neighbor interpolation, except for the center value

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
    /// linear version:
    //nisx = 1;
    //for (int p = 0; p < isx; ++p) {
    //    nisx *= 3;
    //}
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

    /// linear version:
    //nisy = 1;
    //for (int p = 0; p < isy; ++p) {
    //    nisy *= 3;
    //}
    assert( nisx == std::pow( (double)3, (double)isx ) && nisy == std::pow( (double)3, (double)isy ) );

    // compute the pixel value at scales (isx,isy) (nsx,isy) (isx,nsy) (nsx,nsy), and interpolate bilinearly using sx,sy
    float *pii = tmpPix;
    float pni[nComponents];
    float pin[nComponents];
    float pnn[nComponents];
#ifdef DEBUG
    int piicount = 1;
    int pnicount = 0;
    int pincount = 0;
    int pnncount = 0;
#endif

    // initialize to value of center pixel
    if (subx) {
        std::copy(tmpPix, tmpPix + nComponents, pni);
        _DBG_COUNT(pnicount = 1);
        if (suby) {
            std::copy(tmpPix, tmpPix + nComponents, pnn);
            _DBG_COUNT(pnncount = 1);
        }
    }
    if (suby) {
        std::copy(tmpPix, tmpPix + nComponents, pin);
        _DBG_COUNT(pincount = 1);
    }

    // accumulate
    for (int y = -nisy / 2; y <= nisy / 2; ++y) {
        for (int x = -nisx / 2; x <= nisx / 2; ++x) {
            // subsample position
            double sfx = fx + (Jxx * x) / nisx + (Jxy * y) / nisy;
            double sfy = fy + (Jyx * x) / nisx + (Jyy * y) / nisy;
            if ( (x != 0) || (y != 0) ) { // center pixel was already accumulated
                float tmp[nComponents];
                ofxsFilterInterpolate2D<PIX, nComponents, filter, false>(sfx, sfy, srcImg, blackOutside, tmp);
                for (int c = 0; c < nComponents; ++c) {
                    pii[c] += tmp[c];
                    _DBG_COUNT( piicount += (c == 0) );
                    // other scales
                    if (subx) {
                        pni[c] += tmp[c];
                        _DBG_COUNT( pnicount += (c == 0) );
                        if (suby) {
                            pnn[c] += tmp[c];
                            _DBG_COUNT( pnncount += (c == 0) );
                        }
                    }
                    if (suby) {
                        pin[c] += tmp[c];
                        _DBG_COUNT( pincount += (c == 0) );
                    }
                }
            }
            // subsamples from next scales
            for (int j = -suby; j <= suby; ++j) {
                for (int i = -subx; i <= subx; ++i) {
                    if ( (i != 0) || (j != 0) ) { // center subsample was already accumulated
                        double subfx = sfx + (Jxx * i) / (nisx * 3) + (Jxy * j) / (nisy * 3);
                        double subfy = sfy + (Jyx * i) / (nisx * 3) + (Jyy * j) / (nisy * 3);
                        {
                            float tmp[nComponents];
                            ofxsFilterInterpolate2D<PIX, nComponents, filter, false>(subfx, subfy, srcImg, blackOutside, tmp);
                            for (int c = 0; c < nComponents; ++c) {
                                // other scales
                                if (subx) {
                                    if (j == 0) {
                                        pni[c] += tmp[c];
                                        _DBG_COUNT( pnicount += (c == 0) );
                                    }
                                    if (suby) {
                                        pnn[c] += tmp[c];
                                        _DBG_COUNT( pnncount += (c == 0) );
                                    }
                                }
                                if (suby) {
                                    if (i == 0) {
                                        pin[c] += tmp[c];
                                        _DBG_COUNT( pincount += (c == 0) );
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // divide by number of values
    int insamples = nisx * nisy;

#ifdef DEBUG
    assert(piicount == insamples);
    if (subx) {
        assert(pnicount == insamples * 3);
        if (suby) {
            assert(pnncount == insamples * 9);
        }
    }
    if (suby) {
        assert(pincount == insamples * 3);
    }
#endif

    for (int c = 0; c < nComponents; ++c) {
        pii[c] /= insamples;
        if (subx) {
            pni[c] /= insamples * 3;
            if (suby) {
                pnn[c] /= insamples * 9;
            }
        }
        if (suby) {
            pin[c] /= insamples * 3;
        }
    }
    if (subx) {
        // interpolate linearly over sx
        float alpha = (float)(sx - isx);
        for (int c = 0; c < nComponents; ++c) {
            pii[c] = pii[c] + alpha * (pni[c] - pii[c]);
        }
        if (suby) {
            for (int c = 0; c < nComponents; ++c) {
                pin[c] = pin[c] + alpha * (pnn[c] - pin[c]);
            }
        }
    }
    if (suby) {
        // interpolate linearly over sy
        float alpha = (float)(sy - isy);
        for (int c = 0; c < nComponents; ++c) {
            pii[c] = pii[c] + alpha * (pin[c] - pii[c]);
        }
    }

    // pii is actually an alias to tmpPix, so everything is done
} // ofxsFilterInterpolate2DSuperInternal

#undef _DBG_COUNT

inline bool
ofxsFilterOutside(double x,
                  double y,
                  const OfxRectI &bounds)
{
    return x < bounds.x1 || bounds.x2 <= x || y < bounds.y1 || bounds.y2 <= y;
}

// Interpolation using the given filter and supersampling for minification
// note that the center of pixel (0,0) has pixel coordinates (0.5,0.5)
template <class PIX, int nComponents, FilterEnum filter, bool clamp>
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
        ofxsFilterInterpolate2D<PIX,nComponents,filter,clamp>(fx, fy, srcImg, blackOutside, tmpPix);

        return;
    }
    if (filter == eFilterBox) {
        for (int c = 0; c < nComponents; ++c) {
            tmpPix[c] = 0.;
        }
        // Box filter is a special case:
        // 1- compute the bounding box of the backtransformed pixel
        // 2- integrate the input image over this bounding box
        //
        //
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
        if (x2 <= x1 || y2 <= y1) {
            // empty pixel
            ofxsFilterInterpolate2D<PIX,nComponents,filter,clamp>(fx, fy, srcImg, blackOutside, tmpPix);

            return;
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

        return;
    }
    // first, compute the center value
    bool inside = ofxsFilterInterpolate2D<PIX, nComponents, filter, clamp>(fx, fy, srcImg, blackOutside, tmpPix);

    if (!inside) {
        // Center of the pixel is outside.
        // no supersampling if we're outside (we don't want to supersample black and transparent areas)
        // ... but we still have to check wether the entire pixel is outside
        const OfxRectI &bounds = srcImg->getBounds();
        // we check the four corners of the pixel
        if ( ofxsFilterOutside(fx - Jxx * 0.5 - Jxy * 0.5, fy - Jyx * 0.5 - Jyy * 0.5, bounds) &&
             ofxsFilterOutside(fx + Jxx * 0.5 - Jxy * 0.5, fy + Jyx * 0.5 - Jyy * 0.5, bounds) &&
             ofxsFilterOutside(fx - Jxx * 0.5 + Jxy * 0.5, fy - Jyx * 0.5 + Jyy * 0.5, bounds) &&
             ofxsFilterOutside(fx + Jxx * 0.5 + Jxy * 0.5, fy + Jyx * 0.5 + Jyy * 0.5, bounds) ) {
            return;
        }
    }

    double dx = Jxx * Jxx + Jyx * Jyx; // squared norm of the derivative over x
    double dy = Jxy * Jxy + Jyy * Jyy; // squared norm of the derivative over x

    if ( (dx <= 1.) && (dy <= 1.) ) {
        // no minificationin either direction, means no supersampling
        return;
    }

    // maximum scale is 4, which is 81x81 pixels for a scale factor < 1/81
    // rather than taking sqrt(dx), we divide its log by 2
    double sx = (dx <= 1.) ? 0. : (std::min)(std::log(dx) / ( 2 * std::log(3.) ), 4.); // scale over x as a power of 3
    double sy = (dy <= 1.) ? 0. : (std::min)(std::log(dy) / ( 2 * std::log(3.) ), 4.); // scale over y as a power of 3
//#define OFX_FILTER_SUPERSAMPLING_TRILINEAR
#ifdef OFX_FILTER_SUPERSAMPLING_TRILINEAR
    // produces artifacts
    int isx = std::floor(sx);
    int isy = std::floor(sy);
    int subx = (sx > isx);
    int suby = (sy > isy);

    // we use bilinear filtering for the supersamples (except for the center point).
    if (subx) {
        if (suby) {
            return ofxsFilterInterpolate2DSuperInternal<PIX, nComponents, eFilterBilinear, true, true>(fx, fy, Jxx, Jxy, Jyx, Jyy, sx, sy, isx, isy, srcImg, blackOutside, tmpPix);
        } else {
            return ofxsFilterInterpolate2DSuperInternal<PIX, nComponents, eFilterBilinear, true, false>(fx, fy, Jxx, Jxy, Jyx, Jyy, sx, sy, isx, isy, srcImg, blackOutside, tmpPix);
        }
    } else {
        if (suby) {
            return ofxsFilterInterpolate2DSuperInternal<PIX, nComponents, eFilterBilinear, false, true>(fx, fy, Jxx, Jxy, Jyx, Jyy, sx, sy, isx, isy, srcImg, blackOutside, tmpPix);
        } else {
            return ofxsFilterInterpolate2DSuperInternal<PIX, nComponents, eFilterBilinear, false, false>(fx, fy, Jxx, Jxy, Jyx, Jyy, sx, sy, isx, isy, srcImg, blackOutside, tmpPix);
        }
    }
#else
    // always use the supersampled data
    // produces less artifacts, costs less
    // the problem is that sx = 1.0001 is supersampled, which gives a result very different from sx=1
    //int isx = std::ceil(sx);
    //int isy = std::ceil(sy);
    // This is why we prefer rounding. The jump will be at sx=sqrt(3)=1.732.
    // This produces quicker renders too, since we supersample less.
    // sx, sy are in [0, 4], or NaN for a NaN Jacobian (then no supersampling, instead of an
    // undefined int conversion)
    int isx = (sx >= 0.) ? (int)std::ceil(sx-0.5) : 0;
    int isy = (sy >= 0.) ? (int)std::ceil(sy-0.5) : 0;

    return ofxsFilterInterpolate2DSuperInternal<PIX, nComponents, eFilterBilinear, false, false>(fx, fy, Jxx, Jxy, Jyx, Jyy, isx, isy, isx, isy, srcImg, blackOutside, tmpPix);
#endif
} // ofxsFilterInterpolate2DSuper

// The largest widening of the kernel by ofxsFilterInterpolate2DPrefilter() (a scale of 1/16): at most
// 2 * R * 16 + 1 taps in each direction, R = 3 for Lanczos6 (the largest radius).
constexpr double kOfxsFilterPrefilterMaxWidth = 16.;

// An upper bound of the widths of ofxsFilterInterpolate2DPrefilter() for the inverse transform H (in
// pixel coordinates, from the output to the source) at the output points in dstRect (in the output pixel
// coordinates of H), in [1, kOfxsFilterPrefilterMaxWidth]. Exact for an affine H (its derivative is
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
                               const OfxRectD& dstRect)
{
    const double cap = kOfxsFilterPrefilterMaxWidth;
    double wx = cap;
    double wy = cap;

    if ( (H(2,0) == 0.) && (H(2,1) == 0.) && (H(2,2) != 0.) ) {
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

// The width clamped to [1, kOfxsFilterPrefilterMaxWidth] (1 for a NaN).
inline double
ofxsFilterPrefilterClampWidth(double w)
{
    return (w > 1.) ? (std::min)(w, kOfxsFilterPrefilterMaxWidth) : 1.;
}

// The taps of ofxsFilterInterpolate2DPrefilter() along one axis of the source image.
struct OfxsFilterPrefilterTaps
{
    int first; // the pixel of the first tap
    int n; // the number of taps
    bool black; // a tap is black (outside the bounds)
    double k[kOfxsFilterPrefilterMaxTaps]; // the weights, normalised (they sum to 1)
    int index[kOfxsFilterPrefilterMaxTaps]; // the pixel of each tap from the start of the bounds, or -1 (black)
};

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
    const int n = (std::min)( ofxsFloorToPixel(f - 0.5 + radius * w) - i1 + 1, kOfxsFilterPrefilterMaxTaps );
    double sum = 0.;
    for (int i = 0; i < n; ++i) {
        taps->k[i] = ofxsFilterKernel(filter, (i1 + i + 0.5 - f) / w);
        sum += taps->k[i];
    }
    taps->first = i1;
    taps->n = n;
    taps->black = false;
    if ( (n <= 0) || (sum == 0.) ) {
        return false;
    }
    for (int i = 0; i < n; ++i) {
        const int x = i1 + i;
        const int xs = ( !blackOutside || (r1 <= x && x < r2) ) ? (std::max)( b1, (std::min)(x, b2 - 1) ) : x;
        const bool in = (b1 <= xs) && (xs < b2);
        taps->index[i] = in ? xs - b1 : -1;
        taps->black |= !in;
        taps->k[i] /= sum;
    }

    return true;
}

// The same, for a filter known at run time (OfxsFilterPrefilterSeparable and OfxsFilterPrefilterGrid
// compute their taps once per line, position or grid point): a switch to the compile-time versions, so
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

// Interpolation using the given filter, with its kernel widened by the inverse of the scale where the
// transform scales the image down (prefiltering), instead of the bilinear supersampling of
// ofxsFilterInterpolate2DSuper(): the output pixel is the weighted mean of the source pixels under the
// widened kernel, separable along the axes of the source image. The width in x is the derivative of fx
// (the norm of (Jxx, Jxy)), in y the one of fy, clamped to [1, kOfxsFilterPrefilterMaxWidth]; where the
// transform does not scale down (both widths are 1), this is ofxsFilterInterpolate2D().
// Impulse and Box are not kernel filters: they use ofxsFilterInterpolate2DSuper().
// With clamp, the result is clamped to the range of the source pixels under the kernel.
// Cost: (2 R wx) (2 R wy) taps per output pixel, R the filter radius (ofxsFilterRadius: 1 for Bilinear and
// Cubic, 2 for the bicubic filters, Lanczos4 and Sinc4, 3 for Lanczos6): about a pass of that filter over
// the source at full resolution. That is cheap for Cubic and heavy for Lanczos6 at a big downscale: for
// example, a single-threaded 1920x1080 float RGBA output at scale 1/10 took about 0.4 s with Cubic, 4 s
// with Lanczos6 and 1.3 s supersampled (Apple M5 Pro, 2026). Transform3x3 renders the scale-only and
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
                                 float *tmpPix) //!< destination pixel in float format
{
    if ( (filter == eFilterImpulse) || (filter == eFilterBox) || !srcImg || !srcImg->getPixelData() ) {
        ofxsFilterInterpolate2DSuper<PIX, nComponents, filter, clamp>(fx, fy, Jxx, Jxy, Jyx, Jyy, srcImg, blackOutside, tmpPix);

        return;
    }
    const double wx = ofxsFilterPrefilterWidth(Jxx, Jxy);
    const double wy = ofxsFilterPrefilterWidth(Jyx, Jyy);
    if ( !(wx > 1.) && !(wy > 1.) ) {
        // no downscaling (or a NaN derivative)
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
    const int nx = tx.n;
    const int ny = ty.n;
    const double* kx = tx.k;
    const double* ky = ty.k;

    // the output is sum_j ky[j] * (sum_i kx[i] * p(i, j)), row by row. The taps outside the bounds are
    // black (a zero sample): their offset in a row is -1, and their row has no pointer
    const char* data = (const char*)srcImg->getPixelData();
    const std::ptrdiff_t rowBytes = srcImg->getRowBytes();
    const PIX* rows[kOfxsFilterPrefilterMaxTaps];
    int offsets[kOfxsFilterPrefilterMaxTaps];
    const bool black = tx.black || ty.black;
    for (int j = 0; j < ny; ++j) {
        rows[j] = (ty.index[j] >= 0) ? (const PIX*)(data + ty.index[j] * rowBytes) : NULL;
    }
    for (int i = 0; i < nx; ++i) {
        offsets[i] = (tx.index[i] >= 0) ? tx.index[i] * nComponents : -1;
    }
    double acc[nComponents];
    double vmin[nComponents];
    double vmax[nComponents];
    for (int c = 0; c < nComponents; ++c) {
        acc[c] = 0.;
        vmin[c] = black ? 0. : HUGE_VAL; // a black tap is a zero sample of the clamp range
        vmax[c] = black ? 0. : -HUGE_VAL;
    }
    bool any = false;
    if ( (bounds.x1 <= tx.first) && (tx.first + nx <= bounds.x2) && (bounds.y1 <= ty.first) && (ty.first + ny <= bounds.y2) ) {
        // the whole footprint is inside the bounds (the usual case), so no tap is clamped: consecutive
        // pixels in each row
        any = true;
        for (int j = 0; j < ny; ++j) {
            const PIX* p = rows[j] + offsets[0];
            // two partial sums (even and odd taps), to break the dependency chain of the additions
            double r0[nComponents];
            double r1[nComponents];
            for (int c = 0; c < nComponents; ++c) {
                r0[c] = 0.;
                r1[c] = 0.;
            }
            int i = 0;
            for (; i + 1 < nx; i += 2) {
                for (int c = 0; c < nComponents; ++c) {
                    r0[c] += kx[i] * p[i * nComponents + c];
                    r1[c] += kx[i + 1] * p[(i + 1) * nComponents + c];
                }
            }
            if (i < nx) {
                for (int c = 0; c < nComponents; ++c) {
                    r0[c] += kx[i] * p[i * nComponents + c];
                }
            }
            for (int c = 0; c < nComponents; ++c) {
                acc[c] += ky[j] * (r0[c] + r1[c]);
            }
            if (clamp) {
                for (int i = 0; i < nx * nComponents; ++i) {
                    const int c = i % nComponents;
                    vmin[c] = (std::min)(vmin[c], (double)p[i]);
                    vmax[c] = (std::max)(vmax[c], (double)p[i]);
                }
            }
        }
    } else {
        for (int j = 0; j < ny; ++j) {
            const PIX* row = rows[j];
            if (!row) {
                continue;
            }
            double r[nComponents];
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
                    r[c] += kx[i] * p[c];
                    if (clamp) {
                        vmin[c] = (std::min)(vmin[c], (double)p[c]);
                        vmax[c] = (std::max)(vmax[c], (double)p[c]);
                    }
                }
            }
            for (int c = 0; c < nComponents; ++c) {
                acc[c] += ky[j] * r[c];
            }
        }
    }
    for (int c = 0; c < nComponents; ++c) {
        double I = any ? acc[c] : 0.;
        if (clamp && any) {
            I = (std::max)( vmin[c], (std::min)(I, vmax[c]) );
        }
        tmpPix[c] = (float)I;
    }
} // ofxsFilterInterpolate2DPrefilter

// ofxsFilterInterpolate2DPrefilter() for a filter known at run time: the per-pixel fallback of
// OfxsFilterPrefilterSeparable and OfxsFilterPrefilterGrid, which are not templated on the filter. These
// are the instantiations that Transform3x3Processor's per-pixel render uses anyway.
template <class PIX, int nComponents, bool clamp>
void
ofxsFilterInterpolate2DPrefilterOf(FilterEnum filter,
                                   double fx,
                                   double fy,
                                   double Jxx,
                                   double Jxy,
                                   double Jyx,
                                   double Jyy,
                                   const OFX::Image *srcImg,
                                   bool blackOutside,
                                   float *tmpPix)
{
    switch (filter) {
#define OFXS_FILTER_CASE(F) \
    case F: \
        ofxsFilterInterpolate2DPrefilter<PIX, nComponents, F, clamp>(fx, fy, Jxx, Jxy, Jyx, Jyy, srcImg, blackOutside, tmpPix); \
        break;
    OFXS_FILTER_CASE(eFilterImpulse) OFXS_FILTER_CASE(eFilterBox) OFXS_FILTER_CASE(eFilterBilinear)
    OFXS_FILTER_CASE(eFilterCubic) OFXS_FILTER_CASE(eFilterKeys) OFXS_FILTER_CASE(eFilterSimon)
    OFXS_FILTER_CASE(eFilterRifman) OFXS_FILTER_CASE(eFilterMitchell) OFXS_FILTER_CASE(eFilterParzen)
    OFXS_FILTER_CASE(eFilterNotch) OFXS_FILTER_CASE(eFilterLanczos4) OFXS_FILTER_CASE(eFilterLanczos6)
    OFXS_FILTER_CASE(eFilterSinc4)
#undef OFXS_FILTER_CASE
    }
}

// The same, with Clamp known at run time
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
                                   float *tmpPix)
{
    if (clamp) {
        ofxsFilterInterpolate2DPrefilterOf<PIX, nComponents, true>(filter, fx, fy, Jxx, Jxy, Jyx, Jyy, srcImg, blackOutside, tmpPix);
    } else {
        ofxsFilterInterpolate2DPrefilterOf<PIX, nComponents, false>(filter, fx, fy, Jxx, Jxy, Jyx, Jyy, srcImg, blackOutside, tmpPix);
    }
}

// The source position (fx, fy) of the centre of the output pixel (x, y) for the inverse transform H (in
// pixel coordinates, from the output to the source), and the derivatives J = (dfx/dx, dfx/dy, dfy/dx,
// dfy/dy) that ofxsFilterInterpolate2DPrefilter() and ofxsFilterInterpolate2DSuper() take, as
// Transform3x3Processor renders: false where the point is at infinity or behind the camera (z <= 0; a
// NaN z is not, and gives NaN coordinates). The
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
    // the coordinates of the center of the pixel
    const OFX::Point3D p( (double)x + 0.5, (double)y + 0.5, 1. );
    const OFX::Point3D t = H * p;
    if (t.z <= 0.) {
        return false;
    }
    *fx = t.z != 0 ? t.x / t.z : t.x;
    *fy = t.z != 0 ? t.y / t.z : t.y;
    bool xinside = (bounds.x1 <= *fx + 0.5 && *fx - 0.5 < bounds.x2);
    bool yinside = (bounds.y1 <= *fy + 0.5 && *fy - 0.5 < bounds.y2);
    if ( blackOutside && !(xinside && yinside) ) {
        xinside = yinside = false;
    }
    const double zz = t.z * t.z;
    J[0] = (xinside && zz != 0.) ? (H(0,0) * t.z - t.x * H(2,0)) / zz : 0.;
    J[1] = (xinside && zz != 0.) ? (H(0,1) * t.z - t.x * H(2,1)) / zz : 0.;
    J[2] = (yinside && zz != 0.) ? (H(1,0) * t.z - t.y * H(2,0)) / zz : 0.;
    J[3] = (yinside && zz != 0.) ? (H(1,1) * t.z - t.y * H(2,1)) / zz : 0.;

    return true;
}

// True if the inverse transform H only scales and translates along the axes: then fx depends on x only and
// fy on y only, bit for bit (the other terms are 0).
inline bool
ofxsFilterIsAxisAligned(const OFX::Matrix3x3& H)
{
    return (H(0,1) == 0.) && (H(1,0) == 0.) && (H(2,0) == 0.) && (H(2,1) == 0.);
}

// True if the inverse transform H swaps the axes, then scales and translates (a rotation by 90 or 270
// degrees, with or without flips): then fx depends on y only and fy on x only, bit for bit.
inline bool
ofxsFilterIsAxisSwapped(const OFX::Matrix3x3& H)
{
    return (H(0,0) == 0.) && (H(1,1) == 0.) && (H(2,0) == 0.) && (H(2,1) == 0.);
}

// True if OfxsFilterPrefilterSeparable renders the transform H: it is axis-aligned or swaps the axes.
inline bool
ofxsFilterPrefilterIsSeparable(const OFX::Matrix3x3& H)
{
    return ofxsFilterIsAxisAligned(H) || ofxsFilterIsAxisSwapped(H);
}

// Where OfxsFilterPrefilterSeparable and OfxsFilterPrefilterGrid write their output: rows of float pixels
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

// Prefilter Downscaling (ofxsFilterInterpolate2DPrefilter) of a window of the output, for a transform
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
// rendered by ofxsFilterInterpolate2DPrefilter() itself. Its memory, about (2 R w + 1) doubles per
// position on a line plus one line of the source in doubles (three with clamp), is per object: use one
// per thread.
template <class PIX, int nComponents>
class OfxsFilterPrefilterSeparable
{
public:
    // srcImg has pixel data, ofxsFilterPrefilterIsSeparable(H), filter is a kernel filter (not Impulse
    // or Box); clamp is the plug-in's Clamp
    OfxsFilterPrefilterSeparable(const OFX::Matrix3x3& H,
                                 const OFX::Image* srcImg,
                                 bool blackOutside,
                                 FilterEnum filter,
                                 bool clamp,
                                 const OfxRectI& window)
        : _H(H)
        , _swapped( !ofxsFilterIsAxisAligned(H) )
        , _srcImg(srcImg)
        , _blackOutside(blackOutside)
        , _filter(filter)
        , _clamp( clamp && ofxsFilterUsesClamp(filter) )
        , _window(window)
        , _bounds( srcImg->getBounds() )
        , _rod( srcImg->getRegionOfDefinition() )
        , _line1(0)
        , _line2(0)
    {
        assert( ofxsFilterPrefilterIsSeparable(H) && srcImg->getPixelData() && (filter != eFilterImpulse) && (filter != eFilterBox) );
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
            if ( ofxsFilterTransformPixel(H, _swapped ? 0 : p, _swapped ? p : 0, _bounds, false, &fx, &fy, J) &&
                 ofxsFilterPrefilterTaps(_filter, fx, ofxsFilterPrefilterClampWidth( ofxsFilterPrefilterWidth(J[0], J[1]) ),
                                                 blackOutside, _bounds.x1, _bounds.x2, _rod.x1, _rod.x2, &t) ) {
                tp.start = (int)_k.size();
                tp.n = t.n;
                tp.black = t.black;
                for (int i = 0; i < t.n; ++i) {
                    _k.push_back(t.k[i]);
                    _index.push_back(t.index[i]);
                    if (t.index[i] >= 0) {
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
        _v.resize(n);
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
        {
            double fx, fy, J[4];
            lineOk = ofxsFilterTransformPixel(_H, _swapped ? l : p1, _swapped ? p1 : l, _bounds, false, &fx, &fy, J) &&
                     ofxsFilterPrefilterTaps(_filter, fy, ofxsFilterPrefilterClampWidth( ofxsFilterPrefilterWidth(J[2], J[3]) ),
                                                     _blackOutside, _bounds.y1, _bounds.y2, _rod.y1, _rod.y2, &ty);
        }
        bool line = false; // the vertical pass is done
        bool anyRow = false; // a tap row is inside the bounds
        for (int p = p1; p < p2; ++p) {
            const int x = _swapped ? l : p;
            const int y = _swapped ? p : l;
            float* tmpPix = &_out[( (size_t)(p - p1) * block + k ) * nComponents];
            double fx, fy, J[4];
            if ( !ofxsFilterTransformPixel(_H, x, y, _bounds, _blackOutside, &fx, &fy, J) ) {
                for (int c = 0; c < nComponents; ++c) {
                    tmpPix[c] = 0.f;
                }
                continue;
            }
            const Taps& tp = _taps[p - p1];
            // the derivatives were zeroed (Black Outside) or the pixel is not scaled down: the
            // per-pixel render, as well as where there is no tap
            if ( !lineOk || (tp.start < 0) ||
                 ( !( ofxsFilterPrefilterWidth(J[0], J[1]) > 1. ) && !( ofxsFilterPrefilterWidth(J[2], J[3]) > 1. ) ) ) {
                ofxsFilterInterpolate2DPrefilterOf<PIX, nComponents>(_filter, _clamp, fx, fy, J[0], J[1], J[2], J[3], _srcImg, _blackOutside, tmpPix);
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
            for (int c = 0; c < nComponents; ++c) {
                acc[c] = 0.;
                vmin[c] = black ? 0. : HUGE_VAL; // a black tap is a zero sample of the clamp range
                vmax[c] = black ? 0. : -HUGE_VAL;
            }
            bool anyCol = false;
            for (int i = 0; i < tp.n; ++i) {
                if (index[i] < 0) {
                    continue;
                }
                anyCol = true;
                const size_t o = (size_t)(index[i] - _line1) * nComponents;
                for (int c = 0; c < nComponents; ++c) {
                    acc[c] += k[i] * _v[o + c];
                }
            }
            if (_clamp) {
                for (int i = 0; i < tp.n; ++i) {
                    if (index[i] < 0) {
                        continue;
                    }
                    const size_t o = (size_t)(index[i] - _line1) * nComponents;
                    for (int c = 0; c < nComponents; ++c) {
                        vmin[c] = (std::min)(vmin[c], _vmin[o + c]);
                        vmax[c] = (std::max)(vmax[c], _vmax[o + c]);
                    }
                }
            }
            const bool any = anyRow && anyCol;
            for (int c = 0; c < nComponents; ++c) {
                double I = any ? acc[c] : 0.;
                if (_clamp && any) {
                    I = (std::max)( vmin[c], (std::min)(I, vmax[c]) );
                }
                tmpPix[c] = (float)I;
            }
        }
    }

    // the line: the sum of the tap rows weighted by ty.k, and their range (clamp); false if no tap
    // row is inside the bounds
    bool verticalPass(const OfxsFilterPrefilterTaps& ty)
    {
        const int n = (_line2 - _line1) * nComponents;
        std::fill(_v.begin(), _v.end(), 0.);
        if (_clamp) {
            std::fill(_vmin.begin(), _vmin.end(), HUGE_VAL);
            std::fill(_vmax.begin(), _vmax.end(), -HUGE_VAL);
        }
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
                double* v = &_v[0];
                for (int i = i0; i < i1; ++i) {
                    v[i] += kj * row[i];
                }
                if (_clamp) {
                    for (int i = i0; i < i1; ++i) {
                        _vmin[i] = (std::min)(_vmin[i], (double)row[i]);
                        _vmax[i] = (std::max)(_vmax[i], (double)row[i]);
                    }
                }
            }
        }

        return any;
    }

    struct Taps
    {
        int start; // the first tap in _k and _index, or -1 if no tap
        int n;
        bool black;
    };

    const OFX::Matrix3x3 _H;
    const bool _swapped; // the transform swaps the axes (ofxsFilterIsAxisSwapped): the lines are columns
    const OFX::Image* const _srcImg;
    const bool _blackOutside;
    const FilterEnum _filter; // a kernel filter (not Impulse or Box)
    const bool _clamp; // clamp to the range of the taps (Clamp, and the filter's kernel has negative weights)
    const OfxRectI _window;
    const OfxRectI _bounds;
    const OfxRectI _rod;
    std::vector<Taps> _taps; // the taps along x of the positions on a line
    std::vector<double> _k; // their weights
    std::vector<int> _index; // their taps (see OfxsFilterPrefilterTaps::index)
    int _line1; // the source columns of the line [_line1, _line2), from the start of the bounds
    int _line2;
    std::vector<double> _v; // the line
    std::vector<double> _vmin; // its range (clamp)
    std::vector<double> _vmax;
    std::vector<float> _out; // the output of a line, or of a block of columns when swapped
};

// The tolerance of OfxsFilterPrefilterGrid on the prefilter widths of a pixel, relative to its tile's.
constexpr double kOfxsFilterPrefilterGridWidthTolerance = 0.05;

// The smallest area scale-down (wx wy) of a tile for which OfxsFilterPrefilterGrid interpolates with
// this filter, or HUGE_VAL for never. Below it, the exact render was as fast or faster, and the prefiltered
// image keeps details that 2 grid points per width do not interpolate well (up to 12% of the range on
// white noise near a scale of 1):
// - Bilinear and Cubic (radius 1): never (it was only 0.7 to 1.3 times as fast);
// - the bicubic filters (Keys to Notch): 16, a scale of 1/4 (0.9 times as fast at 1/2, 1.5 to 2 at 1/10);
// - Lanczos and Sinc: 4, a scale of 1/2 (1.3 to 1.9 times as fast at 1/2, 2.3 to 2.9 at 1/10).
inline double
ofxsFilterPrefilterGridMinArea(FilterEnum filter)
{
    switch (filter) {
    case eFilterKeys:
    case eFilterSimon:
    case eFilterRifman:
    case eFilterMitchell:
    case eFilterParzen:
    case eFilterNotch:
        return 16.;
    case eFilterLanczos4:
    case eFilterLanczos6:
    case eFilterSinc4:
        return 4.;
    case eFilterImpulse:
    case eFilterBox:
    case eFilterBilinear:
    case eFilterCubic:
        break;
    }

    return HUGE_VAL;
}

// How far from its source position an OfxsFilterPrefilterGrid pixel whose prefilter width is at most w
// (clamped) reads the source, in source pixels, for a filter of radius R: (R + 1) times its tile's width,
// which is at most w / (1 - kOfxsFilterPrefilterGridWidthTolerance). ofxsFilterInterpolate2DPrefilter()
// reads up to R w.
inline double
ofxsFilterPrefilterGridReach(int radius,
                             double w)
{
    return (radius + 1) * w / (1. - kOfxsFilterPrefilterGridWidthTolerance);
}

// Fast Prefiltering: an approximation of ofxsFilterInterpolate2DPrefilter() for the transforms that are
// not separable (ofxsFilterPrefilterIsSeparable: rotations, skews, perspective), where the weights are not shared by the pixels of a row
// or column. The output is rendered by tiles of at most kTile x kTile pixels. In a tile, the prefilter
// widths (wx, wy) are those of the tile's centre, and the prefiltered source is computed exactly (the
// same taps and weights) at the points (n gx, m gy) of a grid of spacing (gx, gy) = (wx, wy) / 2, in two
// passes per grid row (as OfxsFilterPrefilterSeparable). Each output pixel is the Keys (Catmull-Rom)
// bicubic interpolation of the 4x4 grid points around its source position; with Clamp (see
// ofxsFilterUsesClamp), the grid points are clamped to the range of their taps if the filter's kernel has
// negative weights, and the pixel to the range of its 16 grid points with every filter. There are
// 4 grid points per output pixel, which costs about 4 R wx wy + 8 R wx + 16 taps per output pixel (R the
// filter radius) instead of (2 R wx) (2 R wy). The prefiltered image is band-limited at about 1 / (2 w)
// cycles per source pixel, so that 2 grid points per width interpolate it closely: the error is about
// 1e-3 of the range, RMS, on a photograph, and 2 to 6% at the worst pixels (see issue #280). With a
// perspective, the widths vary over the tile: the pixels whose widths differ by more than
// kOfxsFilterPrefilterGridWidthTolerance from the tile's are rendered exactly, which bounds the change
// of blur between tiles. The tiles scaled down by less than ofxsFilterPrefilterGridMinArea() in area, and
// the pixels whose derivatives are 0 (outside the source with Black Outside, see
// ofxsFilterTransformPixel) or that are not scaled down are rendered by
// ofxsFilterInterpolate2DPrefilter() itself. The output only depends on the pixel and on its tile, not
// on the render window or threads: renderTiles renders the tiles at multiples of kTile. Each grid point
// reaches up to 2 (gx, gy) = (wx, wy) beyond the exact footprint (R wx, R wy): the RoI must cover it
// (ofxsFilterPrefilterGridReach).
// Transform3x3 uses it for the filters that have a minimum area (ofxsFilterPrefilterGridMinArea). Its memory,
// at most about 1 MB with RGBA (the grid of a tile and the taps of its columns), is per object: use one
// per thread.
template <class PIX, int nComponents>
class OfxsFilterPrefilterGrid
{
public:
    static constexpr int kTile = 64;

    // srcImg has pixel data, filter is a kernel filter (not Impulse or Box); clamp is the plug-in's Clamp
    OfxsFilterPrefilterGrid(const OFX::Matrix3x3& H,
                            const OFX::Image* srcImg,
                            bool blackOutside,
                            FilterEnum filter,
                            bool clamp)
        : _H(H)
        , _srcImg(srcImg)
        , _blackOutside(blackOutside)
        , _filter(filter)
        , _clamp( clamp && ofxsFilterUsesClamp(filter) )
        , _clampKeys(clamp)
        , _bounds( srcImg->getBounds() )
        , _rod( srcImg->getRegionOfDefinition() )
        , _pix(kTile * kTile)
        , _tmp(kTile * kTile * nComponents)
    {
        assert( srcImg->getPixelData() && (filter != eFilterImpulse) && (filter != eFilterBox) );
    }

    // Render the tiles of the output that intersect window, at multiples of kTile, into out (by tiles,
    // row by row in a tile). Stops when out.abort() is true.
    void renderTiles(const OfxRectI& window,
                     OfxsFilterPrefilterOutput& out)
    {
        float* tmp = &_tmp[0];
        for (int ty = ofxsFilterTileStart(window.y1); ty < window.y2; ty += kTile) {
            if ( out.abort() ) {
                return;
            }
            for (int tx = ofxsFilterTileStart(window.x1); tx < window.x2; tx += kTile) {
                const OfxRectI tile = { tx, ty, tx + kTile, ty + kTile };
                const OfxRectI rect = { (std::max)(tx, window.x1), (std::max)(ty, window.y1),
                                        (std::min)(tx + kTile, window.x2), (std::min)(ty + kTile, window.y2) };
                renderTile(tile, rect, tmp);
                const int w = rect.x2 - rect.x1;
                for (int y = rect.y1; y < rect.y2; ++y) {
                    out.row(y, rect.x1, rect.x2, &tmp[(size_t)(y - rect.y1) * w * nComponents]);
                }
            }
        }
    }

private:
    // the start of the tile of coordinate v (a multiple of kTile)
    static int ofxsFilterTileStart(int v)
    {
        return (v >= 0) ? (v / kTile) * kTile : -( ( -(v + 1) ) / kTile + 1 ) * kTile;
    }

    struct Pixel
    {
        double fx, fy;
        double J[4];
        int status; // 0: black (z <= 0), 1: per pixel, 2: grid
        int n0, m0; // the grid cell
    };

    // render the pixels of rect, inside tile (whose centre gives the widths), into tmpPix (rect width *
    // nComponents per row)
    void renderTile(const OfxRectI& tile,
                    const OfxRectI& rect,
                    float* tmpPix)
    {
        const int w = rect.x2 - rect.x1;
        const int h = rect.y2 - rect.y1;
        // the widths of the tile: those of its centre (the derivatives of ofxsFilterTransformPixel, without
        // the inside test)
        double wx = 1.;
        double wy = 1.;
        bool grid = false;
        {
            const OFX::Point3D t = _H * OFX::Point3D( 0.5 * (tile.x1 + tile.x2), 0.5 * (tile.y1 + tile.y2), 1. );
            const double zz = t.z * t.z;
            if ( (t.z > 0.) && (zz != 0.) ) {
                wx = ofxsFilterPrefilterWidth( (_H(0,0) * t.z - t.x * _H(2,0)) / zz, (_H(0,1) * t.z - t.x * _H(2,1)) / zz );
                wy = ofxsFilterPrefilterWidth( (_H(1,0) * t.z - t.y * _H(2,0)) / zz, (_H(1,1) * t.z - t.y * _H(2,1)) / zz );
                wx = ofxsFilterPrefilterClampWidth(wx);
                wy = ofxsFilterPrefilterClampWidth(wy);
                grid = (wx * wy >= ofxsFilterPrefilterGridMinArea(_filter));
            }
        }
        const double gx = wx / 2.;
        const double gy = wy / 2.;
        // the geometry of the pixels, and which ones use the grid
        int mlo = INT_MAX;
        int mhi = INT_MIN;
        for (int y = rect.y1; y < rect.y2; ++y) {
            for (int x = rect.x1; x < rect.x2; ++x) {
                Pixel& p = _pix[(y - rect.y1) * w + (x - rect.x1)];
                if ( !ofxsFilterTransformPixel(_H, x, y, _bounds, _blackOutside, &p.fx, &p.fy, p.J) ) {
                    p.status = 0;
                    continue;
                }
                p.status = 1;
                if (!grid) {
                    continue;
                }
                const double pwx = ofxsFilterPrefilterWidth(p.J[0], p.J[1]);
                const double pwy = ofxsFilterPrefilterWidth(p.J[2], p.J[3]);
                // the derivatives are not 0, the pixel is scaled down, its widths are close to the tile's,
                // and its grid cell is in the int range
                const double tx = p.fx / gx;
                const double ty = p.fy / gy;
                if ( (pwx > 0.) && (pwy > 0.) && ( (pwx > 1.) || (pwy > 1.) ) &&
                     (std::abs(ofxsFilterPrefilterClampWidth(pwx) - wx) <= kOfxsFilterPrefilterGridWidthTolerance * wx) &&
                     (std::abs(ofxsFilterPrefilterClampWidth(pwy) - wy) <= kOfxsFilterPrefilterGridWidthTolerance * wy) &&
                     (std::abs(tx) < 1e9) && (std::abs(ty) < 1e9) ) {
                    p.status = 2;
                    p.n0 = (int)std::floor(tx);
                    p.m0 = (int)std::floor(ty);
                    mlo = (std::min)(mlo, p.m0 - 1);
                    mhi = (std::max)(mhi, p.m0 + 2);
                }
            }
        }
        if (mlo <= mhi) {
            buildGrid(rect, wx, wy, gx, gy, mlo, mhi);
        }
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const Pixel& p = _pix[y * w + x];
                float* dst = tmpPix + (y * w + x) * nComponents;
                if (p.status == 0) {
                    for (int c = 0; c < nComponents; ++c) {
                        dst[c] = 0.f;
                    }
                } else if (p.status == 1) {
                    ofxsFilterInterpolate2DPrefilterOf<PIX, nComponents>(_filter, _clamp, p.fx, p.fy, p.J[0], p.J[1], p.J[2], p.J[3], _srcImg, _blackOutside, dst);
                } else {
                    interpolate(p, gx, gy, mlo, dst);
                }
            }
        }
    }

    // the grid rows [mlo, mhi] (the 4x4 grid points around the grid pixels of rect)
    void buildGrid(const OfxRectI& rect,
                   double wx,
                   double wy,
                   double gx,
                   double gy,
                   int mlo,
                   int mhi)
    {
        const int w = rect.x2 - rect.x1;
        const int nRows = mhi - mlo + 1;
        _rowN1.assign(nRows, INT_MAX);
        _rowN2.assign(nRows, INT_MIN);
        int nlo = INT_MAX;
        int nhi = INT_MIN;
        for (int i = 0; i < w * (rect.y2 - rect.y1); ++i) {
            const Pixel& p = _pix[i];
            if (p.status != 2) {
                continue;
            }
            for (int m = p.m0 - 1; m <= p.m0 + 2; ++m) {
                _rowN1[m - mlo] = (std::min)(_rowN1[m - mlo], p.n0 - 1);
                _rowN2[m - mlo] = (std::max)(_rowN2[m - mlo], p.n0 + 3);
            }
            nlo = (std::min)(nlo, p.n0 - 1);
            nhi = (std::max)(nhi, p.n0 + 3);
        }
        // the x taps of the grid columns [nlo, nhi), shared by the rows
        _colStart.resize(nhi - nlo);
        _colN.resize(nhi - nlo);
        _colBlack.resize(nhi - nlo);
        _k.clear();
        _index.clear();
        OfxsFilterPrefilterTaps t;
        for (int n = nlo; n < nhi; ++n) {
            const int i = n - nlo;
            _colStart[i] = -1;
            if ( ofxsFilterPrefilterTaps(_filter, n * gx, wx, _blackOutside, _bounds.x1, _bounds.x2, _rod.x1, _rod.x2, &t) ) {
                _colStart[i] = (int)_k.size();
                _colN[i] = t.n;
                _colBlack[i] = t.black;
                _k.insert(_k.end(), t.k, t.k + t.n);
                _index.insert(_index.end(), t.index, t.index + t.n);
            }
        }
        _nlo = nlo;
        // the grid rows
        _rowStart.resize(nRows);
        size_t size = 0;
        for (int r = 0; r < nRows; ++r) {
            _rowStart[r] = size;
            if (_rowN1[r] < _rowN2[r]) {
                size += (size_t)(_rowN2[r] - _rowN1[r]) * nComponents;
            }
        }
        _g.resize(size);
        const char* data = (const char*)_srcImg->getPixelData();
        const std::ptrdiff_t rowBytes = _srcImg->getRowBytes();
        OfxsFilterPrefilterTaps ty;
        for (int r = 0; r < nRows; ++r) {
            if (_rowN1[r] >= _rowN2[r]) {
                continue;
            }
            float* g = &_g[_rowStart[r]];
            const bool rowOk = ofxsFilterPrefilterTaps(_filter,  (mlo + r) * gy, wy, _blackOutside, _bounds.y1, _bounds.y2, _rod.y1, _rod.y2, &ty );
            // the source columns of the row [c1, c2), from the start of the bounds (the taps of increasing
            // grid columns are non-decreasing)
            int c1 = INT_MAX;
            int c2 = INT_MIN;
            for (int n = _rowN1[r]; n < _rowN2[r]; ++n) {
                const int i = n - nlo;
                if (_colStart[i] < 0) {
                    continue;
                }
                for (int j = 0; j < _colN[i]; ++j) {
                    const int c = _index[_colStart[i] + j];
                    if (c >= 0) {
                        c1 = (std::min)(c1, c);
                        c2 = (std::max)(c2, c + 1);
                    }
                }
            }
            bool anyRow = false;
            if (rowOk && (c1 < c2)) {
                anyRow = verticalPass(ty, c1, c2, data, rowBytes);
            }
            for (int n = _rowN1[r]; n < _rowN2[r]; ++n, g += nComponents) {
                const int i = n - nlo;
                double acc[nComponents];
                double vmin[nComponents];
                double vmax[nComponents];
                const bool black = (_colStart[i] >= 0) && (_colBlack[i] || ty.black);
                for (int c = 0; c < nComponents; ++c) {
                    acc[c] = 0.;
                    vmin[c] = black ? 0. : HUGE_VAL;
                    vmax[c] = black ? 0. : -HUGE_VAL;
                }
                bool anyCol = false;
                if (anyRow && (_colStart[i] >= 0)) {
                    const double* k = &_k[_colStart[i]];
                    const int* index = &_index[_colStart[i]];
                    for (int j = 0; j < _colN[i]; ++j) {
                        if (index[j] < 0) {
                            continue;
                        }
                        anyCol = true;
                        const size_t o = (size_t)(index[j] - c1) * nComponents;
                        for (int c = 0; c < nComponents; ++c) {
                            acc[c] += k[j] * _v[o + c];
                        }
                    }
                    if (_clamp) {
                        for (int j = 0; j < _colN[i]; ++j) {
                            if (index[j] < 0) {
                                continue;
                            }
                            const size_t o = (size_t)(index[j] - c1) * nComponents;
                            for (int c = 0; c < nComponents; ++c) {
                                vmin[c] = (std::min)(vmin[c], _vmin[o + c]);
                                vmax[c] = (std::max)(vmax[c], _vmax[o + c]);
                            }
                        }
                    }
                }
                for (int c = 0; c < nComponents; ++c) {
                    double I = anyCol ? acc[c] : 0.;
                    if (_clamp && anyCol) {
                        I = (std::max)( vmin[c], (std::min)(I, vmax[c]) );
                    }
                    g[c] = (float)I;
                }
            }
        }
    }

    // the sum of the tap rows weighted by ty.k over the source columns [c1, c2) into _v, and their range
    // (clamp); false if no tap row is inside the bounds
    bool verticalPass(const OfxsFilterPrefilterTaps& ty,
                      int c1,
                      int c2,
                      const char* data,
                      std::ptrdiff_t rowBytes)
    {
        const int n = (c2 - c1) * nComponents;
        _v.assign(n, 0.);
        if (_clamp) {
            _vmin.assign(n, HUGE_VAL);
            _vmax.assign(n, -HUGE_VAL);
        }
        bool any = false;
        const int kChunk = 1024 * nComponents;
        for (int i0 = 0; i0 < n; i0 += kChunk) {
            const int i1 = (std::min)(i0 + kChunk, n);
            for (int j = 0; j < ty.n; ++j) {
                if (ty.index[j] < 0) {
                    continue;
                }
                any = true;
                const PIX* row = (const PIX*)(data + ty.index[j] * rowBytes) + (size_t)c1 * nComponents;
                const double kj = ty.k[j];
                double* v = &_v[0];
                for (int i = i0; i < i1; ++i) {
                    v[i] += kj * row[i];
                }
                if (_clamp) {
                    for (int i = i0; i < i1; ++i) {
                        _vmin[i] = (std::min)(_vmin[i], (double)row[i]);
                        _vmax[i] = (std::max)(_vmax[i], (double)row[i]);
                    }
                }
            }
        }

        return any;
    }

    // the Keys (a = -0.5) weights of the samples at -1, 0, 1, 2 for the position t in [0, 1)
    static void keysWeights(double t,
                            double k[4])
    {
        const double t2 = t * t;
        const double t3 = t2 * t;
        k[0] = -0.5 * t3 + t2 - 0.5 * t;
        k[1] = 1.5 * t3 - 2.5 * t2 + 1.;
        k[2] = -1.5 * t3 + 2. * t2 + 0.5 * t;
        k[3] = 0.5 * t3 - 0.5 * t2;
    }

    void interpolate(const Pixel& p,
                     double gx,
                     double gy,
                     int mlo,
                     float* dst) const
    {
        double kx[4];
        double ky[4];
        keysWeights(p.fx / gx - p.n0, kx);
        keysWeights(p.fy / gy - p.m0, ky);
        double acc[nComponents];
        double vmin[nComponents];
        double vmax[nComponents];
        for (int c = 0; c < nComponents; ++c) {
            acc[c] = 0.;
            vmin[c] = HUGE_VAL;
            vmax[c] = -HUGE_VAL;
        }
        for (int j = 0; j < 4; ++j) {
            const int r = p.m0 - 1 + j - mlo;
            const float* g = &_g[_rowStart[r] + (size_t)(p.n0 - 1 - _rowN1[r]) * nComponents];
            double row[nComponents];
            for (int c = 0; c < nComponents; ++c) {
                row[c] = 0.;
            }
            for (int i = 0; i < 4; ++i) {
                for (int c = 0; c < nComponents; ++c) {
                    row[c] += kx[i] * g[i * nComponents + c];
                }
            }
            if (_clampKeys) {
                for (int i = 0; i < 4 * nComponents; ++i) {
                    vmin[i % nComponents] = (std::min)(vmin[i % nComponents], (double)g[i]);
                    vmax[i % nComponents] = (std::max)(vmax[i % nComponents], (double)g[i]);
                }
            }
            for (int c = 0; c < nComponents; ++c) {
                acc[c] += ky[j] * row[c];
            }
        }
        for (int c = 0; c < nComponents; ++c) {
            double I = acc[c];
            if (_clampKeys) {
                I = (std::max)( vmin[c], (std::min)(I, vmax[c]) );
            }
            dst[c] = (float)I;
        }
    }

    const OFX::Matrix3x3 _H;
    const OFX::Image* const _srcImg;
    const bool _blackOutside;
    const FilterEnum _filter; // a kernel filter (not Impulse or Box)
    const bool _clamp; // clamp the grid points and the per-pixel renders (Clamp, and the filter's kernel has negative weights)
    const bool _clampKeys; // clamp the Keys stage to the range of its 16 grid points (Clamp)
    const OfxRectI _bounds;
    const OfxRectI _rod;
    std::vector<Pixel> _pix; // the pixels of the tile
    std::vector<float> _tmp; // their values
    // the x taps of the grid columns from _nlo
    int _nlo = 0;
    std::vector<int> _colStart; // the first tap in _k and _index, or -1 if no tap
    std::vector<int> _colN;
    std::vector<char> _colBlack;
    std::vector<double> _k;
    std::vector<int> _index;
    // the grid rows from mlo: the grid columns [_rowN1, _rowN2), from _rowStart in _g
    std::vector<int> _rowN1;
    std::vector<int> _rowN2;
    std::vector<size_t> _rowStart;
    std::vector<float> _g;
    std::vector<double> _v; // the line of the vertical pass, and its range (clamp)
    std::vector<double> _vmin;
    std::vector<double> _vmax;
};

#undef OFXS_CLAMPXY
#undef OFXS_GETPIX
#undef OFXS_GETI
#undef OFXS_GETPIX4
#undef OFXS_GETI
#undef OFXS_I44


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
    assert(srcRoI->x1 < srcRoI->x2 && srcRoI->y1 < srcRoI->y2);
} // ofxsFilterExpandRoI
} // OFX

#endif // ifndef openfx_supportext_ofxsFilter_h
