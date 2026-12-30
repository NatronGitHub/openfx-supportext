// functional_gpu_reference: the C++ reference build of SupportExt's GPU kernels (doc/gpu-layer.md, Sections 10 and
// 11) against SupportExt's CPU functions, with no GPU:
// - ofxsGPUCopyMaskMix against PixelCopierPremultMaskMix (ofxsCopier.h), over 1, 3 and 4 components, 8-bit, 16-bit
//   and float, (un)premult off and on, with both rules and Invert, the mask clamps, Fringe and Invert Mask, with and
//   without an original image and a mask, black and nearest source boundaries, a source smaller than, offset from,
//   or absent from the window, or with empty bounds, and Mix in {0, 0.3, 1, 2, -1, NaN}; samples 0, subnormals,
//   near FLT_MAX, +-inf and NaN; and the mix near the float overflow (+inf and -inf from finite products);
// - through the test kernel sxGPUTestPixel (gpu_test_kernels.h), ofxsGPUUnPremult, ofxsGPUPremultMaskMixPix and
//   ofxsGPUMaskMixPix against loops over ofxsUnPremult, ofxsPremultMaskMixPix and ofxsMaskMixPix, with the three
//   Mix clamps, over 1 to 4 components;
// - ofxsGPUMaskClampedWeight, ofxsGPUMaskFringe and ofxsGPUMaskFringeUnclamped against ofxsMaskClampedWeight,
//   ofxsMaskFringe and ofxsMaskFringeUnclamped, on masks in [-1, 3] (Fringe on the raw mask with the mask clamp
//   "weight", on the clamped mask with the others), +-inf, +-FLT_MAX and NaN, with and without Fringe and Invert Mask,
//   every mask clamp, and Mix in {0, 0.5, 1, 2, -0.5, -1, NaN};
// - ofxsGPUFilter1D's sum against the CPU 1D rule (a double sum, and where it is NaN the limit arithmetic
//   OFX::OfxsFilterLimit of ofxsFilter.h), with +-inf taps of different weights, a zero weight on an infinite tap, weights
//   above 1 on taps near FLT_MAX, and mixed-sign data; its minimum and maximum against std::min and std::max folds,
//   in both orders; the two-pass filter (ofxsGPUSeparableFirstPass) against the 1D rule applied twice;
//   ofxsGPUGather2D against a direct double sum with the same limit rule; all with Black and Nearest edges, inputs
//   larger than, smaller than, offset beyond the window plus the radius, absent, and with empty bounds, and edge
//   rectangles equal to, inside and larger than the source's bounds; positive kernels over a constant FLT_MAX source;
// - ofxsGPUStore against ofxsClampIfInt, exactly, on every half-code boundary; the accumulator's float-float accuracy
//   on its own, without R12's relative term;
// - the weight tables (ofxsGPUWeightExponent, ofxsGPUSplitWeight), the parameter blocks read back field by field,
//   the IEEE semantics of the backend (sxGPUTestIEEE), its rounding to nearest (sxGPUTestRounding) and the subnormal
//   probe ofxsGPUProbeSubnormals, which reports whether this backend flushes subnormals (the C++ reference doesn't, in
//   the default floating-point environment).
// The comparison is the GPU rule of Section 8 (R12): a float sample within a relative 1e-5 with an absolute floor of
// 1e-6, with the same NaN, +inf, -inf or finite class in every sample; an 8-bit or 16-bit sample within one code value.
// Prints one line per failed check (the first few of each family, then a count), and exits with 0 if all passed.
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <limits>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>

#include "MockHost.h"
#include "SxCheck.h"
#include "gpu_compare.h"

#include "ofxsCopier.h"
#include "ofxsFilter.h" // OfxsFilterLimit
#include "ofxsGPU.h"
#include "ofxsMacros.h" // OVERRIDE
#include "ofxsMaskMix.h"
#include "ofxsNonFinite.h"

#include "ofxsGPUReference.h"
OFXS_GPU_REFERENCE_BEGIN
#include "gpu_test_kernels.h"
OFXS_GPU_REFERENCE_END

#include "gpu_rounding_cases.h"

namespace {
namespace R = OFX::GPUReference;
using SxCheck::check;

constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

using SxGPUCompare::closeFloat;
using SxGPUCompare::closeMix;
using SxGPUCompare::closeSample;
using SxGPUCompare::closeSum;
using SxGPUCompare::mixScale;

// prints the first few failures of a family, and counts every check; what() makes the message, only for a failure
struct Family
{
    std::string name;
    int failures = 0;
    explicit Family(const std::string& n) : name(n) {}
    template <class F>
    void check(bool ok,
               F&& what)
    {
        if ( !SxCheck::count(ok) ) {
            if (++failures <= 8) {
                std::printf( "FAIL %s: %s\n", name.c_str(), what().c_str() );
            }
        }
    }
    ~Family()
    {
        if (failures > 8) {
            std::printf("FAIL %s: %d failures in all\n", name.c_str(), failures);
        }
    }
};

// The samples that a family accepts by the cancellation term only (closeMix, closeSum) are counted, printed (CI prints
// them in its own step, since ctest shows a passing test's output only on failure) and bounded: each ceiling is set
// just above the largest count measured, with Apple clang on arm64 and with GCC 13 at -O2, with and without
// -march=x86-64-v3, so that a loss of accuracy that still fits in the cancellation bound fails
// (measured 2026-12-25: the mix 0 with clang and GCC, up to 256 per family with GCC x86-64-v3; the 1D sum 96 with
// clang, 36 with GCC; two passes 18 and 0; the gather 0, and 12 with GCC x86-64-v3)
// (measured in CI at cb6f380, 2026-12-26: MSVC and MinGW 0 for the mix, 36 for the 1D sum, 0 for two passes and 0 for
// the gather; GCC 14 on arm64 256, 36, 0 and 12, as GCC x86-64-v3)
// One ceiling for every platform: the counts depend on whether the compiler contracts the CPU side's products into
// fused multiply-adds (GCC does by default where the target has FMA; Apple clang doesn't across statements), which no
// macro reports
constexpr int kMaxMixCancelled = 320; // per family of the mix
constexpr int kMaxFilter1DCancelled = 120;
constexpr int kMaxTwoPassCancelled = 30;
constexpr int kMaxGather2DCancelled = 20;

void
reportCancelled(const std::string& name,
                int n,
                int ceiling)
{
    std::printf("%s: %d samples within the cancellation bound only (at most %d)\n", name.c_str(), n, ceiling);
    SxCheck::check( n <= ceiling, name + ": the samples within the cancellation bound only are at most the ceiling" );
}

template <class PIX> constexpr int kMaxValue = std::is_same<PIX, float>::value ? 1 : (int)(std::numeric_limits<PIX>::max)();
template <class PIX> const char* depthName() { return sizeof(PIX) == 1 ? kOfxBitDepthByte : (sizeof(PIX) == 2 ? kOfxBitDepthShort : kOfxBitDepthFloat); }
template <class PIX> int depthCode() { return sizeof(PIX) == 1 ? OFXS_GPU_DEPTH_UBYTE : (sizeof(PIX) == 2 ? OFXS_GPU_DEPTH_USHORT : OFXS_GPU_DEPTH_FLOAT); }

// a deterministic pick in [0, n) for (x, y, c, seed)
unsigned
pick(int x,
     int y,
     int c,
     int seed,
     unsigned n)
{
    std::uint32_t h = 2166136261u;
    for (int v : { x, y, c, seed }) {
        h = (h ^ (std::uint32_t)v) * 16777619u;
        h ^= h >> 13;
    }

    return h % n;
}

// the sample pools: every special float, and the edges of the integer ranges
template <class PIX>
PIX
poolSample(unsigned k)
{
    if constexpr (std::is_same<PIX, float>::value) {
        static const float pool[] = { 0.f, -0.f, 1e-40f, 1e-8f, 0.25f, 0.5f, 1.f, 1.5f, -0.5f, 2.f, 0.75f, 3e38f, FLT_MAX,
                                      -FLT_MAX, kInf, -kInf, kNaN, 0.3f };
        return pool[k % std::size(pool)];
    } else {
        const int m = kMaxValue<PIX>;
        const int pool[] = { 0, 1, 2, m / 3, m / 2, m - 1, m, m, 0 };
        return (PIX)pool[k % std::size(pool)];
    }
}

// an image of the fake host and its GPU descriptor: rows of the bounds' width plus two samples of padding
template <class PIX>
struct TestImage
{
    OfxRectI bounds;
    int n;
    int stride;
    std::vector<PIX> data;
    SxMock::Props props;
    std::unique_ptr<OFX::Image> image;

    TestImage(const OfxRectI& b,
              int nComponents)
        : bounds(b)
        , n(nComponents)
        , stride( (b.x2 - b.x1) * nComponents + 2 )
        , data( (std::size_t)stride * (std::size_t)(std::max)(0, b.y2 - b.y1) + 1, PIX() )
    {
        if (n != 2) { // (the fake host has no XY images: only the GPU descriptor is used)
            SxMock::setImageProps(props, data.data(), b, b,
                                  (n == 4) ? kOfxImageComponentRGBA : (n == 3) ? kOfxImageComponentRGB : kOfxImageComponentAlpha,
                                  depthName<PIX>(), kOfxImageUnPreMultiplied, "img");
            props.i[kOfxImagePropRowBytes] = { stride * (int)sizeof(PIX) };
            image.reset( new OFX::Image( props.handle() ) );
        }
    }

