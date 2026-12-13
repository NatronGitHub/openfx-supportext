// functional_merge_infinite: the Merge operators of ofxsMerging.h on infinite float inputs.
//
// What it checks:
// - an infinite input is kept, not clamped to +-FLT_MAX: Plus, Copy, Min, Max and Hypot of an infinity are
//   infinite, through mergePixel too, and a double result beyond the float range rounds to +-inf;
// - each operator whose own formula would make a NaN (inf - inf, inf * 0, inf / inf) gives the limit of the
//   formula where every infinity is the same huge value M (MergeLimit): opposite infinities of the same weight
//   cancel to the rest of the formula, inf * 0 is 0, inf / inf is the ratio of the signs, and otherwise the term
//   of highest degree in M wins; the masked alpha a + b - ab too;
// - the HSL modes, which take an infinite input as +-FLT_MAX in their own formulas, give no NaN, and keep the
//   infinite alpha in the output alpha;
// - huge finite inputs whose float intermediate (2 A, 2 A B, A + B, A B, A A + B B, A alpha) overflows are computed
//   in double, so that a finite exact result stays finite (Geometric, Hard Light, Overlay, Average, Screen, Hypot,
//   Atop, Matte, Disjoint Over), and a NaN input stays NaN;
// - 8-bit and 16-bit merges compile and give the rounded results of the formulas, clamped to the range (no int
//   overflow, no wrapping): 0, mid and maximum values, through mergePixel;
// - the helpers of the plug-ins that compute on MergeLimit: operator< (the larger weight of M is the larger, so that
//   std::max and OFX::luminance's Maximum work; a strict weak ordering), mergeLimitValue(), and mergeLimitDot(), bit
//   for bit the sum written out.
// Why: an infinite value is a valid result, which the operator that receives it must not clamp; a NaN is the
// responsibility of the operator that would make it.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <cfloat>
#include <cmath>
#include <cstdio>

#include "ofxsLut.h" // OFX::luminance
#include "ofxsMerging.h"

