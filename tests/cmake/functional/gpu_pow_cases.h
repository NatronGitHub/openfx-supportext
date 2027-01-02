// The cases of ofxsGPUFFPow (gpu/ofxsGPUPow.h), shared by functional_gpu_pow, which runs it as C++, and functional_gpu_runtime,
// which runs it on a device (sxGPUTestPow, gpu_test_kernels.h): float-float pairs (x, y), split from doubles, whose
// power in double is the reference.
// - The exponents are 1 / gamma for gammas from 0.01 to 100, and up to 2^16, of both signs; x is e^t, t uniform over the
//   range where the result is neither 0 nor infinite, and over a thousandth of it, around x = 1.
// - Only powers in [1.005 FLT_MIN, 0.995 FLT_MAX] are kept: outside, the plain pow(x.hi, y.hi), which is off by up to
//   0.4 %, may be infinite, or 0 on a device that flushes subnormals, and the function then returns it.
#ifndef SX_TEST_GPU_POW_CASES_H
#define SX_TEST_GPU_POW_CASES_H

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <vector>

namespace SxGPUPow {
struct Case
{
    double y; // the exponent, for the messages and the limit of 101 below
    float xHi, xLo, yHi, yLo;
    double power; // in double
};

inline std::vector<Case>
cases()
{
    static const double exponents[] = { 1. / 1.96e10, 0.01, 0.1, 1. / 2.4, 0.5, 1. / 1.1, 1.1, 2.2, 1. / 0.3, 10., 1. / 0.03, 100.,
                                        1e3 / 7., 1e4 / 3., 65535.9 };
    std::uint64_t s = 0x9E3779B97F4A7C15u;
    std::vector<Case> c;

    for (double e : exponents) {
        const double tMax = (std::min)(88., 104. / e);
        for (int i = 0; i < 60000; ++i) {
            s ^= s << 13; // (xorshift, the same on every platform)
            s ^= s >> 7;
            s ^= s << 17;
            const double t = ( (double)(s >> 11) * 0x1p-52 - 1. ) * ( (i % 3 == 2) ? 1e-3 * tMax : tMax );
            const double x = std::exp(t), y = (i % 3 == 1) ? -e : e, p = std::pow(x, y);
            if ( !(x >= (double)FLT_MIN) || !(x <= (double)FLT_MAX) ||
                 !(p >= 1.005 * (double)FLT_MIN) || !(p <= 0.995 * (double)FLT_MAX) ) {
                continue;
            }
            const float xHi = (float)x, yHi = (float)y;
            c.push_back({ y, xHi, (float)(x - (double)xHi), yHi, (float)(y - (double)yHi), p });
        }
    }

    return c;
}

/// |r / power - 1|, and infinite for a NaN
inline double
error(float r,
      const Case& c)
{
    const double e = std::fabs( (double)r / c.power - 1. );

    return (e >= 0.) ? e : HUGE_VAL;
}
} // namespace SxGPUPow

#endif // SX_TEST_GPU_POW_CASES_H
