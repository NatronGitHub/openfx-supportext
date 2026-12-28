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
 * MergeLimit computes the limit of a formula on infinite inputs, for the operations that guard their
 * NaNs (the merge operators of ofxsMerging.h, the colour conversions of ofxsLut.h).
 */

#ifndef openfx_supportext_ofxsNonFinite_h
#define openfx_supportext_ofxsNonFinite_h

#include <cassert>
#include <cfloat> // FLT_MAX
#include <cmath> // HUGE_VALF
#include <cstddef> // std::size_t
#include <type_traits> // std::is_floating_point, std::is_arithmetic, std::enable_if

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

namespace MergeImages2D {
/**
 * @brief The limit of a merge formula on infinite inputs, for the operators whose own computation
 * would make a NaN (inf - inf, inf * 0, inf / inf): an infinite value is a valid input, which the
 * operators keep, and the NaN is theirs to guard. Every infinite input is taken as the same huge
 * value +-M, and the result is the limit of the formula as M grows: two infinities of the same
 * weight cancel (leaving the rest of the formula), otherwise the larger weight wins; inf * 0 is 0;
 * inf / inf is the ratio of the signs. A value is a Laurent polynomial in M of degree -1 to 2
 * (at most two infinite factors, and one division by an infinite alpha or by the leadingTerm() of
 * a value; a division by a term of degree -1, d / M, needs a dividend of degree 1 at most), whose
 * coefficients are computed in double: the result is the limit up to the double rounding of the
 * finite values.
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

    // division by a single term d M^k: a constant or an infinite input (the divisors of the merge formulas), or the
    // leadingTerm() of a divisor with several terms. Precondition: a divisor of degree -1 (d / M) needs a dividend of
    // degree 1 at most, since the quotient has no term above degree 2
    friend MergeLimit operator/(const MergeLimit& x,
                                const MergeLimit& y)
    {
        const int k = y.leadingIndex();
        const double d = y._c[k];
        assert(d != 0.);
        MergeLimit r(0.);
        for (int i = 0; i < kSize; ++i) {
            const int j = i - (k - kZero);
            assert( (i == k) || (y._c[i] == 0.) );
            if ( (0 <= j) && (j < kSize) ) {
                r._c[j] = x._c[i] / d;
            } else {
                // below degree -1 a term vanishes; beyond degree 2 the formulas have no term
                assert( (j < 0) || (x._c[i] == 0.) );
            }
        }

        return r;
    }

    // The leading term of x, d M^k, its term of highest degree whose coefficient is not 0, the only one that the limit
    // of a quotient keeps: a / leadingTerm(b) is the limit of a / b, where b may have several terms. It is the value
    // itself for a finite input, M for an infinite input, 2 M for M + M + 1, d / M where a constant term cancels
    // exactly ((M + d) / M - 1, whose limit is 0 but which can still divide a dividend of degree 1 at most), and 0
    // (the zero MergeLimit, which can't be divided by) where every coefficient is 0 (+0 or -0). A NaN coefficient
    // (see operator<; a NaN input can't be a MergeLimit) is not 0: it is the leading term if no higher term is.
    static MergeLimit leadingTerm(const MergeLimit& x)
    {
        const int k = x.leadingIndex();
        MergeLimit r(0.);
        r._c[k] = x._c[k];

        return r;
    }

    // Whether x is 0, every coefficient being 0 (+0 or -0), so that leadingTerm(x) can't be divided by: true for +0
    // and -0 and for M - M; false for a finite value that is not 0, an infinite input, d / M (d not 0, as in
    // (M + d) / M - 1), whose limit is 0, and a NaN coefficient (see leadingTerm)
    static bool isZero(const MergeLimit& x)
    {
        return x._c[x.leadingIndex()] == 0.;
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

    // the index of the leading term (see leadingTerm): the highest i whose _c[i] is not 0, or 0 if every one is 0
    int leadingIndex() const
    {
        int k = kSize - 1;
        while ( (k > 0) && (_c[k] == 0.) ) {
            --k;
        }

        return k;
    }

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

// a / b in a formula that computes on T, float, double or MergeLimit: the plain division on floating-point numbers
// (x / 0 is +-inf or NaN, as with /; at least one operand is floating-point, so that it never divides as integers),
// and on MergeLimit (either operand), a divided by the leading term of b (MergeLimit::leadingTerm), which keeps the
// limit of a / b where b has several terms: dropping b's terms of lower degree changes only the quotient's terms of
// lower degree, which change a limit computed from the quotient only where its constant term cancels exactly later
// in the formula. b must not be a zero MergeLimit (MergeLimit::isZero), which can't be divided by.
template <typename A, typename B,
          typename std::enable_if<std::is_arithmetic<A>::value && std::is_arithmetic<B>::value &&
                                  ( std::is_floating_point<A>::value || std::is_floating_point<B>::value ),
                                  int>::type = 0>
inline auto
limitDiv(A a,
         B b) -> decltype(a / b)
{
    return a / b;
}

// two integers (or bools) would divide as integers, or convert to MergeLimit: refused
template <typename A, typename B,
          typename std::enable_if<std::is_arithmetic<A>::value && std::is_arithmetic<B>::value &&
                                  !std::is_floating_point<A>::value && !std::is_floating_point<B>::value,
                                  int>::type = 0>
void limitDiv(A, B) = delete;

inline MergeLimit
limitDiv(const MergeLimit& a,
         const MergeLimit& b)
{
    return a / MergeLimit::leadingTerm(b);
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
} // namespace MergeImages2D
} // namespace OFX

#endif // ifndef openfx_supportext_ofxsNonFinite_h
