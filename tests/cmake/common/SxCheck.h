// Other repositories' tests may include this header by path: a rename or an API change needs those updated at the
// next SupportExt bump.
// The check counters of the test programs (sx_test_program() in SxTest.cmake): each program counts its checks
// and failures, prints one line per failed check, then the summary line "<name>: N checks, M failed", and exits
// with 1 if a check failed. sameBits and sameRect compare numbers and rects bit for bit (-0 is not 0, and a NaN
// is equal only to the same NaN; SxNaN.h counts every NaN as one value).
#ifndef SX_TEST_SXCHECK_H
#define SX_TEST_SXCHECK_H

#include <cstdio>
#include <cstring>
#include <string>
#include <type_traits>

namespace SxCheck {

inline int gChecks = 0;
inline int gFailures = 0;

// counts one check, and returns ok: the caller prints its own message on failure
inline bool
count(bool ok)
{
    ++gChecks;
    if (!ok) {
        ++gFailures;
    }

    return ok;
}

// counts one check that fails if failed is true, and returns failed: for the tests written as "if (the check
// fails) { print why }"
inline bool
fails(bool failed)
{
    return !count(!failed);
}

// counts one check, and prints "FAIL: what" on failure
inline void
check(bool ok,
      const char* what)
{
    if ( !count(ok) ) {
        std::printf("FAIL: %s\n", what);
    }
}

inline void
check(bool ok,
      const std::string& what)
{
    check( ok, what.c_str() );
}

// counts one check of the case id, and prints "FAIL id: what" on failure
inline void
check(bool ok,
      const std::string& id,
      const char* what)
{
    if ( !count(ok) ) {
        std::printf( "FAIL %s: %s\n", id.c_str(), what );
    }
}

// prints the summary line "name: N checks, M failed", and returns the exit status of main: 0 if all passed
inline int
summary(const char* name)
{
    std::printf("%s: %d checks, %d failed\n", name, gChecks, gFailures);

    return gFailures ? 1 : 0;
}

// whether a and b (float or double) have the same bits
template <class T>
bool
sameBits(T a,
         T b)
{
    static_assert(std::is_same<T, float>::value || std::is_same<T, double>::value,
                  "sameBits compares floats or doubles (long double has padding bytes)");

    return std::memcmp( &a, &b, sizeof(T) ) == 0;
}

// whether the four coordinates of a and b (OfxRectD) have the same bits; a template, so that the programs without
// OFX headers can include this header
template <class Rect>
bool
sameRect(const Rect& a,
         const Rect& b)
{
    return sameBits(a.x1, b.x1) && sameBits(a.y1, b.y1) && sameBits(a.x2, b.x2) && sameBits(a.y2, b.y2);
}
} // namespace SxCheck

#endif // SX_TEST_SXCHECK_H
