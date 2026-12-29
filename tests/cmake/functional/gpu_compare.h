// gpu_compare.h: the comparisons of a GPU kernel's float results with the CPU's, shared by functional_gpu_reference
// (the C++ reference build against SupportExt's CPU functions) and functional_gpu_runtime (a device against the C++
// reference build): R12 of doc/gpu-layer.md, Section 8, and, where a result cancels, a bound of the size of its terms,
// computed per sample. The class is always the same: an infinite result is never accepted against a finite one, nor
// against the opposite infinity, and a NaN never is. FlushToZero gives the reference of a device that flushes
// subnormals.
#ifndef SX_GPU_COMPARE_H
#define SX_GPU_COMPARE_H

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <initializer_list>
#include <type_traits>

// the flush-to-zero mode of the CPU (FlushToZero): Apple on arm64 through its default environment without subnormals,
// x86-64 through MXCSR's FTZ and DAZ bits, aarch64 elsewhere through FPCR.FZ (which flushes inputs and results)
#if defined(__x86_64__) || defined(_M_X64)
#include <pmmintrin.h> // _MM_SET_DENORMALS_ZERO_MODE
#include <xmmintrin.h> // _MM_SET_FLUSH_ZERO_MODE
#define SX_GPU_FTZ_X86 1
#elif defined(__APPLE__) && defined(__aarch64__)
#include <fenv.h>
#define SX_GPU_FTZ_APPLE 1
#elif defined(_M_ARM64)
#include <intrin.h> // _ReadStatusReg, _WriteStatusReg
#define SX_GPU_FTZ_FPCR_MSVC 1
#ifndef ARM64_FPCR
#define ARM64_FPCR 0x5A20 // ARM64_SYSREG(3, 3, 4, 4, 0), as winnt.h defines it
#endif
#elif defined(__aarch64__)
#define SX_GPU_FTZ_FPCR 1
#endif

namespace SxGPUCompare {
// R12 for a float sample: the same class, and a finite one within max(1e-5 |c|, 1e-6) (signs of NaN and 0 ignored);
// rel and floor replace R12's 1e-5 and 1e-6 where a case's precision analysis says why (HUGE_VAL for both: the class
// alone)
inline bool
closeFloat(float g,
           float c,
           double rel = 1e-5,
           double floor = 1e-6)
{
    if ( std::isnan(c) || std::isnan(g) ) {
        return std::isnan(c) && std::isnan(g);
    }
    if ( std::isinf(c) || std::isinf(g) ) {
        return g == c;
    }

    // (floor first: with rel = HUGE_VAL, rel |c| is NaN at c = 0, which std::max then ignores)
    return std::fabs( (double)g - (double)c ) <= (std::max)( floor, rel * std::fabs( (double)c ) );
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
// Whether FlushToZero can set the CPU's flush-to-zero mode on this platform
#if defined(SX_GPU_FTZ_X86) || defined(SX_GPU_FTZ_APPLE) || defined(SX_GPU_FTZ_FPCR_MSVC) || defined(SX_GPU_FTZ_FPCR)
constexpr bool kHaveFlushToZero = true;
#else
constexpr bool kHaveFlushToZero = false;
#endif

// The CPU computes with float and double subnormals read and written as 0 while it lives, as a device that flushes
// subnormals does (doc/gpu-layer.md, Section 8.4): the reference build of the kernels then gives that device's results.
// The previous mode comes back when it ends, by an exception too. Without kHaveFlushToZero it changes nothing
// (no FENV_ACCESS pragma is needed: the mode switches are calls or volatile asm with a memory clobber, which act as
// barriers, and the reference reads its inputs from buffers and writes its outputs to buffers inside the guard)
class FlushToZero
{
public:
    FlushToZero()
    {
#if defined(SX_GPU_FTZ_X86)
        ftz_ = _MM_GET_FLUSH_ZERO_MODE();
        daz_ = _MM_GET_DENORMALS_ZERO_MODE();
        _MM_SET_FLUSH_ZERO_MODE(_MM_FLUSH_ZERO_ON);
        _MM_SET_DENORMALS_ZERO_MODE(_MM_DENORMALS_ZERO_ON);
#elif defined(SX_GPU_FTZ_APPLE)
        fegetenv(&env_);
        fesetenv(FE_DFL_DISABLE_DENORMS_ENV);
#elif defined(SX_GPU_FTZ_FPCR_MSVC)
        fpcr_ = _ReadStatusReg(ARM64_FPCR);
        _WriteStatusReg(ARM64_FPCR, fpcr_ | kFZ);
#elif defined(SX_GPU_FTZ_FPCR)
        __asm__ __volatile__ ("mrs %0, fpcr" : "=r" (fpcr_) : : "memory");
        const unsigned long long fz = fpcr_ | kFZ;
        __asm__ __volatile__ ("msr fpcr, %0" : : "r" (fz) : "memory");
#endif
    }

    ~FlushToZero()
    {
#if defined(SX_GPU_FTZ_X86)
        _MM_SET_FLUSH_ZERO_MODE(ftz_);
        _MM_SET_DENORMALS_ZERO_MODE(daz_);
#elif defined(SX_GPU_FTZ_APPLE)
        fesetenv(&env_);
#elif defined(SX_GPU_FTZ_FPCR_MSVC)
        _WriteStatusReg(ARM64_FPCR, fpcr_);
#elif defined(SX_GPU_FTZ_FPCR)
        __asm__ __volatile__ ("msr fpcr, %0" : : "r" (fpcr_) : "memory");
#endif
    }

    FlushToZero(const FlushToZero&) = delete;
    FlushToZero& operator=(const FlushToZero&) = delete;

private:
#if defined(SX_GPU_FTZ_X86)
    unsigned int ftz_;
    unsigned int daz_;
#elif defined(SX_GPU_FTZ_APPLE)
    fenv_t env_;
#elif defined(SX_GPU_FTZ_FPCR_MSVC)
    __int64 fpcr_;
    static constexpr __int64 kFZ = __int64(1) << 24; // FPCR.FZ
#elif defined(SX_GPU_FTZ_FPCR)
    unsigned long long fpcr_;
    static constexpr unsigned long long kFZ = 1ull << 24; // FPCR.FZ
#endif
};
} // namespace SxGPUCompare

#endif // SX_GPU_COMPARE_H
