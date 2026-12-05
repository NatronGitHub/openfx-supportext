// Float comparisons of the test programs that count every NaN as one value: a NaN output is garbage, and a
// compiler may fuse the multiply-adds of the vector kernel (OfxsFilterD4, ofxsFilter.h) with the opposite sign on a
// constant, which only flips the sign of a NaN (accepted, as for the two-pass render's Clamp, with no version
// switch). Every number, -0 and the infinities included, is compared bit for bit. A NaN is told from its bits
// (exponent all ones, mantissa not zero), which -ffast-math can't drop as it can std::isnan.
#ifndef SX_TEST_SXNAN_H
#define SX_TEST_SXNAN_H

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace SxNaN {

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

// the bits of f, as they are
inline std::uint32_t
bits(float f)
{
    std::uint32_t u;
    std::memcpy( &u, &f, sizeof(u) );

    return u;
}
} // namespace SxNaN

#endif // SX_TEST_SXNAN_H