    bool has(std::int64_t x, std::int64_t y) const { return x >= bounds.x1 && x < bounds.x2 && y >= bounds.y1 && y < bounds.y2; }
    PIX& at(int x, int y, int c) { return data[(std::size_t)(y - bounds.y1) * stride + (std::size_t)(x - bounds.x1) * n + c]; }
    const PIX& at(int x, int y, int c) const { return data[(std::size_t)(y - bounds.y1) * stride + (std::size_t)(x - bounds.x1) * n + c]; }
    const PIX* pixel(int x, int y) const { return has(x, y) ? &at(x, y, 0) : nullptr; }

    void fill(int seed,
              bool alphaPool = false)
    {
        for (int y = bounds.y1; y < bounds.y2; ++y) {
            for (int x = bounds.x1; x < bounds.x2; ++x) {
                for (int c = 0; c < n; ++c) {
                    at(x, y, c) = poolSample<PIX>( pick(x, y, alphaPool ? c + 7 : c, seed, 1000u) );
                }
            }
        }
    }

    OfxsGPUImageDesc desc() const
    {
        OfxsGPUImageDesc d;
        d.x1 = bounds.x1;
        d.y1 = bounds.y1;
        d.x2 = bounds.x2;
        d.y2 = bounds.y2;
        d.rowStride = stride;
        d.nComponents = n;
        d.depth = depthCode<PIX>();
        d.present = 1;

        return d;
    }