namespace {

int gChecks = 0;
int gFailures = 0;

// v is the value, expected the result: equal, or both NaN (never expected here)
void
check(float v,
      float expected,
      const char* what)
{
    ++gChecks;
    if ( !(v == expected) ) {
        ++gFailures;
        std::printf("FAIL: %s (%.9g, expected %.9g)\n", what, v, expected);
    }
}

const float inf = INFINITY;

void
checkKept()
{
    using namespace OFX::MergeImages2D;
    check(plusFunc(inf, 0.5f), inf, "Plus: inf + 0.5 stays inf");
    check(plusFunc(-inf, -inf), -inf, "Plus: -inf + -inf stays -inf");
    check(copyFunc(inf, 0.5f), inf, "Copy: inf stays inf");
    check(lightenFunc(inf, 0.5f), inf, "Max: inf");
    check(darkenFunc(-inf, 0.5f), -inf, "Min: -inf");
    check(hypotFunc(inf, -inf), inf, "Hypot: inf");
    check(mergeDoubleToPIX<float>(1e39), inf, "mergeDoubleToPIX: beyond the float range gives inf");
    check(mergeDoubleToPIX<float>(-1e39), -inf, "mergeDoubleToPIX: beyond the float range gives -inf");
    check(mergeDoubleToPIX<float>(FLT_MAX), FLT_MAX, "mergeDoubleToPIX: FLT_MAX stays");
    check(divideFunc(inf, 2.f), inf, "Divide: inf / 2 stays inf");
    // through mergePixel (RGBA): Plus keeps the infinities, Over too where the formula is defined
    const float A[4] = { inf, -inf, 0.25f, 0.5f };
    const float B[4] = { 0.5f, 0.5f, 0.25f, 0.5f };
    float dst[4];
    mergePixel<eMergePlus, float, 4, 1>(false, A, A[3], B, B[3], dst);
    check(dst[0], inf, "mergePixel Plus: inf + 0.5 stays inf");
    check(dst[1], -inf, "mergePixel Plus: -inf + 0.5 stays -inf");
    check(dst[2], 0.5f, "mergePixel Plus: finite");
    mergePixel<eMergeOver, float, 4, 1>(false, A, A[3], B, B[3], dst);
    check(dst[0], inf, "mergePixel Over: inf over 0.5 stays inf");
}

void
checkGuarded()
{
    using namespace OFX::MergeImages2D;
    // sums and differences: opposite infinities of the same weight cancel to the rest of the formula
    check(plusFunc(inf, -inf), 0.f, "Plus: inf + -inf gives 0");
    check(averageFunc(inf, -inf), 0.f, "Average: (inf + -inf) / 2 gives 0");
    check(fromFunc(inf, inf), 0.f, "From: inf - inf gives 0");
    check(minusFunc(-inf, -inf), 0.f, "Minus: -inf - -inf gives 0");
    check(differenceFunc(inf, inf), 0.f, "Difference: |inf - inf| gives 0");
    check( (grainExtractFunc<float, 1>(inf, inf)), 0.5f, "Grain Extract: inf - inf + 0.5 gives 0.5" );
    check( (grainMergeFunc<float, 1>(inf, -inf)), -0.5f, "Grain Merge: inf + -inf - 0.5 gives -0.5" );
    // products and quotients
    check( (multiplyFunc<float, 1>(inf, 0.f)), 0.f, "Multiply: inf * 0 gives 0" );
    check(divideFunc(inf, inf), 1.f, "Divide: inf / inf gives 1");
    check(divideFunc(-inf, inf), -1.f, "Divide: -inf / inf gives -1");
    check(geometricFunc(inf, 0.25f), 0.5f, "Geometric: 2 inf B / (inf + B) gives 2 B");
    check(geometricFunc(inf, inf), inf, "Geometric: two infinities give inf");
    check(geometricFunc(inf, -inf), 0.f, "Geometric: opposite infinities (a sum of 0) give 0");
    // A + B - k A B: the term of highest degree wins, or the rest where it cancels
    check( (exclusionFunc<float, 1>(inf, 0.f)), inf, "Exclusion: inf with 0 gives inf" );
    check( (exclusionFunc<float, 1>(inf, 0.5f)), 0.5f, "Exclusion: inf with 0.5 gives 0.5" );
    check( (exclusionFunc<float, 1>(inf, 0.75f)), -inf, "Exclusion: inf with 0.75 gives -inf" );
    check( (exclusionFunc<float, 1>(inf, inf)), -inf, "Exclusion: inf with inf gives -inf" );
    check( (screenFunc<float, 1>(inf, 1.f)), 1.f, "Screen: inf with 1 gives 1" );
    check( (screenFunc<float, 1>(inf, 0.5f)), inf, "Screen: inf with 0.5 gives inf" );
    check( (screenFunc<float, 1>(-inf, 2.f)), inf, "Screen: -inf with 2 gives inf" );
    check( (hardLightFunc<float, 1>(inf, 1.f)), 1.f, "Hard Light: inf with 1 gives 1" );
    check( (overlayFunc<float, 1>(1.f, inf)), 1.f, "Overlay: 1 with inf gives 1" );
    check( (mergeAlphaUnion<float, 1>(inf, 0.f)), inf, "alpha a + b - ab: inf with 0 gives inf" );
    check( (mergeAlphaUnion<float, 1>(inf, 1.f)), 1.f, "alpha a + b - ab: inf with 1 gives 1" );
    // Soft Light
    check( (softLightFunc<float, 1>(inf, 0.f)), 0.f, "Soft Light: A = inf, B = 0 gives B" );
    check( (softLightFunc<float, 1>(-inf, 1.f)), 1.f, "Soft Light: A = -inf, B = 1 gives B" );
    check( (softLightFunc<float, 1>(0.5f, inf)), inf, "Soft Light: A = 0.5, B = inf gives inf" );
    check( (softLightFunc<float, 1>(0.5f, -inf)), -inf, "Soft Light: A = 0.5, B = -inf gives -inf" );
    check( (softLightFunc<float, 1>(0.25f, -inf)), inf, "Soft Light: A = 0.25, B = -inf gives inf" );
    check( (softLightFunc<float, 1>(0.75f, -inf)), -inf, "Soft Light: A = 0.75, B = -inf gives -inf" );
    check( (softLightFunc<float, 1>(0.75f, inf)), inf, "Soft Light: A = 0.75, B = inf gives inf" );
    check( (softLightFunc<float, 1>(2.f, inf)), -inf, "Soft Light: A = 2, B = inf gives -inf" );
    check( (softLightFunc<float, 1>(-inf, -inf)), inf, "Soft Light: A = -inf, B = -inf gives inf" );
    check( (softLightFunc<float, 1>(inf, inf)), -inf, "Soft Light: A = inf, B = inf gives -inf" );
    // the quotients that min() or max() hid
    check( (colorDodgeFunc<float, 1>(-inf, inf)), 1.f, "Color Dodge: A = -inf, B = inf gives 1" );
    check( (colorDodgeFunc<float, 1>(-inf, -inf)), -1.f, "Color Dodge: A = -inf, B = -inf gives -1" );
    check( (colorBurnFunc<float, 1>(inf, inf)), 2.f, "Color Burn: A = inf, B = inf gives 2" );
    check( (colorBurnFunc<float, 1>(inf, -inf)), 0.f, "Color Burn: A = inf, B = -inf gives 0" );
    check( (freezeFunc<float, 1>(-inf, inf)), 1.f, "Freeze: A = -inf, B = inf gives 1" );
    // the Porter-Duff operators: colour times alpha
    check( (atopFunc<float, 1>(inf, 0.5f, 0.5f, 0.f)), 0.25f, "Atop: inf * 0 + B (1 - a)" );
    check( (inFunc<float, 1>(inf, 0.5f, 0.5f, 0.f)), 0.f, "In: inf * 0 gives 0" );
    check( (maskFunc<float, 1>(0.5f, inf, 0.f, 0.5f)), 0.f, "Mask: inf * 0 gives 0" );
    check( (matteFunc<float, 1>(inf, 0.5f, 0.f, 0.5f)), 0.5f, "Matte: inf * 0 + B" );
    check( (outFunc<float, 1>(inf, 0.5f, 0.5f, 1.f)), 0.f, "Out: inf * (1 - 1) gives 0" );
    check( (overFunc<float, 1>(inf, -inf, 0.f, 0.5f)), 0.f, "Over: inf + -inf (1 - 0) gives 0" );
    check( (overFunc<float, 1>(0.5f, inf, 1.f, 0.5f)), 0.5f, "Over: A + inf * (1 - 1) gives A" );
    check( (stencilFunc<float, 1>(0.5f, inf, 1.f, 0.5f)), 0.f, "Stencil: inf * (1 - 1) gives 0" );
    check( (underFunc<float, 1>(inf, 0.5f, 0.5f, 1.f)), 0.5f, "Under: inf * (1 - 1) + B gives B" );
    check( (xorFunc<float, 1>(inf, 0.5f, 0.f, 1.f)), 0.5f, "XOR: inf * (1 - 1) + B (1 - 0) gives B" );
    check( (xorFunc<float, 1>(inf, -inf, 0.f, 0.f)), 0.f, "XOR: inf + -inf gives 0" );
    check( (conjointOverFunc<float, 1>(inf, -inf, 0.f, 0.f)), 0.f, "Conjoint Over: inf + -inf gives 0" );
    check( (conjointOverFunc<float, 1>(0.5f, inf, inf, inf)), 0.5f, "Conjoint Over: A + inf (1 - inf / inf) gives A" );
    check( (disjointOverFunc<float, 1>(0.5f, 0.5f, -inf, inf)), 1.f, "Disjoint Over: a + b of -inf + inf is 0, A + B" );
}

// Huge finite inputs: the float intermediate overflows, the result is computed in double
void
checkHugeFinite()
{
    using namespace OFX::MergeImages2D;
    check(geometricFunc(3.4e38f, 0.f), 0.f, "Geometric: 2 A B / (A + B) of 3.4e38 and 0 gives 0");
    check(geometricFunc(FLT_MAX, FLT_MAX), FLT_MAX, "Geometric: FLT_MAX and FLT_MAX give FLT_MAX");
    check(averageFunc(FLT_MAX, FLT_MAX), FLT_MAX, "Average: FLT_MAX and FLT_MAX give FLT_MAX");
    // 2 A = 2^128 overflows in float: screen(2 A - 1, B) = S (1 - B) + B, finite (3.4028233e38)
    const double S = 2. * 0x1p127 - 1.;
    check( (hardLightFunc<float, 1>(0x1p127f, 1e-7f)), (float)(S * (1. - (double)1e-7f) + (double)1e-7f),
           "Hard Light: A = 2^127, B = 1e-7 gives the finite screen" );
    check( (hardLightFunc<float, 1>(3.4e38f, 1.f)), 1.f, "Hard Light: A = 3.4e38, B = 1 gives 1, without cancelling" );
    check( (hardLightFunc<float, 1>(-3.4e38f, 1e-38f)), (float)(2. * (double)-3.4e38f * (double)1e-38f),
           "Hard Light: A = -3.4e38, B = 1e-38 gives the finite 2 A B" );
    check( (overlayFunc<float, 1>(1e-45f, -3.4e38f)), (float)(2. * (double)-3.4e38f * (double)1e-45f),
           "Overlay: A = 1e-45, B = -3.4e38 gives the finite 2 A B" );
    // a NaN input stays NaN (not the -inf of a huge 2 A)
    check( std::isnan(hardLightFunc<float, 1>(NAN, 0.5f)) ? 1.f : 0.f, 1.f, "Hard Light: a NaN A gives NaN" );
    check( std::isnan(overlayFunc<float, 1>(0.5f, NAN)) ? 1.f : 0.f, 1.f, "Overlay: a NaN B gives NaN" );
    // a float product or square overflows, but the exact result is in range
    check(hypotFunc(0.f, -1e38f), 1e38f, "Hypot: 0 and -1e38 give 1e38");
    check(hypotFunc(3e38f, 3e38f), inf, "Hypot: 3e38 and 3e38 give inf (beyond the float range)");
    check( (screenFunc<float, 1>(2.f, -3.4e38f)), 3.4e38f, "Screen: 2 and -3.4e38 give 3.4e38" );
    check( (screenFunc<float, 1>(-3.4e38f, 2.f)), 3.4e38f, "Screen: -3.4e38 and 2 give 3.4e38" );
    check( (hardLightFunc<float, 1>(1.5f, -3.4e38f)), 3.4e38f, "Hard Light: screen(2, -3.4e38) gives 3.4e38" );
    check( (atopFunc<float, 1>(2.f, -3.4e38f, 2.f, -3.4e38f)), -3.4e38f, "Atop: 2 (-3.4e38) - 3.4e38 (1 - 2) gives -3.4e38" );
    check( (matteFunc<float, 1>(-3.4e38f, -3.4e38f, -3.4e38f, 0.f)), -3.4e38f, "Matte: A = B = a = -3.4e38 gives -3.4e38" );
    check( (disjointOverFunc<float, 1>(0.f, 1e30f, -1e10f, 2e10f)), (float)( (double)1e30f * (1. - (double)-1e10f) / (double)2e10f ),
           "Disjoint Over: B (1 - a) / b of 1e30, -1e10, 2e10 is finite" );
    // the double form does not cancel: its products are exact
    check( (atopFunc<float, 1>(1e19f, 1e38f, 1e19f, 1e38f)), 1e38f, "Atop: A b + B (1 - a) of 1e19, 1e38, 1e19, 1e38 gives 1e38" );
    check( (disjointOverFunc<float, 1>(-1.7e38f, 0x1p127f, -1.7e38f, 0x1p127f)), 1.f,
           "Disjoint Over: -1.7e38 + 2^127 (1 + 1.7e38) / 2^127 gives 1" );
    check( (xorFunc<float, 1>(1e10f, FLT_MAX, 1e10f, -FLT_MAX)), FLT_MAX, "XOR: 1e10 (1 + FLT_MAX) + FLT_MAX (1 - 1e10) gives FLT_MAX" );
}

// The colour of an RGBA mergePixel without alpha masking, for colours A and B and alphas a and b
template <OFX::MergeImages2D::MergingFunctionEnum f, typename PIX, int maxValue>
float
merge1(PIX A,
       PIX a,
       PIX B,
       PIX b)
{
    const PIX As[4] = { A, A, A, a };
    const PIX Bs[4] = { B, B, B, b };
    PIX d[4];
    OFX::MergeImages2D::mergePixel<f, PIX, 4, maxValue>(false, As, a, Bs, b, d);

    return d[0];
}

// 8-bit and 16-bit merges (mergePixel did not compile for them: Pin Light). They compute in double, then round
// and clamp: in int, a 16-bit product overflowed (undefined behaviour) and a sum out of range wrapped.
void
checkInteger()
{
    using namespace OFX::MergeImages2D;
    const unsigned char A8[4] = { 100, 200, 50, 128 };
    const unsigned char B8[4] = { 200, 100, 50, 255 };
    unsigned char d8[4];
    mergePixel<eMergeOver, unsigned char, 4, 255>(false, A8, A8[3], B8, B8[3], d8);
    check(d8[0], 200, "8-bit Over: 100 + 200 (1 - 128/255) rounds to 200");
    check(d8[1], 250, "8-bit Over: 200 + 100 (1 - 128/255) rounds to 250");
    mergePixel<eMergeMultiply, unsigned char, 4, 255>(false, A8, A8[3], B8, B8[3], d8);
    check(d8[0], 78, "8-bit Multiply: 100 * 200 / 255 rounds to 78");
    mergePixel<eMergeScreen, unsigned char, 4, 255>(false, A8, A8[3], B8, B8[3], d8);
    check(d8[0], 222, "8-bit Screen: 100 + 200 - 100 * 200 / 255 rounds to 222");
    mergePixel<eMergePinLight, unsigned char, 4, 255>(false, A8, A8[3], B8, B8[3], d8);
    check(d8[0], 200, "8-bit Pin Light: A < 127 gives min(B, 2 A)");
    check(d8[1], 146, "8-bit Pin Light: A >= 127 gives max(B, 2 (A - 127))");
    const unsigned char Amax[4] = { 255, 255, 255, 255 };
    const unsigned char Bzero[4] = { 0, 0, 0, 0 };
    mergePixel<eMergePinLight, unsigned char, 4, 255>(false, Amax, Amax[3], Bzero, Bzero[3], d8);
    check(d8[0], 255, "8-bit Pin Light: 2 (255 - 127) = 256 gives 255, not a wrapped value");
    const unsigned short A16[3] = { 10000, 60000, 32768 };
    const unsigned short B16[3] = { 50000, 20000, 0 };
    unsigned short d16[3];
    mergePixel<eMergePinLight, unsigned short, 3, 65535>(false, A16, 65535, B16, 65535, d16);
    check(d16[0], 20000, "16-bit Pin Light: min(B, 2 A)");
    check(d16[1], 54466, "16-bit Pin Light: max(B, 2 (A - 32767))");
    check(d16[2], 2, "16-bit Pin Light: max(0, 2 (32768 - 32767))");
    mergePixel<eMergeMultiply, unsigned short, 3, 65535>(false, A16, 65535, B16, 65535, d16);
    check(d16[0], 7630, "16-bit Multiply: 10000 * 50000 / 65535 rounds to 7630");
    check(d16[1], 18311, "16-bit Multiply: 60000 * 20000 / 65535 rounds to 18311");
    mergePixel<eMergeScreen, unsigned short, 3, 65535>(false, A16, 65535, B16, 65535, d16);
    check(d16[0], 52370, "16-bit Screen: 60000 - 10000 * 50000 / 65535 rounds to 52370");

    // 8-bit sums and differences clamp instead of wrapping
    typedef unsigned char U8;
    check(merge1<eMergePlus, U8, 255>(200, 255, 200, 255), 255, "8-bit Plus: 200 + 200 gives 255");
    check(merge1<eMergePlus, U8, 255>(200, 255, 100, 255), 255, "8-bit Plus: 200 + 100 gives 255");
    check(merge1<eMergePlus, U8, 255>(100, 255, 50, 255), 150, "8-bit Plus: 100 + 50 gives 150");
    check(merge1<eMergeMinus, U8, 255>(50, 255, 200, 255), 0, "8-bit Minus: 50 - 200 gives 0");
    check(merge1<eMergeFrom, U8, 255>(200, 255, 50, 255), 0, "8-bit From: 50 - 200 gives 0");
    check(merge1<eMergeGrainExtract, U8, 255>(200, 255, 0, 255), 0, "8-bit Grain Extract: 0 - 200 + 127 gives 0");
    check(merge1<eMergeGrainExtract, U8, 255>(0, 255, 200, 255), 255, "8-bit Grain Extract: 200 - 0 + 127 gives 255");
    check(merge1<eMergeGrainMerge, U8, 255>(200, 255, 200, 255), 255, "8-bit Grain Merge: 200 + 200 - 127 gives 255");
    check(merge1<eMergeGrainMerge, U8, 255>(0, 255, 0, 255), 0, "8-bit Grain Merge: 0 + 0 - 127 gives 0");
    check(merge1<eMergeDisjointOver, U8, 255>(200, 100, 200, 100), 255, "8-bit Disjoint Over: a + b < 1, A + B = 400 gives 255");
    check(merge1<eMergeDisjointOver, U8, 255>(250, 200, 200, 200), 255, "8-bit Disjoint Over: 250 + 200 (255 - 200) / 200 gives 255");
    check(merge1<eMergeDisjointOver, U8, 255>(10, 100, 100, 200), 88, "8-bit Disjoint Over: 10 + 100 (255 - 100) / 200 = 87.5 rounds to 88");
    check(merge1<eMergeExclusion, U8, 255>(100, 255, 200, 255), 143, "8-bit Exclusion: 100 + 200 - 2 100 200 / 255 rounds to 143");

    // 16-bit products of 0, mid and maximum values: no int overflow
    typedef unsigned short U16;
    const U16 M = 65535;
    check(merge1<eMergeMultiply, U16, 65535>(M, M, M, M), M, "16-bit Multiply: 65535 * 65535 / 65535 gives 65535");
    check(merge1<eMergeMultiply, U16, 65535>(32768, M, 32768, M), 16384, "16-bit Multiply: 32768 * 32768 / 65535 rounds to 16384");
    check(merge1<eMergeMultiply, U16, 65535>(0, M, M, M), 0, "16-bit Multiply: 0 * 65535 gives 0");
    check(merge1<eMergeScreen, U16, 65535>(M, M, M, M), M, "16-bit Screen: 65535 and 65535 give 65535");
    check(merge1<eMergeScreen, U16, 65535>(32768, M, 32768, M), 49152, "16-bit Screen: 32768 and 32768 round to 49152");
    check(merge1<eMergeScreen, U16, 65535>(0, M, 0, M), 0, "16-bit Screen: 0 and 0 give 0");
    check(merge1<eMergeExclusion, U16, 65535>(M, M, M, M), 0, "16-bit Exclusion: 65535 and 65535 give 0");
    check(merge1<eMergeExclusion, U16, 65535>(32768, M, 32768, M), 32767, "16-bit Exclusion: 32768 and 32768 round to 32767");
    check(merge1<eMergeGeometric, U16, 65535>(M, M, M, M), M, "16-bit Geometric: 65535 and 65535 give 65535");
    check(merge1<eMergeGeometric, U16, 65535>(30000, M, 40000, M), 34286, "16-bit Geometric: 30000 and 40000 round to 34286");
    check(merge1<eMergeHypot, U16, 65535>(M, M, M, M), M, "16-bit Hypot: 65535 and 65535 give 65535 (clamped)");
    check(merge1<eMergeHypot, U16, 65535>(30000, M, 40000, M), 50000, "16-bit Hypot: 30000 and 40000 give 50000");
    check(merge1<eMergeReflect, U16, 65535>(M, M, 0, M), M, "16-bit Reflect: 65535^2 / 65535 gives 65535");
    check(merge1<eMergeReflect, U16, 65535>(40000, M, 30000, M), 45026, "16-bit Reflect: 40000^2 / 35535 rounds to 45026");
    check(merge1<eMergeATop, U16, 65535>(60000, 20000, 50000, 30000), 62207, "16-bit Atop: rounds to 62207");
    check(merge1<eMergeATop, U16, 65535>(M, M, M, M), M, "16-bit Atop: 65535 everywhere gives 65535");
    check(merge1<eMergeIn, U16, 65535>(60000, 20000, 50000, 30000), 27466, "16-bit In: 60000 * 30000 / 65535 rounds to 27466");
    check(merge1<eMergeMask, U16, 65535>(60000, 20000, 50000, 30000), 15259, "16-bit Mask: 50000 * 20000 / 65535 rounds to 15259");
    check(merge1<eMergeMatte, U16, 65535>(60000, 20000, 50000, 30000), 53052, "16-bit Matte: rounds to 53052");
    check(merge1<eMergePlus, U16, 65535>(60000, M, 10000, M), M, "16-bit Plus: 60000 + 10000 gives 65535");
    check(merge1<eMergeDisjointOver, U16, 65535>(0, 0, M, M), M, "16-bit Disjoint Over: 0 + 65535 (65535 - 0) / 65535 gives 65535");
    check(merge1<eMergeDisjointOver, U16, 65535>(60000, 60000, 60000, 60000), M, "16-bit Disjoint Over: 60000 + 5535 gives 65535");
    check( (mergeAlphaUnion<U16, 65535>(M, M)), M, "16-bit a + b - a b: 65535 and 65535 give 65535" );
    check( (mergeAlphaUnion<U16, 65535>(30000, 40000)), 51689, "16-bit a + b - a b: 30000 and 40000 round to 51689" );
}

void
checkHSL()
{
    using namespace OFX::MergeImages2D;
    const float A[4] = { inf, 0.25f, -inf, 0.5f };
    const float B[4] = { 0.5f, inf, 0.25f, inf };
    float dst[4];
    mergePixel<eMergeHue, float, 4, 1>(true, A, A[3], B, B[3], dst);
    for (int c = 0; c < 3; ++c) {
        check( std::isnan(dst[c]) ? 1.f : 0.f, 0.f, "HSL Hue: an infinite input gives no NaN" );
    }
    check(dst[3], inf, "HSL Hue: the output alpha keeps the infinite alpha");
    mergePixel<eMergeLuminosity, float, 4, 1>(true, A, A[3], B, B[3], dst);
    for (int c = 0; c < 3; ++c) {
        check( std::isnan(dst[c]) ? 1.f : 0.f, 0.f, "HSL Luminosity: an infinite input gives no NaN" );
    }
}

void
checkLimitHelpers()
{
    using namespace OFX::MergeImages2D;
    const MergeLimit M(inf);
    check( (M < M + M) ? 1.f : 0.f, 1.f, "MergeLimit: M < 2 M" );
    check( (M < MergeLimit(1e300)) ? 1.f : 0.f, 0.f, "MergeLimit: M is not < 1e300" );
    check( (MergeLimit(1.) < MergeLimit(2.)) ? 1.f : 0.f, 1.f, "MergeLimit: 1 < 2" );
    check( (MergeLimit(2.) < MergeLimit(2.)) ? 1.f : 0.f, 0.f, "MergeLimit: 2 is not < 2" );
    // a strict weak ordering on finite coefficients: irreflexive, asymmetric and transitive on these values
    {
        const MergeLimit v[] = { M + M, M, M - M + 1., MergeLimit(-3.), MergeLimit(0.) - M, M * M, MergeLimit(0.) - M * M };
        bool ok = true;
        for (const MergeLimit& a : v) {
            ok = ok && !(a < a);
            for (const MergeLimit& b : v) {
                ok = ok && !( (a < b) && (b < a) );
                for (const MergeLimit& c : v) {
                    ok = ok && ( !( (a < b) && (b < c) ) || (a < c) );
                }
            }
        }
        check(ok ? 1.f : 0.f, 1.f, "MergeLimit: operator< is a strict weak ordering");
    }
    check( (float)mergeLimitValue( (std::max)(M, M + M) - M ), inf, "MergeLimit: std::max(M, 2 M) is 2 M" );
    check( (float)mergeLimitValue( (std::max)(M - M + 0.5, MergeLimit(0.25)) ), 0.5f, "MergeLimit: std::max of finite limits" );
    check( (float)mergeLimitValue( OFX::luminance(M, MergeLimit(-inf), MergeLimit(0.5), OFX::eLuminanceMathMaximum) ), inf,
           "MergeLimit: OFX::luminance Maximum" );
    check( (float)mergeLimitValue(2.5), 2.5f, "mergeLimitValue of a double" );
    check( (float)mergeLimitValue(M - M + 1.), 1.f, "mergeLimitValue of a MergeLimit: M - M + 1 is 1" );
    // mergeLimitDot, bit for bit the sum written out (also the sign of a zero)
    const double rows[][2][4] = {
        { { 0., 1., 1., 0.5 }, { inf, inf, -inf, 0.25 } }, // 0 * inf ignored, inf - inf cancels
        { { 1., 2., -1., 0. }, { inf, -inf, 0.5, inf } }, // the larger weight wins: -inf
        { { -1., 0., 1., 1. }, { 0., inf, inf, -inf } }, // -0 + 0 * inf + inf - inf
        { { 0.1, 0.7, 0.2, 3. }, { inf, inf, inf, -inf } },
    };
    for (const auto& r : rows) {
        const double written = ( MergeLimit(r[0][0]) * r[1][0] + MergeLimit(r[0][1]) * r[1][1] + MergeLimit(r[0][2]) * r[1][2] +
                                 MergeLimit(r[0][3]) * r[1][3] ).value();
        const double dot = mergeLimitDot(r[0], r[1]);
        ++gChecks;
        if ( !( (dot == written) && ( std::signbit(dot) == std::signbit(written) ) ) ) {
            ++gFailures;
            std::printf("FAIL: mergeLimitDot (%.17g, expected %.17g)\n", dot, written);
        }
    }
    const float mf[3] = { 0.f, 1.f, 1.f };
    const float pf[3] = { inf, inf, -inf };
    check( (float)mergeLimitDot(mf, pf), 0.f, "mergeLimitDot on floats: 0 inf + inf - inf is 0" );
}
} // namespace

int
main()
{
    checkKept();
    checkGuarded();
    checkHSL();
    checkHugeFinite();
    checkInteger();
    checkLimitHelpers();
    std::printf("merge infinite: %d checks, %d failed\n", gChecks, gFailures);

    return gFailures ? 1 : 0;
}
