// The cases of the rounding-mode test kernel sxGPUTestRounding (gpu_test_kernels.h), shared by functional_gpu_reference
// and functional_gpu_runtime: pairs (a, b) whose product and sum the kernel computes with ofxsGPUTwoProd and
// ofxsGPUTwoSum, against the round-to-nearest-even results computed in double. The error-free transformations give
// the exact rounding error only when the device rounds to nearest (doc/gpu-layer.md, Section 8.1); a device that rounds
// toward zero fails the random pairs (about half of their products differ) and the ties below.
#ifndef SX_TEST_GPU_ROUNDING_CASES_H
#define SX_TEST_GPU_ROUNDING_CASES_H

#include <cmath>
#include <cstdint>
#include <vector>

namespace SxGPURounding {
/// the pairs, a0 b0 a1 b1 ...: ties of the sum that round up to even, then random pairs whose exponents are close
/// enough for their double sum to be exact
inline std::vector<float>
pairs()
{
    const float u = std::ldexp(1.f, -24);
    // (1 + 2^-23) + 2^-24 is halfway between 1 + 2^-23 and 1 + 2^-22: to nearest even, 1 + 2^-22; toward zero, 1 +
    // 2^-23; the same negated, and (2 + 2^-22) + 2^-23 at the next binade
    std::vector<float> p = { 1.f + 2.f * u, u, -(1.f + 2.f * u), -u, 2.f + 4.f * u, 2.f * u };
    std::uint32_t s = 12345u;
    for (int i = 0; i < 1000; ++i) {
        float v[2];
        for (float& x : v) {
            s = s * 1664525u + 1013904223u; // ES.106: unsigned, wraps
            const float m = 1.f + static_cast<float>(s >> 9) * std::ldexp(1.f, -23); // [1, 2), 23 random bits
            s = s * 1664525u + 1013904223u;
            x = std::ldexp( (s & 1u) ? -m : m, static_cast<int>( (s >> 8) % 9u ) - 4 );
        }
        p.push_back(v[0]);
        p.push_back(v[1]);
    }

    return p;
}

/// the number of pairs whose results res (4 per pair: product high and low parts, sum high and low parts) differ from
/// round to nearest even, or whose low parts aren't the exact rounding errors
inline int
bad(const std::vector<float>& p,
    const float* res)
{
    int n = 0;
    for (std::size_t i = 0; 2 * i < p.size(); ++i) {
        const double a = p[2 * i];
        const double b = p[2 * i + 1];
        const double prod = a * b; // exact: 48 bits
        const double sum = a + b; // exact: the exponents differ by at most 9
        const float* r = res + 4 * i;
        const bool ok = (r[0] == static_cast<float>(prod)) && (static_cast<double>(r[0]) + r[1] == prod) &&
                        (r[2] == static_cast<float>(sum)) && (static_cast<double>(r[2]) + r[3] == sum);
        n += ok ? 0 : 1;
    }

    return n;
}
} // namespace SxGPURounding

#endif // SX_TEST_GPU_ROUNDING_CASES_H
