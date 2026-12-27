// gpu_compare.h: the comparisons of a GPU kernel's float results with the CPU's, shared by functional_gpu_reference
// (the C++ reference build against SupportExt's CPU functions) and functional_gpu_runtime (a device against the C++
// reference build): R12 of doc/gpu-layer.md, Section 8, and, where a result cancels, a bound of the size of its terms,
// computed per sample. The class is always the same: an infinite result is never accepted against a finite one, nor
// against the opposite infinity, and a NaN never is.
#ifndef SX_GPU_COMPARE_H
#define SX_GPU_COMPARE_H

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <initializer_list>
#include <type_traits>

namespace SxGPUCompare {
// R12 for a float sample: the same class, and a finite one within max(1e-5 |c|, 1e-6) (signs of NaN and 0 ignored)
inline bool
closeFloat(float g,
           float c)
{
    if ( std::isnan(c) || std::isnan(g) ) {
        return std::isnan(c) && std::isnan(g);
    }
    if ( std::isinf(c) || std::isinf(g) ) {
        return g == c;
    }

    return std::fabs( (double)g - (double)c ) <= (std::max)( 1e-5 * std::fabs( (double)c ), 1e-6 );
}

// R12 for a sample of any depth: an integer one within one code value
template <class PIX>
bool
closeSample(PIX g,
            PIX c)
{
    if constexpr (std::is_same<PIX, float>::value) {
        return closeFloat(g, c);
    } else {
        return std::abs( (int)g - (int)c ) <= 1;
    }
}

// The scale of the mix's terms t alpha and s (1 - alpha), for channel c of a float pixel: M (2 |alpha| + 1), with M
// the largest finite magnitude among the samples of channel c that feed t and s, and |alpha| at most |mix| (1 +
// |mask|), where a NaN mix or mask counts as 1 (the CPU code maps it to 0 or 1) and an infinite mask as FLT_MAX (both
// sides clamp it to the float range). Both sides compute alpha, 1 - alpha, t alpha + (1 - alpha) s and t itself in
// code that a compiler may contract into fused multiply-adds on one side and not on the other (Section 8.1 of
// doc/gpu-layer.md): GCC's default -ffp-contract=fast fuses the CPU's mix times mask into 1 - alpha, for example.
// Where the terms cancel, the results then differ by up to an ulp of a term, which R12, relative to the result,
// doesn't cover
inline double
mixScale(std::initializer_list<const float*> pixels,
         int c,
         double mix,
         double mask)
{
    double m = 0.;
    for (const float* pix : pixels) {
        if ( pix && std::isfinite(pix[c]) ) {
            m = (std::max)( m, std::fabs( (double)pix[c] ) );
        }
    }
    const double a = ( std::isnan(mix) ? 1. : std::fabs(mix) ) *
                     ( 1. + ( std::isnan(mask) ? 1. : (std::min)(std::fabs(mask), (double)FLT_MAX) ) );

    return m * (2. * a + 1.);
}

// R12 for a float output of the mix (the same class always), or two finite values within R12's bound plus 2^-22 of
// the terms' scale (mixScale); counts the samples that needed the second term
template <class PIX>
bool
closeMix(PIX g,
         PIX c,
         double scale,
         int* cancelled)
{
    if ( closeSample(g, c) ) {
        return true;
    }
    if constexpr (std::is_same<PIX, float>::value) {
        const double bound = (std::max)( 1e-5 * std::fabs( (double)c ), 1e-6 ) + std::ldexp(scale, -22);
        const bool ok = std::isfinite(g) && std::isfinite(c) && std::fabs( (double)g - (double)c ) <= bound;
        *cancelled += ok;

        return ok;
    } else {
        return false;
    }
}

// R12 for a sum of n terms whose magnitudes sum to sumAbs: R12, or a finite g and c that differ by at most R12's
// bound plus n 2^-44 sumAbs, the rounding errors of a sum with cancellation: the CPU's double sum has an error of
// about n 2^-53 sumAbs, and the GPU's float-float sum of about 5 n 2^-48 = n 2^-45.7 sumAbs (Section 8.2), which R12's
// relative bound doesn't cover where the result is much smaller than sumAbs (cancelled is then counted)
inline bool
closeSum(float g,
         float c,
         double sumAbs,
         std::size_t n,
         int* cancelled)
{
    if ( closeFloat(g, c) ) {
        return true;
    }
    const double bound = (std::max)( 1e-5 * std::fabs( (double)c ), 1e-6 ) + (double)n * std::ldexp(sumAbs, -44);
    const bool ok = std::isfinite(g) && std::isfinite(c) && std::fabs( (double)g - (double)c ) <= bound;
    *cancelled += ok;

    return ok;
}
} // namespace SxGPUCompare

#endif // SX_GPU_COMPARE_H
