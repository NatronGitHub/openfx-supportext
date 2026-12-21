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
 * Comparison-only clamps for non-finite values (openfx-misc #195 and #213), used by ofxsMaskMix.h,
 * ofxsMerging.h and the plug-ins.
 *
 * NaN rule: a NaN is the responsibility of the operation that would make it (inf * 0, inf - inf,
 * inf / inf), which guards its own computation; an infinite value is a valid result, which the
 * operation that receives it does not clamp. Every finite value in range is unchanged. The clamps
 * below are used where a computation needs finite inputs (the mask samples, some plug-ins), and
 * roundFromDouble where a double result is converted to float (beyond the float range, +-inf).
 */

#ifndef openfx_supportext_ofxsNonFinite_h
#define openfx_supportext_ofxsNonFinite_h

#include <cfloat> // FLT_MAX
#include <cmath> // HUGE_VALF
#include <type_traits> // std::is_floating_point

namespace OFX {
// The smallest exact value that float rounds to inf: 2^128 - 2^103 (halfway between FLT_MAX and
// 2^128). An exact product (or sum) of floats computed in double, compared with it, tells whether
// the same float expression overflows.
constexpr double kOfxsFloatOverflow = 340282356779733661637539395458142568448.;

// A value in the float range: +-inf (or a double beyond the float range) gives +-FLT_MAX, and NaN
// gives 0 (every comparison with NaN is false).
template<typename T>
inline T
clampToFloatRange(T v)
{
    return (v > -FLT_MAX) ? ( (v < FLT_MAX) ? v : T(FLT_MAX) ) : ( (v < 0) ? T(-FLT_MAX) : T(0) );
}

// A double converted to T (float or double) without leaving the float range: beyond it, +-FLT_MAX
// (converting such a double to float is undefined). Unlike clampToFloatRange, NaN falls through
// unchanged; every value in range is converted exactly as T(v).
template<typename T>
inline T
clampBeyondFloatRange(double v)
{
    static_assert(std::is_floating_point<T>::value, "clampBeyondFloatRange: T is float or double");
    if (v > FLT_MAX) {
        return T(FLT_MAX);
    }
    if (v < -FLT_MAX) {
        return T(-FLT_MAX);
    }

    return T(v);
}

// A double converted to T (float or double) as IEEE rounding does, without leaving a value beyond
// the float range to the conversion: for a float T, a value that rounds beyond the float range
// (|v| >= 2^128 - 2^103) gives +-inf, one between FLT_MAX and that threshold gives +-FLT_MAX, and
// every other value, NaN included, is converted exactly as T(v). A double T is unchanged.
template<typename T>
inline T
roundFromDouble(double v)
{
    static_assert(std::is_floating_point<T>::value, "roundFromDouble: T is float or double");
    if constexpr ( sizeof(T) > sizeof(float) ) {
        return T(v);
    } else {
        // one test for the usual values, so that the loops that convert their results stay fast
        if ( !(std::fabs(v) > FLT_MAX) ) {
            return T(v); // in the float range, or NaN
        }
        if (std::fabs(v) >= kOfxsFloatOverflow) {
            return (v > 0) ? T(HUGE_VALF) : T(-HUGE_VALF);
        }

        return (v > 0) ? T(FLT_MAX) : T(-FLT_MAX);
    }
}

// clamp to [0,1], NaN gives 0
template<typename T>
inline T
clampToUnit(T v)
{
    return (v >= 0) ? ( (v < 1) ? v : T(1) ) : T(0);
}

// A pixel sample copied to the output: a float sample (maxValue == 1) is made finite (see
// clampToFloatRange), an integer sample is unchanged.
template<class PIX, int maxValue>
inline PIX
finiteSample(PIX v)
{
    return (maxValue == 1) ? PIX( clampToFloatRange<float>(v) ) : v;
}

// A pixel sample as a float, normalized to [0,1] for an integer sample (divided by maxValue); a
// float sample (maxValue == 1) is unchanged, NaN and +-inf included.
template<class PIX, int maxValue>
inline float
sampleToFloat(PIX value)
{
    return (maxValue == 1) ? value : (value / (float)maxValue);
}

// sampleToFloat, made finite (see clampToFloatRange): NaN gives 0, +-inf gives +-FLT_MAX, so that
// the computations on the samples never see inf * 0 or inf - inf (issues #195, #213).
template<class PIX, int maxValue>
inline float
finiteSampleToFloat(PIX value)
{
    return clampToFloatRange( sampleToFloat<PIX, maxValue>(value) );
}

// a * b, but 0 when either factor is 0, so that 0 times an infinite value is 0, not NaN: where a factor that means
// "nothing" (a zero opacity, mask, colour or weight) multiplies a value that may be infinite (openfx-misc's Grain
// and Noise, whose noise is infinite where the octave sum overflows)
inline double
mul0(double a,
     double b)
{
    return ( (a == 0.) || (b == 0.) ) ? 0. : a * b;
}
} // namespace OFX

#endif // ifndef openfx_supportext_ofxsNonFinite_h
