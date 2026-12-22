// Float comparisons of the test programs that count every NaN as one value: a NaN output is garbage, and a
// compiler may fuse the multiply-adds of the vector kernel (OfxsFilterD4, ofxsFilter.h) with the opposite sign on a
// constant, which only flips the sign of a NaN (accepted, as for the two-pass render's Clamp, with no version
// switch). Every number, -0 and the infinities included, is compared bit for bit. A NaN is told from its bits
// (exponent all ones, mantissa not zero), which -ffast-math can't drop as it can std::isnan.
// firstBeyondUlps and largestUlps compare within a few ulp instead (-0 and +0 match there): where two code paths
// may contract their multiply-adds differently, the output is required within a few ulp (kFewUlps), not bit for bit.
// ulpDistance counts true ulp (subnormals included), where a tolerance must hold below 1 too.
#ifndef SX_TEST_SXNAN_H
#define SX_TEST_SXNAN_H

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace SxNaN {

// The few ulp (ulpsApart) within which the float outputs of two code paths that compute the same expression must
// agree: the project's rule, output within a few ulp, not bit for bit
constexpr double kFewUlps = 4.;

// the bits of f, 0x7fc00000 for every NaN
inline std::uint32_t
folded(float f)
{
    std::uint32_t u;
    std::memcpy( &u, &f, sizeof(u) );
    if ( ( (u & 0x7f800000u) == 0x7f800000u ) && ( (u & 0x007fffffu) != 0u ) ) {
        u = 0x7fc00000u;
    }

    return u;
}

// the index of the first of the n values of a and b that differ with every NaN as one value, n if none does
inline std::size_t
firstDifference(const float* a,
                const float* b,
                std::size_t n)
{
    for (std::size_t i = 0; i < n; ++i) {
        if ( folded(a[i]) != folded(b[i]) ) {
            return i;
        }
    }

    return n;
}

// Whether the folded bits u (folded) are those of a finite value
inline bool
isFiniteFolded(std::uint32_t u)
{
    return (u & 0x7f800000u) != 0x7f800000u;
}

// The difference of x and y in units of 2^-23 x max(1, |x|, |y|): units in the last place of 1 below 1, relative
// beyond 1 (as kLazyUlps in transform3x3_paths), the measure of firstBeyondUlps and largestUlps
inline double
ulpsApart(double x,
          double y)
{
    return std::abs(x - y) / ( 0x1p-23 * (std::max)( { 1., std::abs(x), std::abs(y) } ) );
}

// the index of the first of the n values of a and b that differ by more than ulps (ulpsApart), n if none does.
// Every NaN is one value, an infinity matches only itself, and -0 and +0 match.
inline std::size_t
firstBeyondUlps(const float* a,
                const float* b,
                std::size_t n,
                double ulps)
{
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint32_t ua = folded(a[i]), ub = folded(b[i]);
        if (ua == ub) {
            continue;
        }
        if ( !isFiniteFolded(ua) || !isFiniteFolded(ub) || (ulpsApart(a[i], b[i]) > ulps) ) {
            return i;
        }
    }

    return n;
}

// the largest difference of the finite values of a and b (ulpsApart)
inline double
largestUlps(const float* a,
            const float* b,
            std::size_t n)
{
    double largest = 0.;
    for (std::size_t i = 0; i < n; ++i) {
        if ( isFiniteFolded( folded(a[i]) ) && isFiniteFolded( folded(b[i]) ) ) {
            largest = (std::max)( largest, ulpsApart(a[i], b[i]) );
        }
    }

    return largest;
}

// the bits of f, as they are
inline std::uint32_t
bits(float f)
{
    std::uint32_t u;
    std::memcpy( &u, &f, sizeof(u) );

    return u;
}

// the distance between a and b in units in the last place, over the ordered integers (so a subnormal is as many
// ulp from 0 as its mantissa, and -0 and +0 are 0 apart); 0 for two NaNs, -1 for a NaN against a number and for an
// infinity against any other value (FLT_MAX would be 1 ulp from +inf)
inline long long
ulpDistance(float a,
            float b)
{
    const std::uint32_t ua = folded(a), ub = folded(b);
    if (ua == ub) {
        return 0;
    }
    if ( !isFiniteFolded(ua) || !isFiniteFolded(ub) ) {
        return -1;
    }
    const long long oa = (ua & 0x80000000u) ? -(long long)(ua & 0x7fffffffu) : (long long)ua;
    const long long ob = (ub & 0x80000000u) ? -(long long)(ub & 0x7fffffffu) : (long long)ub;

    return (oa > ob) ? oa - ob : ob - oa;
}
} // namespace SxNaN

#endif // SX_TEST_SXNAN_H