    const std::uint8_t* bytes() const { return reinterpret_cast<const std::uint8_t*>( data.data() ); }
    std::uint8_t* bytes() { return reinterpret_cast<std::uint8_t*>( data.data() ); }
};

OfxsGPUImageDesc
absentDesc()
{
    OfxsGPUImageDesc d;
    std::memset( &d, 0, sizeof(d) );
    d.depth = OFXS_GPU_DEPTH_FLOAT;

    return d;
}

template <class PIX>
OfxsGPUImageDesc
descOf(const TestImage<PIX>* img)
{
    return img ? img->desc() : absentDesc();
}

template <class PIX>
const std::uint8_t*
bytesOf(const TestImage<PIX>* img)
{
    return img ? img->bytes() : nullptr;
}

OfxsGPUWindow
win(const OfxRectI& r)
{
    OfxsGPUWindow w;
    w.x1 = r.x1;
    w.y1 = r.y1;
    w.x2 = r.x2;
    w.y2 = r.y2;

    return w;
}

// the fake host has no abort
int
neverAbort(OfxImageEffectHandle)
{
    return 0;
}

class TestEffect
    : public OFX::ImageEffect
{
public:
    explicit TestEffect(OfxImageEffectHandle handle)
        : OFX::ImageEffect(handle)
    {
    }

private:
    void render(const OFX::RenderArguments& /*args*/) OVERRIDE {}
};

const double kMixes[] = { 0., 0.3, 1., 2., -1., std::numeric_limits<double>::quiet_NaN() };

std::string
fmt(const char* f,
    double a,
    double b = 0.,
    double c = 0.)
{
    char s[256];
    std::snprintf(s, sizeof(s), f, a, b, c);

    return s;
}

// ofxsGPUCopyMaskMix against PixelCopierPremultMaskMix, for one depth and component count
template <class PIX, int nC>
void
checkCopy(OFX::ImageEffect& effect)
{
    constexpr int maxValue = kMaxValue<PIX>;
    Family fam( std::string("ofxsGPUCopyMaskMix ") + depthName<PIX>() + fmt(" %g components", nC) );
    int cancelled = 0;
    const OfxRectI window = { 0, 0, 6, 4 };
    const OfxRectI srcBounds[] = { window, { 2, 1, 5, 3 }, { 3, 1, 3, 3 } };
    const OfxRectI origBounds[] = { window, { 1, 0, 6, 3 } };
    TestImage<PIX> maskImg(window, 1);
    maskImg.fill(5);
    if constexpr (std::is_same<PIX, float>::value) {
        static const float maskPool[] = { 0.f, 0.25f, 0.5f, 1.f, 1.5f, -0.5f, kNaN, kInf, -kInf, 1e-40f, FLT_MAX, 0.75f };
        for (int x = 0; x < 6; ++x) {
            for (int y = 0; y < 4; ++y) {
                maskImg.at(x, y, 0) = maskPool[pick(x, y, 0, 11, 1000u) % std::size(maskPool)];
            }
        }
    }
    for (int srcCase = 0; srcCase < 4; ++srcCase) {
        std::unique_ptr<TestImage<PIX> > src( (srcCase < 3) ? new TestImage<PIX>(srcBounds[srcCase], nC) : nullptr );
        if (src) {
            src->fill(1 + srcCase, true);
        }
        for (int origCase = 0; origCase < 3; ++origCase) {
            std::unique_ptr<TestImage<PIX> > orig( (origCase < 2) ? new TestImage<PIX>(origBounds[origCase], nC) : nullptr );
            if (orig) {
                orig->fill(20 + origCase, true);
            }
            for (int maskCase = 0; maskCase < 3; ++maskCase) { // none, a mask image, masking without an image
                const TestImage<PIX>* mask = (maskCase == 1) ? &maskImg : nullptr;
                for (int v = 0; v < 2 * 2 * 3 * 3 * 2 * 2 * 2; ++v) {
                    const int boundary = v % 2;
                    const int premult = (v / 2) % 2;
                    const int prem = (v / 4) % 3; // legacy, legacy with Invert, reference
                    const int maskClamp = (v / 12) % 3;
                    const int fringe = (v / 36) % 2;
                    const int maskInvert = (v / 72) % 2;
                    const int reference = (prem == 2);
                    const int invert = (prem == 1) || ( reference && (v / 144) % 2 );
                    if ( (!premult && prem) || ( !maskCase && (maskClamp || fringe || maskInvert) ) || ( !reference && v >= 144 ) ) {
                        continue; // the same case as another one
                    }
                    for (double mix : kMixes) {
                        TestImage<PIX> dstC(window, nC), dstG(window, nC);
                        OFX::PixelCopierPremultMaskMix<PIX, nC, maxValue, PIX, nC, maxValue> copier(effect);
                        copier.setDstImg( dstC.image.get() );
                        copier.setSrcImg(src ? src->image.get() : nullptr, boundary);
                        copier.setOrigImg(orig ? orig->image.get() : nullptr);
                        copier.setPremultMaskMix(premult, 3, mix, invert,
                                                 reference ? OFX::PremultRuleEnum::ePremultRuleReference : OFX::PremultRuleEnum::ePremultRuleLegacy);
                        copier.doMasking(maskCase != 0);
                        copier.setMaskImg(mask ? mask->image.get() : nullptr, maskInvert, fringe, static_cast<OFX::MaskClampEnum>(maskClamp));
                        copier.setRenderWindow( window, OfxPointD{ 1., 1. } );
                        copier.process();

                        OfxsGPUCopyParams p;
                        std::memset( &p, 0, sizeof(p) );
                        p.win = win(window);
                        p.srcDesc = descOf( src.get() );
                        p.origDesc = descOf( orig.get() );
                        p.maskDesc = descOf(mask);
                        p.dstDesc = dstG.desc();
                        p.srcBoundary = boundary;
                        p.mm.premult = premult;
                        p.mm.premultChannel = 3;
                        p.mm.premultInvert = invert;
                        p.mm.premultRule = reference ? OFXS_GPU_PREMULT_RULE_REFERENCE : OFXS_GPU_PREMULT_RULE_LEGACY;
                        p.mm.domask = (maskCase != 0);
                        p.mm.maskInvert = maskInvert;
                        p.mm.maskFringe = fringe;
                        p.mm.maskClamp = maskClamp;
                        p.mm.mixClamp = OFXS_GPU_MIX_CLAMP; // the copier's
                        p.mm.mix = (float)mix;
                        R::forEachPixel(window, [&](int ix, int iy) {
                            R::ofxsGPUCopyMaskMix( &p, bytesOf( src.get() ), bytesOf( orig.get() ), bytesOf(mask), dstG.bytes(), ix, iy );
                        });
                        for (int y = window.y1; y < window.y2; ++y) {
                            for (int x = window.x1; x < window.x2; ++x) {
                                for (int c = 0; c < nC; ++c) {
                                    const PIX g = dstG.at(x, y, c), e = dstC.at(x, y, c);
                                    double scale = 0.;
                                    if constexpr (std::is_same<PIX, float>::value) {
                                        const float* srcPix = nullptr; // the source pixel of (x, y), at the nearest pixel with the nearest boundary
                                        if ( src && (src->bounds.x1 < src->bounds.x2) && (src->bounds.y1 < src->bounds.y2) ) {
                                            srcPix = boundary ? &src->at( (std::min)( (std::max)(x, src->bounds.x1), src->bounds.x2 - 1 ),
                                                                          (std::min)( (std::max)(y, src->bounds.y1), src->bounds.y2 - 1 ), 0 )
                                                              : src->pixel(x, y);
                                        }
                                        scale = mixScale( { srcPix, orig ? orig->pixel(x, y) : nullptr }, c, mix,
                                                          mask ? (double)mask->at(x, y, 0) : 1. );
                                    }
                                    fam.check( closeMix(g, e, scale, &cancelled),
                                               [&] { return std::string(fmt("src case %g, orig case %g, mask case %g", srcCase, origCase, maskCase) +
                                               fmt(", boundary %g premult %g rule %g", boundary, premult, reference) +
                                               fmt(" invert %g maskClamp %g fringe %g", invert, maskClamp, fringe) +
                                               fmt(" maskInvert %g mix %g", maskInvert, mix) +
                                               fmt(": (%g, %g) c", x, y) + fmt(" %g: %.9g, expected %.9g", c, (double)g, (double)e)); });
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    if constexpr (std::is_same<PIX, float>::value) {
        reportCancelled(fam.name, cancelled, kMaxMixCancelled);
    }
}

// the mix near the float overflow, through ofxsGPUCopyMaskMix: float RGBA, premult off, a mask of FLT_MAX with the
// mask clamp none and Mix 0.3, a processed sample t and an original sample s: +inf for (3e38, 2e38), -inf swapped
void
checkMixOverflow(OFX::ImageEffect& effect)
{
    const OfxRectI window = { 0, 0, 1, 1 };
    for (int swap = 0; swap < 2; ++swap) {
        TestImage<float> src(window, 4), orig(window, 4), mask(window, 1), dstC(window, 4), dstG(window, 4);
        for (int c = 0; c < 4; ++c) {
            src.at(0, 0, c) = swap ? 2e38f : 3e38f;
            orig.at(0, 0, c) = swap ? 3e38f : 2e38f;
        }
        mask.at(0, 0, 0) = FLT_MAX;
        OFX::PixelCopierPremultMaskMix<float, 4, 1, float, 4, 1> copier(effect);
        copier.setDstImg( dstC.image.get() );
        copier.setSrcImg( src.image.get() );
        copier.setOrigImg( orig.image.get() );
        copier.setPremultMaskMix(false, 3, 0.3);
        copier.doMasking(true);
        copier.setMaskImg(mask.image.get(), false, false, OFX::MaskClampEnum::eMaskClampNone);
        copier.setRenderWindow( window, OfxPointD{ 1., 1. } );
        copier.process();
        OfxsGPUCopyParams p;
        std::memset( &p, 0, sizeof(p) );
        p.win = win(window);
        p.srcDesc = src.desc();
        p.origDesc = orig.desc();
        p.maskDesc = mask.desc();
        p.dstDesc = dstG.desc();
        p.mm.premultChannel = 3;
        p.mm.domask = 1;
        p.mm.mix = 0.3f;
        R::forEachPixel(window, [&](int ix, int iy) {
            R::ofxsGPUCopyMaskMix(&p, src.bytes(), orig.bytes(), mask.bytes(), dstG.bytes(), ix, iy);
        });
        const float expected = swap ? -kInf : kInf;
        check(dstG.at(0, 0, 0) == expected && dstC.at(0, 0, 0) == expected,
              fmt("the mix near the float overflow, t = %g, s = %g: GPU %g", swap ? 2e38 : 3e38, swap ? 3e38 : 2e38, dstG.at(0, 0, 0)) +
              fmt(", CPU %g", dstC.at(0, 0, 0)));
    }
}

// sxGPUTestPixel against ofxsUnPremult, ofxsPremultMaskMixPix and ofxsMaskMixPix
template <class PIX, int nC>
void
checkPixelFunctions()
{
    constexpr int maxValue = kMaxValue<PIX>;
    Family fam( std::string("pixel functions ") + depthName<PIX>() + fmt(" %g components", nC) );
    int cancelled = 0;
    const OfxRectI window = { 0, 0, 8, 3 };
    TestImage<PIX> src( { 0, 0, 7, 3 }, nC ), mask(window, 1);
    src.fill(31, true);
    mask.fill(32);
    for (int v = 0; v < 2 * 3 * 2 * 3 * 2 * 2 * 3; ++v) {
        const int premult = v % 2;
        const int prem = (v / 2) % 3;
        const int domask = (v / 6) % 2;
        const int maskClamp = (v / 12) % 3;
        const int fringe = (v / 36) % 2;
        const int maskInvert = (v / 72) % 2;
        const int mixClamp = (v / 144) % 3;
        const int reference = (prem == 2);
        const int invert = (prem == 1);
        if ( (!premult && prem) || ( !domask && (maskClamp || fringe || maskInvert) ) ) {
            continue;
        }
        for (double mix : kMixes) {
            TestImage<float> unpG(window, 4);
            TestImage<PIX> dstG(window, nC), dst2G(window, nC);
            R::SxGPUPixelParams p;
            std::memset( &p, 0, sizeof(p) );
            p.win = win(window);
            p.srcDesc = src.desc();
            p.maskDesc = mask.desc();
            p.unpDesc = unpG.desc();
            p.dstDesc = dstG.desc();
            p.dst2Desc = dst2G.desc();
            p.mm.premult = premult;
            p.mm.premultChannel = 3;
            p.mm.premultInvert = invert;
            p.mm.premultRule = reference;
            p.mm.domask = domask;
            p.mm.maskInvert = maskInvert;
            p.mm.maskFringe = fringe;
            p.mm.maskClamp = maskClamp;
            p.mm.mixClamp = mixClamp;
            p.mm.mix = (float)mix;
            R::forEachPixel(window, [&](int ix, int iy) {
                R::sxGPUTestPixel(&p, src.bytes(), mask.bytes(), unpG.bytes(), dstG.bytes(), dst2G.bytes(), ix, iy);
            });
            const OFX::PremultRuleEnum rule = reference ? OFX::PremultRuleEnum::ePremultRuleReference : OFX::PremultRuleEnum::ePremultRuleLegacy;
            const std::string id = fmt("premult %g rule %g invert %g", premult, reference, invert) +
                                   fmt(" domask %g maskClamp %g fringe %g", domask, maskClamp, fringe) +
                                   fmt(" maskInvert %g mixClamp %g mix %g", maskInvert, mixClamp, mix);
            for (int y = window.y1; y < window.y2; ++y) {
                for (int x = window.x1; x < window.x2; ++x) {
                    const PIX* srcPix = src.pixel(x, y);
                    float unp[4];
                    OFX::ofxsUnPremult<PIX, nC, maxValue>(srcPix, unp, premult, 3, invert, rule);
                    for (int c = 0; c < 4; ++c) {
                        fam.check( closeFloat(unpG.at(x, y, c), unp[c]),
                                   [&] { return std::string("ofxsGPUUnPremult, " + id + fmt(": (%g, %g) c %g", x, y, c) + fmt(": %.9g, expected %.9g", unpG.at(x, y, c), unp[c])); });
                    }
                    PIX d[nC], d2[nC];
                    OFX::ofxsPremultMaskMixPix<PIX, nC, maxValue, true>(unp, premult, 3, invert, x, y, srcPix, domask, mask.image.get(), (float)mix,
                                                                        maskInvert, d, fringe, static_cast<OFX::MaskClampEnum>(maskClamp),
                                                                        static_cast<OFX::MixClampEnum>(mixClamp), rule);
                    float tmp[4];
                    for (int c = 0; c < 4; ++c) {
                        tmp[c] = unp[c] * maxValue;
                    }
                    OFX::ofxsMaskMixPix<PIX, nC, maxValue, true>(tmp, x, y, srcPix, domask, mask.image.get(), (float)mix, maskInvert, d2, fringe,
                                                                 static_cast<OFX::MaskClampEnum>(maskClamp), static_cast<OFX::MixClampEnum>(mixClamp));
                    for (int c = 0; c < nC; ++c) {
                        double scale = 0.;
                        if constexpr (std::is_same<PIX, float>::value) {
                            scale = mixScale( { srcPix, unp }, c, mix, domask ? (double)mask.at(x, y, 0) : 1. );
                        }
                        fam.check( closeMix(dstG.at(x, y, c), d[c], scale, &cancelled),
                                   [&] { return std::string("ofxsGPUPremultMaskMixPix, " + id + fmt(": (%g, %g) c %g", x, y, c) +
                                   fmt(": %.9g, expected %.9g", (double)dstG.at(x, y, c), (double)d[c])); });
                        fam.check( closeMix(dst2G.at(x, y, c), d2[c], scale, &cancelled),
                                   [&] { return std::string("ofxsGPUMaskMixPix, " + id + fmt(": (%g, %g) c %g", x, y, c) +
                                   fmt(": %.9g, expected %.9g", (double)dst2G.at(x, y, c), (double)d2[c])); });
                    }
                }
            }
        }
    }
    if constexpr (std::is_same<PIX, float>::value) {
        reportCancelled(fam.name, cancelled, kMaxMixCancelled);
    }
}

// ---- the filters ----

// the CPU 1D rule (Section 8.2): the double sum, and where it is NaN the limit arithmetic of ofxsFilter.h, rounded to
// float as the CPU filters convert; *sumAbs is the sum of |w v| over the finite taps (the scale of the rounding errors)
float
cpuRule(const std::vector<double>& w,
        const std::vector<float>& v,
        double* sumAbs = nullptr)
{
    double s = 0.;
    double a = 0.;
    for (std::size_t k = 0; k < w.size(); ++k) {
        s += w[k] * (double)v[k];
        a += std::isfinite(v[k]) ? std::fabs(w[k] * (double)v[k]) : 0.;
    }
    if (sumAbs) {
        *sumAbs = a;
    }
    if ( !std::isnan(s) ) {
        return OFX::roundFromDouble<float>(s);
    }
    OFX::OfxsFilterLimit l;
    for (std::size_t k = 0; k < w.size(); ++k) {
        if ( std::isnan(v[k]) ) {
            return kNaN;
        }
        l += w[k] * OFX::OfxsFilterLimit(v[k]);
    }

    return OFX::roundFromDouble<float>( l.value() );
}

// the fetch of Section 9.1, written again for the tests: the edge mode on the rectangle r, then black outside the
// image's bounds or without an image; normalized
template <class PIX>
float
refFetch(const TestImage<PIX>* img,
         std::int64_t x,
         std::int64_t y,
         int c,
         int edge,
         const OfxRectI& r)
{
    if ( (r.x1 >= r.x2) || (r.y1 >= r.y2) ) {
        return 0.f;
    }
    if (edge == OFXS_GPU_EDGE_NEAREST) {
        x = (std::max)( (std::int64_t)r.x1, (std::min)(x, (std::int64_t)r.x2 - 1) );
        y = (std::max)( (std::int64_t)r.y1, (std::min)(y, (std::int64_t)r.y2 - 1) );
    } else if ( (x < r.x1) || (x >= r.x2) || (y < r.y1) || (y >= r.y2) ) {
        return 0.f;
    }
    if ( !img || !img->has(x, y) ) {
        return 0.f;
    }
    const PIX v = img->at( (int)x, (int)y, c );

    return std::is_same<PIX, float>::value ? (float)v : (float)v / (float)kMaxValue<PIX>;
}

// a float source with mostly finite values (mixed signs, HDR, near FLT_MAX) and a few +-inf and NaN
void
fillFilterSource(TestImage<float>& img,
                 int seed,
                 bool special)
{
    static const float finite[] = { -1000.f, 1000.f, 0.5f, -0.25f, 1e-3f, 3e38f, -3e38f, 1.f, 2.f, 7.f, 1e-40f, 0.f, FLT_MAX, -FLT_MAX };
    static const float nonFinite[] = { kInf, -kInf, kNaN };
    for (int y = img.bounds.y1; y < img.bounds.y2; ++y) {
        for (int x = img.bounds.x1; x < img.bounds.x2; ++x) {
            for (int c = 0; c < img.n; ++c) {
                const unsigned k = pick(x, y, c, seed, 1000u);
                img.at(x, y, c) = (special && k % 10 == 0) ? nonFinite[(k / 10) % 3] : finite[k % std::size(finite)];
            }
        }
    }
}

struct Kernel1D
{
    const char* name;
    std::vector<double> w;
};

const std::vector<Kernel1D>&
kernels1D()
{
    static const std::vector<Kernel1D> k = {
        { "box 3", { 1. / 3., 1. / 3., 1. / 3. } },
        { "binomial 5", { 1. / 16., 4. / 16., 6. / 16., 4. / 16., 1. / 16. } },
        { "derivative", { -0.5, 0., 0.5 } },
        { "sharpen (weights above 1)", { -2., 5., -2. } },
        { "zero weights", { 0.25, 0., 0.5, 0., 0.25 } },
        { "asymmetric", { 0.1, 0.7, 0.2000001 } },
    };

    return k;
}

// the table of ofxsGPUFilter1D for w, checked to exist
OFX::GPUWeightTable
weightTable(const std::vector<double>& w,
            const std::string& name)
{
    const std::optional<OFX::GPUWeightTable> t = OFX::ofxsGPUWeightTable(w);
    check(t.has_value(), "ofxsGPUWeightTable: " + name);

    return t ? *t : OFX::GPUWeightTable{};
}

// one launch of ofxsGPUFilter1D (sum, min or max) of src into dst over window
void
runFilter1D(const TestImage<float>* src,
            const OfxsGPUImageDesc& srcDesc,
            TestImage<float>& dst,
            const OfxRectI& window,
            const OfxRectI& edgeRect,
            int edge,
            int axis,
            int radius,
            int reduction,
            int reverseOrder,
            const std::vector<OfxsGPUWeight>& table,
            float scaleUp)
{
    OfxsGPUFilter1DParams p;
    std::memset( &p, 0, sizeof(p) );
    p.win = win(window);
    p.srcDesc = srcDesc;
    p.dstDesc = dst.desc();
    p.edgeRect = win(edgeRect);
    p.edge = edge;
    p.axis = axis;
    p.radius = radius;
    p.reduction = reduction;
    p.reverseOrder = reverseOrder;
    p.scaleUp = scaleUp;
    R::forEachPixel(window, [&](int ix, int iy) {
        R::ofxsGPUFilter1D(&p, bytesOf(src), table.empty() ? nullptr : table.data(), dst.bytes(), ix, iy);
    });
}

// the source cases of the filters, around the window {0, 0, 7, 5} and radius 2: larger, smaller, offset beyond the
// window plus the radius, empty bounds, absent
const OfxRectI kFilterWindow = { 0, 0, 7, 5 };
const OfxRectI kFilterSources[] = { { -3, -3, 10, 8 }, { 2, 1, 5, 3 }, { 12, 9, 15, 11 }, { 4, 2, 4, 2 } };
constexpr int kFilterSourceCases = 5;

std::unique_ptr<TestImage<float> >
filterSource(int s,
             int nC,
             bool special)
{
    if (s >= 4) {
        return nullptr;
    }
    std::unique_ptr<TestImage<float> > img( new TestImage<float>(kFilterSources[s], nC) );
    fillFilterSource(*img, 40 + s, special);

    return img;
}

// the edge rectangle: the source's bounds, a smaller one inside them, or a larger one, as a plug-in's region of
// definition over a cropped input (also for an absent source: then black)
constexpr int kEdgeRectCases = 3;

OfxRectI
edgeRectOf(const TestImage<float>* src,
           int e)
{
    const OfxRectI b = src ? src->bounds : OfxRectI{ 0, 0, 0, 0 };

    return (e == 0) ? b : (e == 1) ? OfxRectI{ b.x1 + 1, b.y1, b.x2 - 1, b.y2 - 1 } : OfxRectI{ b.x1 - 2, b.y1 - 1, b.x2 + 3, b.y2 + 2 };
}

void
checkFilter1D()
{
    Family fam("ofxsGPUFilter1D sum");
    Family famMinMax("ofxsGPUFilter1D min and max");
    int cancelled = 0;
    for (const Kernel1D& k : kernels1D()) {
        const OFX::GPUWeightTable wt = weightTable(k.w, k.name);
        const std::vector<OfxsGPUWeight>& table = wt.weights;
        const float scaleUp = wt.scaleUp;
        const int r = (int)k.w.size() / 2;
        for (int s = 0; s < kFilterSourceCases; ++s) {
            for (int nC : { 1, 3 }) {
                std::unique_ptr<TestImage<float> > src = filterSource(s, nC, true);
                for (int e = 0; e < kEdgeRectCases; ++e) {
                    const OfxRectI edgeRect = edgeRectOf(src.get(), e);
                    for (int edge : { OFXS_GPU_EDGE_BLACK, OFXS_GPU_EDGE_NEAREST }) {
                        for (int axis = 0; axis < 2; ++axis) {
                            TestImage<float> dst(kFilterWindow, nC);
                            runFilter1D(src.get(), descOf( src.get() ), dst, kFilterWindow, edgeRect, edge, axis, r, OFXS_GPU_REDUCE_SUM, 0, table,
                                        scaleUp);
                            for (int y = 0; y < 5; ++y) {
                                for (int x = 0; x < 7; ++x) {
                                    for (int c = 0; c < nC; ++c) {
                                        std::vector<float> v;
                                        for (int i = -r; i <= r; ++i) {
                                            v.push_back( refFetch(src.get(), x + (axis ? 0 : i), y + (axis ? i : 0), c, edge, edgeRect) );
                                        }
                                        double sumAbs = 0.;
                                        const float expected = cpuRule(k.w, v, &sumAbs);
                                        fam.check( closeSum(dst.at(x, y, c), expected, sumAbs, v.size(), &cancelled),
                                                   [&] { return std::string(std::string(k.name) + fmt(", source %g, edge rect %g, edge %g", s, e, edge) +
                                                   fmt(", axis %g: (%g, %g)", axis, x, y) + fmt(" c %g: %.9g, expected %.9g", c, dst.at(x, y, c), expected)); });
                                    }
                                }
                            }
                            if (r != 2) {
                                continue;
                            }
                            // the minimum and maximum folds, both orders, NaN included
                            for (int red : { OFXS_GPU_REDUCE_MIN, OFXS_GPU_REDUCE_MAX }) {
                                for (int rev = 0; rev < 2; ++rev) {
                                    TestImage<float> mm(kFilterWindow, nC);
                                    runFilter1D(src.get(), descOf( src.get() ), mm, kFilterWindow, edgeRect, edge, axis, r, red, rev,
                                                std::vector<OfxsGPUWeight>(), 1.f);
                                    for (int y = 0; y < 5; ++y) {
                                        for (int x = 0; x < 7; ++x) {
                                            for (int c = 0; c < nC; ++c) {
                                                float acc = 0.f;
                                                for (int i = -r; i <= r; ++i) {
                                                    const float t = refFetch(src.get(), x + (axis ? 0 : i), y + (axis ? i : 0), c, edge, edgeRect);
                                                    if (i == -r) {
                                                        acc = t;
                                                    } else if (red == OFXS_GPU_REDUCE_MIN) {
                                                        acc = rev ? (std::min)(t, acc) : (std::min)(acc, t);
                                                    } else {
                                                        acc = rev ? (std::max)(t, acc) : (std::max)(acc, t);
                                                    }
                                                }
                                                famMinMax.check( SxCheck::sameBits(mm.at(x, y, c), acc) ||
                                                                 ( std::isnan(acc) && std::isnan( mm.at(x, y, c) ) ),
                                                                     [&] { return std::string(fmt("reduction %g reversed %g, source %g", red, rev, s) +
                                                                 fmt(", edge %g axis %g: (%g, ", edge, axis, x) +
                                                                 fmt("%g) c %g: %.9g", y, c, mm.at(x, y, c)) + fmt(", expected %.9g", acc)); });
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    reportCancelled(fam.name, cancelled, kMaxFilter1DCancelled);
}

// the two-pass separable filter: the first pass over ofxsGPUSeparableFirstPass's window into a float scratch image,
// the second pass from it, against the 1D rule applied twice (along x on each row, rounded to float, then along y)
// with the edge rectangle, as the single pass and the gather use it
void
checkTwoPass()
{
    Family fam("ofxsGPUFilter1D two passes");
    int cancelled = 0;
    for (const Kernel1D& k : kernels1D()) {
        const OFX::GPUWeightTable wt = weightTable(k.w, k.name);
        const std::vector<OfxsGPUWeight>& table = wt.weights;
        const float scaleUp = wt.scaleUp;
        const int r = (int)k.w.size() / 2;
        for (int s = 0; s < kFilterSourceCases; ++s) {
            std::unique_ptr<TestImage<float> > src = filterSource(s, 1, true);
            for (int e = 0; e < kEdgeRectCases; ++e) {
                const OfxRectI edgeRect = edgeRectOf(src.get(), e);
                for (int edge : { OFXS_GPU_EDGE_BLACK, OFXS_GPU_EDGE_NEAREST }) {
                    const OfxRectI srcBounds = src ? src->bounds : OfxRectI{ 0, 0, 0, 0 };
                    const OfxRectI passWindow = OFX::ofxsGPUSeparableFirstPass(kFilterWindow, edgeRect, srcBounds, r, edge);
                    TestImage<float> scratch(passWindow, 1);
                    runFilter1D(src.get(), descOf( src.get() ), scratch, passWindow, edgeRect, edge, 0, r, OFXS_GPU_REDUCE_SUM, 0, table, scaleUp);
                    TestImage<float> dst(kFilterWindow, 1);
                    runFilter1D(&scratch, scratch.desc(), dst, kFilterWindow, passWindow, edge, 1, r, OFXS_GPU_REDUCE_SUM, 0, table, scaleUp);
                    const OfxRectI& er = edgeRect;
                    for (int y = 0; y < 5; ++y) {
                        for (int x = 0; x < 7; ++x) {
                            std::vector<float> column;
                            double sumAbs2 = 0.; // the first pass's sumAbs and the second's, weighted
                            for (int j = -r; j <= r; ++j) {
                                std::int64_t row = y + j;
                                const bool empty = (er.x1 >= er.x2) || (er.y1 >= er.y2);
                                if (edge == OFXS_GPU_EDGE_NEAREST) {
                                    row = (std::max)( (std::int64_t)er.y1, (std::min)(row, (std::int64_t)er.y2 - 1) );
                                }
                                if ( empty || (row < er.y1) || (row >= er.y2) ) {
                                    column.push_back(0.f);
                                    continue;
                                }
                                std::vector<float> v;
                                for (int i = -r; i <= r; ++i) {
                                    v.push_back( refFetch(src.get(), x + i, row, 0, edge, er) );
                                }
                                double rowAbs = 0.;
                                column.push_back( cpuRule(k.w, v, &rowAbs) );
                                sumAbs2 += std::fabs(k.w[j + r]) * rowAbs;
                            }
                            double colAbs = 0.;
                            const float expected = cpuRule(k.w, column, &colAbs);
                            fam.check( closeSum(dst.at(x, y, 0), expected, sumAbs2 + colAbs, 2 * column.size(), &cancelled),
                                       [&] { return std::string(std::string(k.name) + fmt(", source %g, edge rect %g, edge %g", s, e, edge) +
                                       fmt(": (%g, %g): %.9g", x, y, dst.at(x, y, 0)) + fmt(", expected %.9g", expected)); });
                        }
                    }
                }
            }
        }
    }
    reportCancelled(fam.name, cancelled, kMaxTwoPassCancelled);
}

// ofxsGPUGather2D against the direct double sum with the limit rule
void
checkGather2D()
{
    Family fam("ofxsGPUGather2D");
    int cancelled = 0;
    std::vector<OFX::GPUTapWeight> disc, custom = {
        { 0, 0, 2.5 }, { 1, 0, -0.75 }, { -1, 1, -0.75 }, { 2, -1, 0. }, { 0, 2, 0.3 }, { -2, -2, 0.125 },
    };
    for (int dy = -2; dy <= 2; ++dy) {
        for (int dx = -2; dx <= 2; ++dx) {
            if (dx * dx + dy * dy <= 4) {
                disc.push_back( { dx, dy, 1. / 13. } );
            }
        }
    }
    for (const std::vector<OFX::GPUTapWeight>* taps : { &disc, &custom }) {
        const std::optional<OFX::GPUTapTable> tt = OFX::ofxsGPUTapTable(*taps);
        check(tt.has_value(), "ofxsGPUTapTable");
        const std::vector<OfxsGPUTap> table = tt ? tt->taps : std::vector<OfxsGPUTap>();
        const float scaleUp = tt ? tt->scaleUp : 0.f;
        std::vector<double> w;
        for (const OFX::GPUTapWeight& t : *taps) {
            w.push_back(t.w);
        }
        for (int s = 0; s < kFilterSourceCases; ++s) {
            std::unique_ptr<TestImage<float> > src = filterSource(s, 3, true);
            for (int e = 0; e < kEdgeRectCases; ++e) {
                const OfxRectI edgeRect = edgeRectOf(src.get(), e);
                for (int edge : { OFXS_GPU_EDGE_BLACK, OFXS_GPU_EDGE_NEAREST }) {
                    TestImage<float> dst(kFilterWindow, 3);
                    OfxsGPUGather2DParams p;
                    std::memset( &p, 0, sizeof(p) );
                    p.win = win(kFilterWindow);
                    p.srcDesc = descOf( src.get() );
                    p.dstDesc = dst.desc();
                    p.edgeRect = win(edgeRect);
                    p.edge = edge;
                    p.nTaps = (int)table.size();
                    p.scaleUp = scaleUp;
                    R::forEachPixel(kFilterWindow, [&](int ix, int iy) {
                        R::ofxsGPUGather2D(&p, bytesOf( src.get() ), table.data(), dst.bytes(), ix, iy);
                    });
                    for (int y = 0; y < 5; ++y) {
                        for (int x = 0; x < 7; ++x) {
                            for (int c = 0; c < 3; ++c) {
                                std::vector<float> v;
                                for (const OFX::GPUTapWeight& t : *taps) {
                                    v.push_back( refFetch(src.get(), x + t.dx, y + t.dy, c, edge, edgeRect) );
                                }
                                double sumAbs = 0.;
                                const float expected = cpuRule(w, v, &sumAbs);
                                fam.check( closeSum(dst.at(x, y, c), expected, sumAbs, v.size(), &cancelled),
                                           [&] { return std::string(fmt("%g taps, source %g, edge rect %g", (double)taps->size(), s, e) + fmt(", edge %g: (%g, %g)", edge, x, y) +
                                           fmt(" c %g: %.9g, expected %.9g", c, dst.at(x, y, c), expected)); });
                            }
                        }
                    }
                }
            }
        }
    }
    reportCancelled(fam.name, cancelled, kMaxGather2DCancelled);
}

// an 8-bit RGB source into an 8-bit output, through ofxsGPUFilter1D: the normalized sum times 255, within one code
void
checkFilterInteger()
{
    Family fam("ofxsGPUFilter1D 8-bit");
    const Kernel1D& k = kernels1D()[1];
    const OFX::GPUWeightTable wt = weightTable(k.w, k.name);
    const std::vector<OfxsGPUWeight>& table = wt.weights;
    const float scaleUp = wt.scaleUp;
    TestImage<unsigned char> src( { -1, -1, 8, 6 }, 3 ), dst(kFilterWindow, 3);
    src.fill(50);
    OfxsGPUFilter1DParams p;
    std::memset( &p, 0, sizeof(p) );
    p.win = win(kFilterWindow);
    p.srcDesc = src.desc();
    p.dstDesc = dst.desc();
    p.edgeRect = win(src.bounds);
    p.edge = OFXS_GPU_EDGE_NEAREST;
    p.radius = 2;
    p.scaleUp = scaleUp;
    R::forEachPixel(kFilterWindow, [&](int ix, int iy) {
        R::ofxsGPUFilter1D(&p, src.bytes(), table.data(), dst.bytes(), ix, iy);
    });
    for (int y = 0; y < 5; ++y) {
        for (int x = 0; x < 7; ++x) {
            for (int c = 0; c < 3; ++c) {
                std::vector<float> v;
                for (int i = -2; i <= 2; ++i) {
                    v.push_back( refFetch(&src, x + i, y, c, OFXS_GPU_EDGE_NEAREST, src.bounds) );
                }
                const unsigned char expected = OFX::ofxsClampIfInt<unsigned char, 255>(cpuRule(k.w, v) * 255.f, 0, 255);
                fam.check( closeSample(dst.at(x, y, c), expected),
                           [&] { return std::string(fmt("(%g, %g) c %g", x, y, c) + fmt(": %g, expected %g", dst.at(x, y, c), expected)); });
            }
        }
    }
}

// positive normalized kernels (and one whose weights sum to slightly more than 1) over a constant source of FLT_MAX
// or -FLT_MAX: FLT_MAX, or +-inf where the sum is beyond the float range, as the CPU's double sum gives, never NaN
// (the float-float sums need the bit of headroom of ofxsGPUWeightExponent)
void
checkFilterFltMax()
{
    Family fam("ofxsGPUFilter1D on FLT_MAX");
    int cancelled = 0;
    for (const Kernel1D& k : kernels1D()) {
        if ( std::any_of(k.w.begin(), k.w.end(), [](double w) { return w < 0.; }) ) {
            continue;
        }
        const OFX::GPUWeightTable wt = weightTable(k.w, k.name);
        const std::vector<OfxsGPUWeight>& table = wt.weights;
        const float scaleUp = wt.scaleUp;
        const int r = (int)k.w.size() / 2;
        for (float value : { FLT_MAX, -FLT_MAX }) {
            TestImage<float> src( { -3, -3, 10, 8 }, 1 ), dst(kFilterWindow, 1);
            for (float& v : src.data) {
                v = value;
            }
            runFilter1D(&src, src.desc(), dst, kFilterWindow, src.bounds, OFXS_GPU_EDGE_NEAREST, 0, r, OFXS_GPU_REDUCE_SUM, 0, table, scaleUp);
            const float expected = cpuRule( k.w, std::vector<float>(k.w.size(), value) );
            for (int y = 0; y < 5; ++y) {
                for (int x = 0; x < 7; ++x) {
                    fam.check( closeSum(dst.at(x, y, 0), expected, 0., k.w.size(), &cancelled),
                               [&] { return std::string(k.name) + fmt(", %g: (%g, ", value, x) + fmt("%g): %.9g", y, dst.at(x, y, 0)) + fmt(", expected %.9g", expected); } );
                }
            }
        }
    }
    // the accumulator alone, on 2 to 13 taps of FLT_MAX or within 10 % below it, with positive weights normalized to
    // 1: the same class as the CPU's sum, also where a compiler contracts across statements (an ofxsGPUTwoProd whose
    // product were fused into the following sum would overflow in a few percent of these cases)
    for (int seed = 0; seed < 4000; ++seed) {
        const int n = 2 + seed % 12;
        std::vector<double> w(n);
        std::vector<float> v(n);
        double sum = 0.;
        for (int k = 0; k < n; ++k) {
            w[k] = 1. + (double)pick(seed, k, 0, 9, 1000u);
            sum += w[k];
            v[k] = (pick(seed, k, 1, 9, 2u) == 0) ? FLT_MAX : (float)( (double)FLT_MAX * ( 0.9 + 1e-4 * (double)pick(seed, k, 2, 9, 1000u) ) );
        }
        for (double& x : w) {
            x /= sum;
        }
        const OFX::GPUWeightTable wt = weightTable(w, "weights");
        const std::vector<OfxsGPUWeight>& table = wt.weights;
        const float scaleUp = wt.scaleUp;
        R::OfxsGPUSum s = R::ofxsGPUSumInit();
        for (int k = 0; k < n; ++k) {
            R::ofxsGPUSumAdd( &s, R::ofxsGPUMakeFF(table[k].hi, table[k].lo), v[k] );
        }
        const float g = R::ofxsGPUSumResult(&s, scaleUp);
        double sumAbs = 0.;
        const float expected = cpuRule(w, v, &sumAbs);
        fam.check( closeSum(g, expected, sumAbs, w.size(), &cancelled),
                   [&] { return fmt("random case %g, %g taps: %.9g", seed, n, g) + fmt(", expected %.9g", expected); } );
    }
}

// ofxsGPUStore on 8-bit and 16-bit samples gives exactly ofxsClampIfInt's code, on every half-code boundary and the
// floats next to it, below 0 and above the maximum, and +-inf; a NaN is 0
template <class PIX>
void
checkStore()
{
    constexpr int maxValue = kMaxValue<PIX>;
    Family fam( std::string("ofxsGPUStore ") + depthName<PIX>() );
    TestImage<PIX> img( { 0, 0, 1, 1 }, 1 );
    const OfxsGPUImageDesc d = img.desc();
    std::vector<float> values = { -1.f, -0.f, 1e-40f, std::nextafter(0.5f, 0.f), 0.5f, (float)maxValue + 1.f, 1e30f, kInf, -kInf };
    for (int k = 0; k < maxValue; k += (maxValue > 255) ? 97 : 1) {
        for (float v : { (float)k, (float)k + 0.5f }) {
            values.push_back(v);
            values.push_back( std::nextafter(v, -kInf) );
            values.push_back( std::nextafter(v, kInf) );
        }
    }
    values.push_back( (float)maxValue );
    values.push_back( std::nextafter( (float)maxValue - 0.5f, 0.f ) );
    for (float v : values) {
        R::ofxsGPUStore(&d, img.bytes(), 0, 0, 0, v);
        const PIX expected = OFX::ofxsClampIfInt<PIX, maxValue>(v, 0, maxValue);
        fam.check( img.at(0, 0, 0) == expected, [&] { return fmt("%.9g: %g, expected %g", v, img.at(0, 0, 0), expected); } );
    }
    R::ofxsGPUStore(&d, img.bytes(), 0, 0, 0, kNaN);
    fam.check( img.at(0, 0, 0) == 0, [&] { return fmt("NaN: %g, expected 0", img.at(0, 0, 0)); } );
}

// the accumulator's accuracy, without R12's relative term: with weights whose low parts are not 0 (1/3, 0.1, 1/7),
// on data that doesn't cancel, the finite part (hi + lo, before its rounding to float) is within n 2^-44 of the sum of
// the |w v|, about float-float's 48 bits (Section 8.2), where float accuracy would be 2^-24; and ofxsGPUFFAdd of two
// pairs whose high parts nearly cancel is within 2^-44 of the result itself, as the accurate double-word addition
// guarantees (the sloppy one doesn't, where the high parts cancel)
void
checkAccumulator()
{
    Family fam("ofxsGPUSum accuracy");
    const std::vector<double> w = { 1. / 3., 0.1, 1. / 7., 0.2, 1. / 3., 0.1 };
    const OFX::GPUWeightTable wt = weightTable(w, "weights");
    const std::vector<OfxsGPUWeight>& table = wt.weights;
    const float scaleUp = wt.scaleUp;
    for (int seed = 0; seed < 200; ++seed) {
        R::OfxsGPUSum s = R::ofxsGPUSumInit();
        double exact = 0.;
        double sumAbs = 0.;
        for (std::size_t k = 0; k < w.size(); ++k) {
            const float v = (seed % 2 ? -1.f : 1.f) * (1.f + (float)pick( (int)k, seed, 0, 7, 1000u ) * 0.37f);
            R::ofxsGPUSumAdd( &s, R::ofxsGPUMakeFF(table[k].hi, table[k].lo), v );
            exact += w[k] * (double)v;
            sumAbs += std::fabs(w[k] * (double)v);
        }
        const double g = ( (double)s.f.hi + (double)s.f.lo ) * (double)scaleUp;
        fam.check( std::fabs(g - exact) <= (double)w.size() * std::ldexp(sumAbs, -44),
                   [&] { return fmt("seed %g: %.17g, expected %.17g", seed, g, exact); } );
    }
    // ofxsGPUFFAdd of two normalized pairs whose high parts nearly cancel and whose low parts are independent floats
    // of 24 bits: their exact sum is xh + yh (exact) plus xl + yl (exact in double)
    for (int seed = 0; seed < 200; ++seed) {
        const float xh = 1.f + (float)pick(seed, 0, 0, 8, 1u << 23) * std::ldexp(1.f, -23);
        const float xl = ( (seed % 2) ? -1.f : 1.f ) * ( 1.f + (float)pick(seed, 1, 0, 8, 1u << 23) * std::ldexp(1.f, -23) ) * std::ldexp(1.f, -26);
        const float yh = -xh + (float)(1 + (int)pick(seed, 2, 0, 8, 64u)) * std::ldexp(1.f, -23);
        const float yl = ( (seed % 3) ? -1.f : 1.f ) * ( 1.f + (float)pick(seed, 3, 0, 8, 1u << 23) * std::ldexp(1.f, -23) ) * std::ldexp(1.f, -28);
        const R::OfxsGPUFF z = R::ofxsGPUFFAdd( R::ofxsGPUMakeFF(xh, xl), R::ofxsGPUMakeFF(yh, yl) );
        const double exact = ( (double)xh + (double)yh ) + ( (double)xl + (double)yl );
        const double g = (double)z.hi + (double)z.lo;
        fam.check( std::fabs(g - exact) <= std::ldexp(std::fabs(exact), -44),
                   [&] { return fmt("ofxsGPUFFAdd, cancelling pair %g: %.17g, expected %.17g", seed, g, exact); } );
    }
}

// a float-float pair of a double: its float and the float of the remainder, whose sum is exact in double
R::OfxsGPUFF
ffOf(double d)
{
    const float hi = (float)d;

    return R::ofxsGPUMakeFF( hi, (float)(d - (double)hi) );
}

// ofxsGPUFFDiv against its proven bound, 3u^2 + 79u^3 relative (doc/gpu-filters.md, Section 3.1), over random pairs
// whose exponents span 2^+-20 and adversarial ones: low parts at their extremes +-ulp(hi) / 2, high parts near 1 and
// 2, and the worst inputs that a search of 10^8 cases found (2.149u^2 here, 6.621u^2 for one correction step). The
// reference is the double quotient corrected by its residual (exact by fma), within about 2^-100
void
checkDivision(Family& fam)
{
    const double bound = 3. * std::ldexp(1., -48) + 79. * std::ldexp(1., -72);
    double worst = 0.;
    const auto one = [&](R::OfxsGPUFF x, R::OfxsGPUFF y) {
        const double xe = (double)x.hi + (double)x.lo, ye = (double)y.hi + (double)y.lo;
        const double Q = xe / ye;
        const double Qc = std::fma(-Q, ye, xe) / ye;
        const R::OfxsGPUFF z = R::ofxsGPUFFDiv(x, y);
        const double rel = std::fabs( ( ( (double)z.hi - Q ) + (double)z.lo - Qc ) / Q );
        worst = (std::max)(worst, rel);
        fam.check( rel <= bound, [&] { return fmt("ofxsGPUFFDiv(%a + %a, ", (double)x.hi, (double)x.lo) + fmt("%a + %a): ", (double)y.hi, (double)y.lo) + fmt("%.3g u^2", rel / std::ldexp(1., -48)); } );
    };
    const auto ulpHalf = [](float h) { return 0.5f * ( std::nextafter(std::fabs(h), HUGE_VALF) - std::fabs(h) ); };
    for (int seed = 0; seed < 100000; ++seed) {
        const float xh = (float)( ( (seed % 2) ? -1. : 1. ) * std::ldexp( 1. + (double)pick(seed, 0, 0, 17, 1u << 30) * std::ldexp(1., -30), (int)pick(seed, 1, 0, 17, 41u) - 20 ) );
        const float yh = (float)std::ldexp( 1. + (double)pick(seed, 2, 0, 17, 1u << 30) * std::ldexp(1., -30), (int)pick(seed, 3, 0, 17, 41u) - 20 );
        const double fx = (double)pick(seed, 4, 0, 17, 2001u) / 1000. - 1., fy = (double)pick(seed, 5, 0, 17, 2001u) / 1000. - 1.;
        one( R::ofxsGPUFastTwoSum( xh, (float)(fx * ulpHalf(xh)) ), R::ofxsGPUFastTwoSum( yh, (float)(fy * ulpHalf(yh)) ) );
        // the extremes: high parts near 1 and 2, low parts +-ulp / 2
        const float a = 1.f + (float)pick(seed, 6, 0, 17, 4096u) * 0x1p-23f, b = 2.f - (float)(1 + pick(seed, 7, 0, 17, 4096u)) * 0x1p-23f;
        const float sx = (seed & 1) ? 1.f : -1.f, sy = (seed & 2) ? 1.f : -1.f;
        one( R::ofxsGPUFastTwoSum( a, sx * ulpHalf(a) ), R::ofxsGPUFastTwoSum( b, sy * ulpHalf(b) ) );
        one( R::ofxsGPUFastTwoSum( b, sx * ulpHalf(b) ), R::ofxsGPUFastTwoSum( a, sy * ulpHalf(a) ) );
    }
    one( R::ofxsGPUMakeFF(-0x1.13b07cp-14f, -0x1.a98bccp-39f), R::ofxsGPUMakeFF(0x1.04def6p+7f, 0x1.f5071ap-18f) );
    one( R::ofxsGPUMakeFF(-0x1.0ce63cp+0f, 0x1.ee03ecp-25f), R::ofxsGPUMakeFF(0x1.0ca4ap-7f, 0x1.ff9fcap-32f) );
    std::printf( "ofxsGPUFFDiv: largest relative error %.3f u^2 (bound 3u^2 + 79u^3)\n", worst / std::ldexp(1., -48) );
}

// the float-float helpers of the positions and the exact evaluation, against double (whose rounding, 2^-53, is far
// below the bounds): products within 2^-45 relative (Joldes, Muller and Popescu 2017 bound them by a few
// u^2 = 2^-48), the division against its proven bound (checkDivision), x + k h within 2^-44 of |x| + |k h|, the floor
// of a pair just below an integer, and the C++ sinpi and cospi within an ulp of the double sine and cosine
void
checkFloatFloatOps()
{
    Family fam("float-float operations");
    for (int seed = 0; seed < 400; ++seed) {
        const double a = ( (seed % 2) ? -1. : 1. ) * std::ldexp( 1. + (double)pick(seed, 0, 0, 13, 1u << 30) * std::ldexp(1., -30), (int)pick(seed, 1, 0, 13, 40u) - 20 );
        const double b = ( (seed % 3) ? 1. : -1. ) * std::ldexp( 1. + (double)pick(seed, 2, 0, 13, 1u << 30) * std::ldexp(1., -30), (int)pick(seed, 3, 0, 13, 40u) - 20 );
        const R::OfxsGPUFF x = ffOf(a);
        const R::OfxsGPUFF y = ffOf(b);
        const double xe = (double)x.hi + (double)x.lo;
        const double ye = (double)y.hi + (double)y.lo;
        const R::OfxsGPUFF m = R::ofxsGPUFFMul(x, y);
        const double mg = (double)m.hi + (double)m.lo;
        fam.check( std::fabs(mg - xe * ye) <= std::ldexp(std::fabs(xe * ye), -45),
                   [&] { return fmt("ofxsGPUFFMul %g: %.17g, expected %.17g", seed, mg, xe * ye); } );
        const float k = (float)(1 + (int)pick(seed, 4, 0, 13, 1000u)) * 0.37f;
        const R::OfxsGPUFF s = R::ofxsGPUFFAddScaled(x, k, y);
        const double se = xe + (double)k * ye; // the product of a float and a 48-bit pair is exact in double up to 2^-53
        const double sg = (double)s.hi + (double)s.lo;
        fam.check( std::fabs(sg - se) <= std::ldexp(std::fabs(xe) + std::fabs( (double)k * ye ), -44),
                   [&] { return fmt("ofxsGPUFFAddScaled %g: %.17g, expected %.17g", seed, sg, se); } );
    }
    checkDivision(fam);
    fam.check( R::ofxsGPUFFDiv( R::ofxsGPUMakeFF(1.f, 0.f), R::ofxsGPUMakeFF(0.f, 0.f) ).hi == HUGE_VALF,
               [] { return std::string("ofxsGPUFFDiv(1, 0) is +inf"); } );
    const struct { float hi, lo, floor; } floors[] = {
        { 3.f, -1e-8f, 2.f }, { 3.f, 1e-8f, 3.f }, { 3.f, 0.f, 3.f }, { -2.f, -1e-8f, -3.f }, { 2.5f, -1e-8f, 2.f }, { -0.f, -1e-30f, -1.f },
    };
    for (const auto& t : floors) {
        const float f = R::ofxsGPUFFFloor( R::ofxsGPUMakeFF(t.hi, t.lo) );
        fam.check( f == t.floor, [&] { return fmt("ofxsGPUFFFloor(%.9g + %.9g): %g", (double)t.hi, (double)t.lo, (double)f) + fmt(", expected %g", (double)t.floor); } );
    }
    const double pi = 3.14159265358979323846;
    for (int i = -4000; i <= 4000; ++i) {
        const float x = (float)i * 0.00137f;
        const double se = std::sin( pi * (double)x );
        const double ce = std::cos( pi * (double)x );
        const float sg = R::sinpi(x);
        const float cg = R::cospi(x);
        fam.check( std::fabs( (double)sg - se ) <= std::ldexp(1., -24) * std::max(std::fabs(se), 0x1p-126),
                   [&] { return fmt("sinpi(%.9g): %.9g, expected %.17g", (double)x, (double)sg, se); } );
        fam.check( std::fabs( (double)cg - ce ) <= std::ldexp(1., -24) * std::max(std::fabs(ce), 0x1p-126),
                   [&] { return fmt("cospi(%.9g): %.9g, expected %.17g", (double)x, (double)cg, ce); } );
    }
    fam.check( R::sinpi(1.f) == 0.f && R::cospi(0.5f) == 0.f && R::sinpi(1e7f) == 0.f,
               [] { return std::string("sinpi and cospi are 0 at their zeros"); } );
}

// ---- the tables, the blocks, the backend's IEEE semantics and the subnormal probe ----

void
checkWeightTables()
{
    const struct { double sumAbs; bool ok; int s; } cases[] = {
        { 0., true, 0 }, { 0.25, true, 0 }, { 0.3, true, 0 }, { 0.5, true, 0 }, { 1., true, 1 }, { 1.5, true, 2 }, { 2., true, 2 },
        { 9., true, 5 }, { std::ldexp(1., 126), true, 127 }, { std::ldexp(1.5, 126), false, 0 }, { std::ldexp(1., 127), false, 0 },
        { HUGE_VAL, false, 0 },
        { std::numeric_limits<double>::quiet_NaN(), false, 0 },
    };
    for (const auto& t : cases) {
        const std::optional<int> s = OFX::ofxsGPUWeightExponent(t.sumAbs);
        check( s.has_value() == t.ok && (!s || *s == t.s), fmt("ofxsGPUWeightExponent(%g): %g, exponent %g", t.sumAbs, s.has_value(), s.value_or(-1)) );
    }
    for (double w : { 0.1, -1. / 3., 0.7, 2e-30, 1. }) {
        const OfxsGPUWeight p = OFX::ofxsGPUSplitWeight(w, 2);
        const double v = std::ldexp(w, -2);
        check( std::fabs( (double)p.hi + (double)p.lo - v ) <= std::ldexp(std::fabs(v), -47) && p.hi == (float)v,
               fmt("ofxsGPUSplitWeight(%g, 2): %.17g + %.17g", w, p.hi, p.lo) );
    }
}

// the blocks read back field by field: each int field is its index plus 1000, the float fields 0.5, 1.25, 2.75
void
checkLayout()
{
    OfxsGPUCopyParams cp;
    OfxsGPUFilter1DParams fp;
    OfxsGPUGather2DParams gp;
    std::vector<int> fields(64);
    for (int i = 0; i < 64; ++i) {
        fields[i] = 1000 + i; // (the float fields are set below)
    }
    std::memcpy( &cp, fields.data(), sizeof(cp) );
    std::memcpy( &fp, fields.data(), sizeof(fp) );
    std::memcpy( &gp, fields.data(), sizeof(gp) );
    cp.mm.mix = 0.5f;
    fp.scaleUp = 1.25f;
    gp.scaleUp = 2.75f;
    std::vector<int> ints(192, -1);
    std::vector<float> floats(12, -1.f);
    R::sxGPUTestLayoutCopy(&cp, ints.data(), floats.data(), 0, 0);
    R::sxGPUTestLayoutFilter1D(&fp, ints.data(), floats.data(), 0, 0);
    R::sxGPUTestLayoutGather2D(&gp, ints.data(), floats.data(), 0, 0);
    const int nInts[] = { (int)sizeof(cp) / 4 - 1, (int)sizeof(fp) / 4 - 1, (int)sizeof(gp) / 4 - 1 };
    for (int b = 0; b < 3; ++b) {
        bool ok = true;
        for (int i = 0; i < nInts[b]; ++i) {
            ok = ok && (ints[64 * b + i] == 1000 + i);
        }
        check(ok, fmt("parameter block %g: its int fields read back in order", b));
    }
    check(floats[0] == 0.5f && floats[4] == 1.25f && floats[8] == 2.75f, "parameter blocks: the float fields read back");
}

// the program-scope tables of OFXS_GPU_TABLE, in both spellings, read directly and through a pointer
void
checkTable()
{
    OfxsGPUProbeParams p;
    p.win.x1 = p.win.y1 = 0;
    p.win.x2 = p.win.y2 = 1;
    const int start = 1;
    float out[8] = { 0.f };
    R::sxGPUTestTable(&p, &start, out, 0, 0);
    bool ok = true;
    for (int k = 0; k < 4; ++k) {
        const int i = (start + k) & 3;
        ok = ok && (std::memcmp(&out[k], &R::kSxGPUTestTable[i], sizeof(float)) == 0) &&
             (std::memcmp(&out[4 + k], &R::kSxGPUTestConstTable[i], sizeof(float)) == 0);
    }
    check(ok, "OFXS_GPU_TABLE in the C++ reference: both spellings, read directly and through a pointer");
}

void
checkIEEEAndProbe()
{
    OfxsGPUProbeParams p;
    p.win.x1 = p.win.y1 = 0;
    p.win.x2 = p.win.y2 = 1;
    const float values[] = { 0.f, 1.f, -1.f, 1.f + std::ldexp(1.f, -12) };
    int res[7] = { 0 };
    R::sxGPUTestIEEE(&p, values, res, 0, 0);
    static const char* what[] = {
        "0 / 0 is NaN", "1 / 0 and -1 / 0 are +inf and -inf", "comparisons with NaN", "copysign on zeros",
        "fma is exact", "isfinite and isinf", "0 inf and inf - inf are NaN",
    };
    for (int i = 0; i < 7; ++i) {
        check(res[i] == 1, std::string("IEEE semantics of the C++ reference: ") + what[i]);
    }
    const std::vector<float> pairs = SxGPURounding::pairs();
    const int nPairs = static_cast<int>(pairs.size() / 2);
    std::vector<float> rounded(4 * pairs.size() / 2);
    OfxsGPUProbeParams rp;
    rp.win.x1 = rp.win.y1 = 0;
    rp.win.x2 = nPairs;
    rp.win.y2 = 1;
    for (int i = 0; i < nPairs; ++i) {
        R::sxGPUTestRounding(&rp, pairs.data(), rounded.data(), i, 0);
    }
    check(SxGPURounding::bad( pairs, rounded.data() ) == 0, "the C++ reference rounds to nearest (sxGPUTestRounding)");
    const float probeIn[] = { 1e-40f, 1.f, 1e-20f, 1e-20f };
    int probeOut[3] = { 0, 0, 0 };
    R::ofxsGPUProbeSubnormals(&p, probeIn, probeOut, 0, 0);
    const bool flushes = !probeOut[0] || !probeOut[1] || !probeOut[2];
    std::printf( "device: C++ reference (this CPU), subnormal probe %d %d %d: %s\n", probeOut[0], probeOut[1], probeOut[2],
                 flushes ? "flushes subnormals" : "keeps subnormals" );
    // the reference runs in the default floating-point environment, as the CPU render: it keeps them
    check(!flushes, "the C++ reference keeps subnormals (ofxsGPUProbeSubnormals)");
}
} // namespace

// the mask weight, function by function: the GPU helpers against the CPU functions they reproduce
void
checkMaskWeight()
{
    Family fam("ofxsGPUMaskClampedWeight");
    std::vector<float> masks = { -0.1f, 1.001f, 1.5f, 2.f, 3.f, 0.999f, 0.001f, kNaN, kInf, -kInf, FLT_MAX, -FLT_MAX };
    for (int i = -64; i <= 192; ++i) {
        masks.push_back(i / 64.f);
    }
    for (const float m : masks) {
        for (int maskInvert = 0; maskInvert < 2; ++maskInvert) {
            fam.check(closeFloat( R::ofxsGPUMaskFringe(m, maskInvert), OFX::ofxsMaskFringe(m, maskInvert) ),
                      [&] { return fmt("ofxsGPUMaskFringe, mask %g", m) + fmt(" invert %g", maskInvert); });
            fam.check(closeFloat( R::ofxsGPUMaskFringeUnclamped(m, maskInvert), OFX::ofxsMaskFringeUnclamped(m, maskInvert) ),
                      [&] { return fmt("ofxsGPUMaskFringeUnclamped, mask %g", m) + fmt(" invert %g", maskInvert); });
            for (int maskFringe = 0; maskFringe < 2; ++maskFringe) {
                for (int maskClamp = 0; maskClamp < 3; ++maskClamp) {
                    for (const float mix : { 0.f, 0.5f, 1.f, 2.f, -0.5f, -1.f, kNaN }) {
                        const float g = R::ofxsGPUMaskClampedWeight(m, maskInvert, maskFringe, mix, maskClamp);
                        const float c = OFX::ofxsMaskClampedWeight(m, maskInvert, maskFringe, mix, static_cast<OFX::MaskClampEnum>(maskClamp));
                        fam.check(closeFloat(g, c), [&] {
                            return fmt("mask %g", m) + fmt(" invert %g", maskInvert) + fmt(" fringe %g", maskFringe) +
                                   fmt(" maskClamp %g", maskClamp) + fmt(" mix %g", mix) + fmt(": GPU %g", g) + fmt(", CPU %g", c);
                        });
                    }
                }
            }
        }
    }
}

int
main()
{
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;
    static OfxImageEffectSuiteV1 es = *OFX::Private::gEffectSuite;
    es.abort = neverAbort;
    OFX::Private::gEffectSuite = &es;

    checkWeightTables();
    checkLayout();
    checkTable();
    checkIEEEAndProbe();
    checkMaskWeight();
    {
        SxMock::Effect mock(NULL);
        mock.addClip(kOfxImageEffectOutputClipName);
        TestEffect effect( mock.handle() );
        checkCopy<unsigned char, 1>(effect);
        checkCopy<unsigned char, 3>(effect);
        checkCopy<unsigned char, 4>(effect);
        checkCopy<unsigned short, 1>(effect);
        checkCopy<unsigned short, 3>(effect);
        checkCopy<unsigned short, 4>(effect);
        checkCopy<float, 1>(effect);
        checkCopy<float, 3>(effect);
        checkCopy<float, 4>(effect);
        checkMixOverflow(effect);
    }
    checkPixelFunctions<unsigned char, 4>();
    checkPixelFunctions<unsigned short, 4>();
    checkPixelFunctions<float, 1>();
    checkPixelFunctions<float, 2>();
    checkPixelFunctions<float, 3>();
    checkPixelFunctions<float, 4>();
    checkFilter1D();
    checkTwoPass();
    checkGather2D();
    checkFilterInteger();
    checkFilterFltMax();
    checkStore<unsigned char>();
    checkStore<unsigned short>();
    checkAccumulator();
    checkFloatFloatOps();

    return SxCheck::summary("gpu reference");
}
