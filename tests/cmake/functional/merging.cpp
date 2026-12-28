// functional_merging: the Merge operators of ofxsMerging.h: infinite and huge inputs, the fast path, rows and
// integer depths, the output check, and the MergeLimit helpers.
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
//   overflow, no wrapping): 0, mid and maximum values, through mergePixel; and mergePixels() gives mergePixel()'s
//   result on 8-bit and 16-bit rows, in place too, exactly;
// - the fast path (issue #441): on ordinary inputs (below kMergeOrdinaryLimit), mergePixel() and the operators give
//   the plain formula, in float, also with ordinaryInputs (no test), and a huge input keeps the double computation;
//   mergePixels() gives mergePixel()'s result (in float within SxNaN::kFewUlps, where the compiler may fuse the vectorized and
//   the scalar loops differently; every NaN as one value) on every pixel of rows without a non-finite value, with one at the
//   start, the middle or the end of a block, and in place (dst = B or A): an infinity keeps its limit, a NaN input
//   stays NaN, a huge input keeps its double computation, and the operators computed in float (Over, Under, Atop,
//   Matte, Out, Stencil, XOR, Color Dodge, Color Burn, Freeze, Geometric) are within 4 ulp of the largest product of
//   their double formula on random ordinary inputs;
// - the output check (mergeChecksOutputs()): the operators that compute their plain formula on every float input
//   recompute exactly a pixel whose result is not finite, per pixel and per row, in place too: a float overflow of
//   huge finite inputs (Average, Screen, Multiply) gives the double result, inf - inf its limit, and the masked
//   alpha, which keeps the input test, its double computation; a signaling NaN input stays NaN in rows (Screen,
//   Hard Light, Overlay);
// - the helpers of the plug-ins that compute on MergeLimit: operator< (the larger weight of M is the larger, so that
//   std::max and OFX::luminance's Maximum work; a strict weak ordering), mergeLimitValue(), mergeLimitDot(), bit
//   for bit the sum written out, MergeLimit::leadingTerm() (the term of highest degree, d / M where the constant term cancels
//   exactly, 0 for a zero) and MergeLimit::isZero() (+-0, M - M; not a NaN coefficient), and the limit of a chromaticity
//   X / (X + Y + Z) with infinite channels, divided by the leading term of its divisor; limitDiv(), the plain division
//   on numbers and a / leadingTerm(b) on MergeLimit, which openfx-misc's Merge 3, HueCorrect and ChromaBlur wrote
//   each for themselves.
// Why: an infinite value is a valid result, which the operator that receives it must not clamp; a NaN is the
// responsibility of the operator that would make it.
//
// Prints one line per failed check, and exits with 0 if all passed.
//
// The checks pass constants beyond the float range (1e39) to the conversions, and MSVC, once it has inlined
// roundFromDouble(), folds its first T(v) although its range test excludes such a value, and warns of an
// overflow in constant arithmetic (C4756). Plug-ins convert pixel values, never such constants. The limitDiv()
// checks divide a constant by a constant zero, which must give +inf as the plain division does, and MSVC warns of a
// potential division by zero (C4723) in the inlined limitDiv(); plug-ins divide pixel values.
#ifdef _MSC_VER
#pragma warning(disable : 4723 4756)
#endif

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <type_traits>
#include <utility> // std::declval
#include <vector>

#include "SxCheck.h"
#include "SxNaN.h"

#include "ofxsLut.h" // OFX::luminance
#include "ofxsMerging.h"

namespace {

// v is the value, expected the result: equal, or both NaN (never expected here)
void
check(float v,
      float expected,
      const char* what)
{
    if ( !SxCheck::count(v == expected) ) {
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
    const unsigned char greyA[4] = { 100, 100, 100, 255 };
    const unsigned char greyB[4] = { 50, 50, 50, 255 };
    mergePixel<eMergeHue, unsigned char, 4, 255>(false, greyA, greyA[3], greyB, greyB[3], d8);
    check(d8[0], 50, "8-bit Hue (an HSL mode, whose inputs mergeFiniteInput leaves unchanged): a grey's hue on a grey gives B");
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
        if ( !SxCheck::count( (dot == written) && ( std::signbit(dot) == std::signbit(written) ) ) ) {
            std::printf("FAIL: mergeLimitDot (%.17g, expected %.17g)\n", dot, written);
        }
    }
    const float mf[3] = { 0.f, 1.f, 1.f };
    const float pf[3] = { inf, inf, -inf };
    check( (float)mergeLimitDot(mf, pf), 0.f, "mergeLimitDot on floats: 0 inf + inf - inf is 0" );
}

// x is exactly the single term d M^k (k from -1 to 2): every coefficient of x - d M^k is 0, read from the highest
// degree down (so that no product leaves degree 2) as the constant term of (x - d M^k) / M^n, without MergeLimit::isZero()
bool
isTerm(const OFX::MergeImages2D::MergeLimit& x,
       double d,
       int k)
{
    using OFX::MergeImages2D::MergeLimit;
    const MergeLimit M(inf);
    MergeLimit e(d);
    for (int i = 0; i < k; ++i) {
        e = e * M;
    }
    if (k < 0) {
        e = e / M;
    }
    e = x - e;

    return ( (e / M / M).value() == 0. ) && ( (e / M).value() == 0. ) && (e.value() == 0.) && ( (e * M).value() == 0. );
}

// MergeLimit::leadingTerm() and MergeLimit::isZero(), and the quotient X / (X + Y + Z) of a chromaticity divided by the leading term of its
// divisor, which gives its limit where the channels are infinite
void
checkLeadingTerm()
{
    using OFX::MergeImages2D::MergeLimit;
    const MergeLimit M(inf);
    const MergeLimit one(1.);
    // finite values, infinite inputs and sums: the term of highest degree
    check(isTerm(MergeLimit::leadingTerm(MergeLimit(2.5)), 2.5, 0) ? 1.f : 0.f, 1.f, "leadingTerm: 2.5 is 2.5");
    check(isTerm(MergeLimit::leadingTerm(MergeLimit(-3.)), -3., 0) ? 1.f : 0.f, 1.f, "leadingTerm: -3 is -3");
    check(isTerm(MergeLimit::leadingTerm(M), 1., 1) ? 1.f : 0.f, 1.f, "leadingTerm: inf is M");
    check(isTerm(MergeLimit::leadingTerm(MergeLimit(-inf)), -1., 1) ? 1.f : 0.f, 1.f, "leadingTerm: -inf is -M");
    check(isTerm(MergeLimit::leadingTerm(M + M + 1.), 2., 1) ? 1.f : 0.f, 1.f, "leadingTerm: M + M + 1 is 2 M");
    check(isTerm(MergeLimit::leadingTerm(M * M * 0.5 - M + 4.), 0.5, 2) ? 1.f : 0.f, 1.f, "leadingTerm: M^2 / 2 - M + 4 is M^2 / 2");
    check(isTerm(MergeLimit::leadingTerm(M - M + 0.25), 0.25, 0) ? 1.f : 0.f, 1.f, "leadingTerm: M - M + 0.25 is 0.25");
    // the constant term cancels exactly: (M + 2) / M - 1 is 2 / M, not 0
    const MergeLimit twoOverM = (M + 2.) / M - one;
    check(MergeLimit::isZero(twoOverM) ? 1.f : 0.f, 0.f, "isZero: (M + 2) / M - 1 is not 0");
    check(isTerm(MergeLimit::leadingTerm(twoOverM), 2., -1) ? 1.f : 0.f, 1.f, "leadingTerm: (M + 2) / M - 1 is 2 / M");
    check( (float)twoOverM.value(), 0.f, "(M + 2) / M - 1: its limit is 0" );
    // zeros
    check(MergeLimit::isZero(MergeLimit(0.)) ? 1.f : 0.f, 1.f, "isZero: +0");
    check(MergeLimit::isZero(MergeLimit(-0.)) ? 1.f : 0.f, 1.f, "isZero: -0");
    check(MergeLimit::isZero(M - M) ? 1.f : 0.f, 1.f, "isZero: M - M");
    check(MergeLimit::isZero(MergeLimit::leadingTerm(MergeLimit(-0.))) ? 1.f : 0.f, 1.f, "leadingTerm: -0 is 0");
    check(MergeLimit::isZero(MergeLimit::leadingTerm(M - M)) ? 1.f : 0.f, 1.f, "leadingTerm: M - M is 0");
    check(MergeLimit::isZero(MergeLimit(1e-300)) ? 1.f : 0.f, 0.f, "isZero: 1e-300 is not 0");
    check(MergeLimit::isZero(M) ? 1.f : 0.f, 0.f, "isZero: inf is not 0");
    check(MergeLimit::isZero(M - M - M) ? 1.f : 0.f, 0.f, "isZero: -M is not 0");
    // a NaN coefficient (a NaN input can't be a MergeLimit; inf - inf in a coefficient near DBL_MAX) is not 0, and
    // is the leading term if no higher term is
    {
        const MergeLimit huge = MergeLimit(DBL_MAX) + DBL_MAX; // a constant term of +inf
        const MergeLimit nanTerm = huge - huge;
        check(MergeLimit::isZero(nanTerm) ? 1.f : 0.f, 0.f, "isZero: a NaN coefficient is not 0");
        check(std::isnan( MergeLimit::leadingTerm(nanTerm).value() ) ? 1.f : 0.f, 1.f, "leadingTerm: a NaN constant term is kept");
        check(MergeLimit::isZero(MergeLimit::leadingTerm(nanTerm + M) - M) ? 1.f : 0.f, 1.f, "leadingTerm: M + a NaN constant term is M");
    }
    // the chromaticity x = X / (X + Y + Z), divided by the leading term of X + Y + Z: its limit
    struct Case
    {
        float X, Y, Z;
        float x; // the limit
    };
    const Case cases[] = {
        { 0.25f, 0.5f, 0.25f, 0.25f }, // finite
        { inf, 1.f, 2.f, 1.f }, // M / (M + 3)
        { inf, inf, 1.f, 0.5f }, // M / (2 M + 1)
        { inf, inf, inf, 1.f / 3.f }, // M / (3 M)
        { 1.f, inf, inf, 0.f }, // 1 / (2 M)
        { -inf, inf, inf, -1.f }, // -M / M
        { inf, -inf, 0.5f, inf }, // M / 0.5
        { -inf, inf, 0.5f, -inf }, // -M / 0.5
        { inf, -inf, -0.5f, -inf }, // M / -0.5
    };
    for (const Case& c : cases) {
        const MergeLimit X(c.X), Y(c.Y), Z(c.Z);
        const MergeLimit sum = X + Y + Z;
        if ( MergeLimit::isZero(sum) ) {
            check(0.f, 1.f, "X / (X + Y + Z): the sum is 0");
            continue;
        }
        const float x = (float)( X / MergeLimit::leadingTerm(sum) ).value();
        if ( !SxCheck::count( (x == c.x) || (std::fabs(x - c.x) <= 1e-7f) ) ) {
            std::printf("FAIL: X / (X + Y + Z) of (%g, %g, %g) is %.9g, expected %.9g\n", c.X, c.Y, c.Z, x, c.x);
        }
    }
    // a constant term that cancels exactly in the divisor: (1 / M) / ((M + 2) / M - 1) is 1 / 2, 1 / that is +inf
    check( (float)( (one / M) / MergeLimit::leadingTerm(twoOverM) ).value(), 0.5f, "(1 / M) / (2 / M) is 1 / 2" );
    check( (float)( one / MergeLimit::leadingTerm(twoOverM) ).value(), inf, "1 / (2 / M) is +inf" );
    // X + Y + Z = 0 exactly (M - M + 0): isZero tells the caller that it has no limit to divide by
    check(MergeLimit::isZero(M - M + 0.) ? 1.f : 0.f, 1.f, "X / (X + Y + Z): inf - inf + 0 is a zero divisor");
}

// whether limitDiv(A(), B()) compiles
template <typename A, typename B, typename = void>
struct LimitDivCompiles
    : std::false_type
{
};
template <typename A, typename B>
struct LimitDivCompiles<A, B, decltype( (void)OFX::MergeImages2D::limitDiv( std::declval<A>(), std::declval<B>() ) )>
    : std::true_type
{
};

// limitDiv(): a / b on numbers, in the type of a / b; on MergeLimit (either operand), a / leadingTerm(b) exactly, the
// limit of a / b, the helper of the plug-ins' formulas that compute on float, double or MergeLimit
void
checkLimitDiv()
{
    using OFX::MergeImages2D::MergeLimit;
    using OFX::MergeImages2D::limitDiv;
    static_assert(std::is_same<decltype( limitDiv(1.f, 2.f) ), float>::value, "limitDiv of floats is a float");
    static_assert(std::is_same<decltype( limitDiv(1., 2.f) ), double>::value, "limitDiv of a double is a double");
    static_assert(std::is_same<decltype( limitDiv(1., MergeLimit(2.)) ), MergeLimit>::value,
                  "limitDiv with a MergeLimit is a MergeLimit");
    static_assert(std::is_same<decltype( limitDiv(1.f, 2) ), float>::value, "limitDiv of a float by an int is a float");
    static_assert(!LimitDivCompiles<int, int>::value && !LimitDivCompiles<bool, int>::value,
                  "limitDiv refuses two integers: it would divide as integers");
    check(limitDiv(3.f, 2.f), 1.5f, "limitDiv(3, 2) is 1.5");
    check( (float)limitDiv(1., 3.f), (float)(1. / 3.f), "limitDiv(1., 3.f) is 1. / 3.f" );
    check(limitDiv(1.f, 0.f), inf, "limitDiv(1, 0) is +inf, as 1 / 0");
    const MergeLimit M(inf);
    const MergeLimit one(1.);
    // the same as a / leadingTerm(b): no difference in any coefficient
    // (a divisor of degree -1, 2 / M, needs a dividend of degree 1 at most: MergeLimit's operator/)
    const MergeLimit dividends[] = { one, M, M + 3., (M + 2.) / M - one };
    const MergeLimit divisors[] = { MergeLimit(2.), M, M + M + 1., M * M * 0.5 - M + 4., (M + 2.) / M - one };
    for (const MergeLimit& a : dividends) {
        for (const MergeLimit& b : divisors) {
            const MergeLimit d = limitDiv(a, b) - a / MergeLimit::leadingTerm(b);
            check(MergeLimit::isZero(d) ? 1.f : 0.f, 1.f, "limitDiv(a, b) is a / leadingTerm(b)");
        }
    }
    // limits: M / (M + M + 1) is 1 / 2, M^2 / (M + 3) is M, 1 / (2 M) is 0, M / 2 is +inf; a number and a MergeLimit
    check( (float)limitDiv(M, M + M + 1.).value(), 0.5f, "limitDiv(M, M + M + 1) is 1 / 2" );
    check(isTerm(limitDiv(M * M, M + 3.), 1., 1) ? 1.f : 0.f, 1.f, "limitDiv(M^2, M + 3) is M");
    check(isTerm(limitDiv(1., M + M), 0.5, -1) ? 1.f : 0.f, 1.f, "limitDiv(1., M + M) is 1 / (2 M)");
    check( (float)limitDiv(M, 2.f).value(), inf, "limitDiv(M, 2.f) is +inf" );
}

// the bits of v and expected are equal, or both are NaN
void
checkSame(float v,
          float expected,
          const char* what)
{
    if ( !SxCheck::count( (std::memcmp(&v, &expected, sizeof v) == 0) || ( std::isnan(v) && std::isnan(expected) ) ) ) {
        std::printf("FAIL: %s (%.9g, expected %.9g)\n", what, v, expected);
    }
}

// mergePixels() on a row of n RGBA pixels against mergePixel() on each pixel, out of place and in place (dst = B,
// dst = A): on float rows within SxNaN::kFewUlps (the same formula, which the compiler may contract differently in
// the vectorized loop)

template <OFX::MergeImages2D::MergingFunctionEnum f>
void
checkRow(bool alphaMasking,
         const std::vector<float>& A,
         const std::vector<float>& B,
         const char* what)
{
    using namespace OFX::MergeImages2D;
    const std::size_t n = A.size() / 4;
    std::vector<float> a(n), b(n), expected(4 * n), row(4 * n);
    for (std::size_t i = 0; i < n; ++i) {
        a[i] = A[4 * i + 3];
        b[i] = B[4 * i + 3];
        mergePixel<f, float, 4, 1>(alphaMasking, &A[4 * i], a[i], &B[4 * i], b[i], &expected[4 * i]);
    }
    mergePixels<f, float, 4, 1>(alphaMasking, A.data(), a.data(), B.data(), b.data(), row.data(), n);
    std::vector<float> inPlace = B;
    mergePixels<f, float, 4, 1>(alphaMasking, A.data(), a.data(), inPlace.data(), b.data(), inPlace.data(), n);
    std::vector<float> inPlaceA = A;
    mergePixels<f, float, 4, 1>(alphaMasking, inPlaceA.data(), a.data(), B.data(), b.data(), inPlaceA.data(), n);
    const auto differs = [](const float& v, const float& e) { return SxNaN::firstBeyondUlps(&v, &e, 1, SxNaN::kFewUlps) != 1; };
    int differ = 0, differInPlace = 0, differInPlaceA = 0;
    for (std::size_t k = 0; k < 4 * n; ++k) {
        differ += differs(row[k], expected[k]);
        differInPlace += differs(inPlace[k], expected[k]);
        differInPlaceA += differs(inPlaceA[k], expected[k]);
    }
    check( (float)differ, 0.f, what );
    check( (float)differInPlace, 0.f, what );
    check( (float)differInPlaceA, 0.f, what );
}

template <OFX::MergeImages2D::MergingFunctionEnum f>
void
checkRows(const std::vector<float>& A,
          const std::vector<float>& B,
          const char* what)
{
    checkRow<f>(false, A, B, what);
    checkRow<f>(true, A, B, what);
}

// The float plain path against the double formula (Natron 2.5.0's computation) of each operator that computes in
// float, on random ordinary inputs: premultiplied colours, and wide colours in [-2, 2], alphas in [0, 1]. The
// result is within a few ulp of the largest product of the formula (here 4 ulp), the precision criterion, which
// a float formula that drifts further fails. The operators kept in double are not checked here.
float
ulpOf(double v)
{
    const float f = (float)std::fabs(v);

    return std::nextafter(f, INFINITY) - f;
}

void
checkDeviation(const char* what,
               float v,
               double exact,
               double largest)
{
    const double tolerance = 4. * ulpOf( (std::max)( largest, std::fabs(exact) ) );
    if ( !SxCheck::count(std::fabs( (double)v - exact ) <= tolerance) ) {
        std::printf("FAIL: %s: float %.9g, double %.17g, tolerance %.3g\n", what, v, exact, tolerance);
    }
}

void
checkFloatDeviation()
{
    using namespace OFX::MergeImages2D;
    unsigned state = 12345u;
    const auto uniform = [&state] { // in [0, 1)
        state = state * 1664525u + 1013904223u;

        return float(state >> 8) / 16777216.f;
    };
    for (int i = 0; i < 4000; ++i) {
        const bool wide = (i % 2) == 1;
        const float a = uniform(), b = uniform();
        const float A = wide ? 4.f * uniform() - 2.f : a * 1.2f * uniform();
        const float B = wide ? 4.f * uniform() - 2.f : b * 1.2f * uniform();
        const double Ad = A, Bd = B, ad = a, bd = b;
        const double Ab = std::fabs(Ad), Bb = std::fabs(Bd);
        checkDeviation( "deviation: over", overFunc<float, 1>(A, B, a, b), Ad + Bd * (1 - ad), (std::max)(Ab, Bb) );
        checkDeviation( "deviation: under", underFunc<float, 1>(A, B, a, b), Ad * (1 - bd) + Bd, (std::max)(Ab, Bb) );
        checkDeviation( "deviation: atop", atopFunc<float, 1>(A, B, a, b), Ad * bd + Bd * (1 - ad),
                        (std::max)(Ab, Bb) );
        checkDeviation( "deviation: matte", matteFunc<float, 1>(A, B, a, b), Ad * ad + Bd * (1 - ad),
                        (std::max)(Ab, Bb) );
        checkDeviation( "deviation: out", outFunc<float, 1>(A, B, a, b), Ad * (1 - bd), Ab );
        checkDeviation( "deviation: stencil", stencilFunc<float, 1>(A, B, a, b), Bd * (1 - ad), Bb );
        checkDeviation( "deviation: xor", xorFunc<float, 1>(A, B, a, b), Ad * (1 - bd) + Bd * (1 - ad),
                        (std::max)(Ab, Bb) );
        if (A < 1) {
            const double q = Bd / (1 - Ad);
            checkDeviation( "deviation: color-dodge", colorDodgeFunc<float, 1>(A, B), (std::min)(1., q),
                            (std::max)( Bb, (std::min)(1., std::fabs(q)) ) );
        }
        if (A > 0) {
            const double q = (std::min)(1., (1 - Bd) / Ad);
            checkDeviation( "deviation: color-burn", colorBurnFunc<float, 1>(A, B), 1 - q,
                            (std::max)( 1., std::fabs(q) ) );
        }
        if (B > 0) {
            const double q = std::sqrt( (std::max)(0., 1 - Ad) ) / Bd;
            checkDeviation( "deviation: freeze", freezeFunc<float, 1>(A, B), (std::max)(0., 1 - q),
                            (std::max)(1., q) );
        }
        if (Ad + Bd != 0) {
            checkDeviation( "deviation: geometric", geometricFunc<float>(A, B), 2 * Ad * Bd / (Ad + Bd),
                            (std::max)( std::fabs(2 * Ad * Bd), std::fabs(Ad + Bd) ) );
        }
    }
}

void
checkFastPath()
{
    using namespace OFX::MergeImages2D;
    // ordinary inputs: the plain formulas, with and without the test of the inputs
    const float A = 0.75f, B = 0.375f, a = 0.5f, b = 0.25f;
    checkSame( overFunc<float, 1>(A, B, a, b), A + B * (1 - a / 1.f), "fast path: over is its formula" );
    // in float on ordinary inputs, and in double (Natron 2.5.0's computation) on a huge one: values where they differ
    const float third = 1.f / 3, Bo = 0.3f, H = 3e20f;
    checkSame( overFunc<float, 1>(0.25f, Bo, third, b), 0.25f + Bo * (1 - third / 1.f), "fast path: over in float" );
    check( float( 0.25f + Bo * (1 - third / 1.f) != float( 0.25f + Bo * (1 - third / 1.) ) ), 1.f,
           "fast path: the float and double formulas differ there" );
    checkSame( overFunc<float, 1>(0.25f, H, third, b), float( 0.25f + H * (1 - third / 1.) ),
               "over of a huge input: in double" );
    check( float( 0.25f + H * (1 - third / 1.f) != float( 0.25f + H * (1 - third / 1.) ) ), 1.f,
           "over of a huge input: the float and double formulas differ there" );
    checkSame( (overFunc<float, 1, true>(A, B, a, b)), overFunc<float, 1>(A, B, a, b),
               "fast path: over with ordinaryInputs" );
    checkSame( (screenFunc<float, 1, true>(A, B)), screenFunc<float, 1>(A, B),
               "fast path: screen with ordinaryInputs" );
    checkSame( (multiplyFunc<float, 1, true>(-A, B)), (float)(-A * B), "fast path: multiply with ordinaryInputs" );
    checkSame( (mergeAlphaUnion<float, 1, true>(a, b)), mergeAlphaUnion<float, 1>(a, b),
               "fast path: alpha a + b - ab with ordinaryInputs" );
    // the limit of the fast path: 1e18 is not ordinary, just below it is
    check( mergeIsOrdinary(std::nextafter(kMergeOrdinaryLimit, 0.f), -0.5f) ? 1.f : 0.f, 1.f,
           "fast path: just below 1e18 is ordinary" );
    check( mergeIsOrdinary(kMergeOrdinaryLimit) ? 1.f : 0.f, 0.f, "fast path: 1e18 is not ordinary" );
    check( mergeIsOrdinary(NAN) || mergeIsOrdinary(-inf) ? 1.f : 0.f, 0.f, "fast path: NaN and inf are not ordinary" );
    const float values[] = { 0.f, -1e18f, std::nextafter(1e18f, 0.f), inf, NAN };
    const bool expected[] = { true, false, true, false, false };
    for (int i = 0; i < 5; ++i) {
        check( mergeAreOrdinary(&values[i], 1) == expected[i] ? 1.f : 0.f, 1.f,
               "fast path: mergeAreOrdinary on one value" );
    }

    // rows of 200 RGBA pixels (more than three blocks of mergePixels())
    const std::size_t n = 200;
    std::vector<float> rowA(4 * n), rowB(4 * n);
    for (std::size_t k = 0; k < 4 * n; ++k) {
        rowA[k] = 1.5f * float( (k * 37) % 101 ) / 100.f - 0.25f; // -0.25 to 1.25
        rowB[k] = 1.5f * float( (k * 53) % 97 ) / 96.f - 0.25f;
    }
    checkRows<eMergeOver>(rowA, rowB, "rows: over, ordinary");
    checkRows<eMergePlus>(rowA, rowB, "rows: plus, ordinary");
    checkRows<eMergeMultiply>(rowA, rowB, "rows: multiply, ordinary");
    checkRows<eMergeScreen>(rowA, rowB, "rows: screen, ordinary");
    checkRows<eMergeDivide>(rowA, rowB, "rows: divide, ordinary");
    checkRows<eMergeSoftLight>(rowA, rowB, "rows: soft-light, ordinary");
    checkRows<eMergeHue>(rowA, rowB, "rows: hue, ordinary");
    // non-finite and huge values at the start of the row, in the middle of a block, at the end of the row
    std::vector<float> dirtyA = rowA, dirtyB = rowB;
    dirtyA[0] = inf; dirtyB[0] = -inf;                   // plus: inf - inf, whose limit is 0
    dirtyA[4 * 100 + 1] = NAN;                           // stays NaN
    dirtyA[4 * 101 + 2] = 2.f; dirtyB[4 * 101 + 2] = -3.4e38f; // screen: computed in double, 3.4e38
    dirtyB[4 * (n - 1) + 3] = inf;                       // an infinite alpha, the last value of the row
    dirtyA[4 * 150] = -inf; dirtyB[4 * 150] = inf;       // freeze: its limit, 1
    checkRows<eMergeOver>(dirtyA, dirtyB, "rows: over, with non-finite values");
    checkRows<eMergePlus>(dirtyA, dirtyB, "rows: plus, with non-finite values");
    checkRows<eMergeMultiply>(dirtyA, dirtyB, "rows: multiply, with non-finite values");
    checkRows<eMergeScreen>(dirtyA, dirtyB, "rows: screen, with non-finite values");
    checkRows<eMergeDivide>(dirtyA, dirtyB, "rows: divide, with non-finite values");
    checkRows<eMergeSoftLight>(dirtyA, dirtyB, "rows: soft-light, with non-finite values");
    checkRows<eMergeHue>(dirtyA, dirtyB, "rows: hue, with non-finite values");
    checkRows<eMergeFreeze>(dirtyA, dirtyB, "rows: freeze, with non-finite values");
    checkRows<eMergeCopy>(dirtyA, dirtyB, "rows: copy, with non-finite values");
    // the values themselves
    std::vector<float> alphaA(n), alphaB(n), d(4 * n);
    for (std::size_t i = 0; i < n; ++i) {
        alphaA[i] = dirtyA[4 * i + 3];
        alphaB[i] = dirtyB[4 * i + 3];
    }
    mergePixels<eMergePlus, float, 4, 1>(false, dirtyA.data(), alphaA.data(), dirtyB.data(), alphaB.data(),
                                         d.data(), n);
    check( d[0], 0.f, "rows: plus of inf and -inf is 0 (the limit)" );
    check( std::isnan(d[4 * 100 + 1]) ? 1.f : 0.f, 1.f, "rows: plus of a NaN stays NaN" );
    check( d[4 * (n - 1) + 3], inf, "rows: plus of an infinite alpha is inf" );
    checkSame( d[4 * 100], rowA[4 * 100] + rowB[4 * 100], "rows: plus next to a NaN is the plain formula" );
    mergePixels<eMergeScreen, float, 4, 1>(false, dirtyA.data(), alphaA.data(), dirtyB.data(), alphaB.data(),
                                           d.data(), n);
    check( d[4 * 101 + 2], screenFunc<float, 1>(2.f, -3.4e38f), "rows: screen of a huge value is computed in double" );
    check( std::isfinite(d[4 * 101 + 2]) ? 1.f : 0.f, 1.f, "rows: screen(2, -3.4e38) is finite" );
    mergePixels<eMergeFreeze, float, 4, 1>(false, dirtyA.data(), alphaA.data(), dirtyB.data(), alphaB.data(),
                                           d.data(), n);
    check( d[4 * 150], 1.f, "rows: freeze of -inf over inf is 1 (the limit)" );
}
// mergePixels() on 8-bit and 16-bit rows compiles and gives mergePixel()'s result on every pixel, masked or not, out
// of place and in place (dst = B)
template <OFX::MergeImages2D::MergingFunctionEnum f, typename PIX, int maxValue>
void
checkIntegerRow(const char* what)
{
    using namespace OFX::MergeImages2D;
    const std::size_t n = 150;
    std::vector<PIX> A(4 * n), B(4 * n), a(n), b(n);
    for (std::size_t k = 0; k < 4 * n; ++k) {
        A[k] = PIX( (k * 37) % (maxValue + 1) );
        B[k] = PIX( (k * 53 + 11) % (maxValue + 1) );
    }
    A[0] = 0; B[0] = maxValue; A[1] = maxValue; B[1] = maxValue; // the ends of the range
    for (std::size_t i = 0; i < n; ++i) {
        a[i] = A[4 * i + 3];
        b[i] = B[4 * i + 3];
    }
    for (bool masking : { false, true }) {
        std::vector<PIX> rows(4 * n), pixels(4 * n), inPlace = B;
        mergePixels<f, PIX, 4, maxValue>(masking, A.data(), a.data(), B.data(), b.data(), rows.data(), n);
        mergePixels<f, PIX, 4, maxValue>(masking, A.data(), a.data(), inPlace.data(), b.data(), inPlace.data(), n);
        for (std::size_t i = 0; i < n; ++i) {
            mergePixel<f, PIX, 4, maxValue>(masking, &A[4 * i], a[i], &B[4 * i], b[i], &pixels[4 * i]);
        }
        check( (rows == pixels) ? 1.f : 0.f, 1.f, what );
        check( (inPlace == pixels) ? 1.f : 0.f, 1.f, what );
    }
}

void
checkIntegerRows()
{
    using namespace OFX::MergeImages2D;
    checkIntegerRow<eMergePlus, unsigned char, 255>("8-bit rows: plus, as mergePixel");
    checkIntegerRow<eMergeOver, unsigned char, 255>("8-bit rows: over, as mergePixel");
    checkIntegerRow<eMergeScreen, unsigned char, 255>("8-bit rows: screen, as mergePixel");
    checkIntegerRow<eMergeHardLight, unsigned char, 255>("8-bit rows: hard-light, as mergePixel");
    checkIntegerRow<eMergePlus, unsigned short, 65535>("16-bit rows: plus, as mergePixel");
    checkIntegerRow<eMergeMultiply, unsigned short, 65535>("16-bit rows: multiply, as mergePixel");
    checkIntegerRow<eMergeOverlay, unsigned short, 65535>("16-bit rows: overlay, as mergePixel");
    checkIntegerRow<eMergeHue, unsigned short, 65535>("16-bit rows: hue, as mergePixel");
}
// the output check (mergeChecksOutputs()): an operator that computes its plain formula on every input recomputes
// exactly a pixel whose result is not finite, per pixel and per row, also in place
void
checkOutputCheck()
{
    using namespace OFX::MergeImages2D;
    const float inf = std::numeric_limits<float>::infinity();
    check( (mergeChecksOutputs(eMergePlus) && mergeChecksOutputs(eMergeScreen) && !mergeChecksOutputs(eMergeOver) &&
            !mergeChecksOutputs(eMergeCopy) ) ? 1.f : 0.f, 1.f,
           "output check: plus and screen check their outputs, over its inputs, copy neither" );
    // per pixel: the plain formula overflows in float (inf), the exact one does not
    const float A[4] = { 3e38f, 2.f, inf, 0.5f }, B[4] = { 3e38f, -3.4e38f, -inf, 0.25f };
    float d[4];
    mergePixel<eMergeAverage, float, 4, 1>(false, A, A[3], B, B[3], d);
    check( d[0], 3e38f, "output check: average(3e38, 3e38) is 3e38, per pixel" );
    check( d[2], 0.f, "output check: average(inf, -inf) is 0 (the limit), per pixel" );
    checkSame( d[3], 0.375f, "output check: average of the other channel of that pixel" );
    mergePixel<eMergeScreen, float, 4, 1>(false, A, A[3], B, B[3], d);
    check( d[1], screenFunc<float, 1>(2.f, -3.4e38f), "output check: screen(2, -3.4e38), per pixel" );
    float inPlace[4] = { B[0], B[1], B[2], B[3] };
    mergePixel<eMergeScreen, float, 4, 1>(false, A, A[3], inPlace, B[3], inPlace);
    check( inPlace[1], screenFunc<float, 1>(2.f, -3.4e38f), "output check: screen(2, -3.4e38), per pixel in place" );
    const float mA[4] = { 0.5f, 0.5f, 0.5f, 1.f }, mB[4] = { 0.5f, 0.5f, 0.5f, 1e18f };
    mergePixel<eMergePlus, float, 4, 1>(true, mA, mA[3], mB, mB[3], d);
    check( d[3], mergeAlphaUnion<float, 1>(1.f, 1e18f), "output check: the masked alpha keeps its input test" );
    // per row, out of place and in place (dst = B, dst = A): blocks with huge values whose plain results overflow
    const std::size_t n = 150;
    std::vector<float> rowA(4 * n), rowB(4 * n);
    for (std::size_t k = 0; k < 4 * n; ++k) {
        rowA[k] = float( (k * 37) % 101 ) / 100.f;
        rowB[k] = float( (k * 53) % 97 ) / 96.f;
    }
    rowA[4 * 3] = 3e38f; rowB[4 * 3] = 3e38f;              // average, multiply: overflow in float
    rowA[4 * 70 + 1] = 2.f; rowB[4 * 70 + 1] = -3.4e38f;   // screen: overflow in float
    rowA[4 * 149 + 2] = inf; rowB[4 * 149 + 2] = -inf;     // inf - inf, the last pixel of the row
    checkRows<eMergeAverage>(rowA, rowB, "output check: rows of average, with overflows");
    checkRows<eMergeScreen>(rowA, rowB, "output check: rows of screen, with overflows");
    checkRows<eMergeMultiply>(rowA, rowB, "output check: rows of multiply, with overflows");
    checkRows<eMergePlus>(rowA, rowB, "output check: rows of plus, with overflows");
    std::vector<float> alphaA(n), alphaB(n), row(4 * n), rowInPlace = rowB;
    for (std::size_t i = 0; i < n; ++i) {
        alphaA[i] = rowA[4 * i + 3];
        alphaB[i] = rowB[4 * i + 3];
    }
    mergePixels<eMergeAverage, float, 4, 1>(false, rowA.data(), alphaA.data(), rowB.data(), alphaB.data(), row.data(), n);
    check( row[4 * 3], 3e38f, "output check: average(3e38, 3e38) is 3e38, per row" );
    check( row[4 * 149 + 2], 0.f, "output check: average(inf, -inf) is 0, per row" );
    mergePixels<eMergeAverage, float, 4, 1>(false, rowA.data(), alphaA.data(), rowInPlace.data(), alphaB.data(),
                                            rowInPlace.data(), n);
    check( rowInPlace[4 * 3], 3e38f, "output check: average(3e38, 3e38) is 3e38, per row in place" );
    check( rowInPlace[4 * 149 + 2], 0.f, "output check: average(inf, -inf) is 0, per row in place" );
    // a signaling NaN input gives a NaN, per row too, where the vectorized selects of screen (and so of hard-light
    // and overlay) could take it as a number
    const std::uint32_t sNaNBits[2] = { 0x7f800001u, 0xff800abcu };
    std::vector<float> sA(4 * n, 0x1.e9998cp-1f), sB(4 * n, 0.5f);
    for (std::size_t k = 0; k < 4 * n; ++k) {
        sB[k] = (k % 2) ? 1.5f : 0.5f;    // both branches of screen's select
        sA[k] = (k % 3) ? 0x1.e9998cp-1f : 1.25f;
    }
    std::memcpy(&sB[4 * 91], &sNaNBits[0], 4);
    std::memcpy(&sB[4 * 91 + 1], &sNaNBits[1], 4);
    std::memcpy(&sA[4 * 130 + 2], &sNaNBits[0], 4);
    std::memcpy(&sA[4 * 131 + 1], &sNaNBits[1], 4);
    checkRows<eMergeScreen>(sA, sB, "output check: rows of screen, with signaling NaNs");
    checkRows<eMergeHardLight>(sA, sB, "output check: rows of hard-light, with signaling NaNs");
    checkRows<eMergeOverlay>(sA, sB, "output check: rows of overlay, with signaling NaNs");
    std::vector<float> sa(n), sb(n), sRow(4 * n);
    for (std::size_t i = 0; i < n; ++i) {
        sa[i] = sA[4 * i + 3];
        sb[i] = sB[4 * i + 3];
    }
    mergePixels<eMergeHardLight, float, 4, 1>(false, sA.data(), sa.data(), sB.data(), sb.data(), sRow.data(), n);
    check( (std::isnan(sRow[4 * 91]) && std::isnan(sRow[4 * 91 + 1]) && std::isnan(sRow[4 * 130 + 2]) &&
            std::isnan(sRow[4 * 131 + 1])) ? 1.f : 0.f, 1.f,
           "output check: hard-light of a signaling NaN is NaN, per row" );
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
    checkIntegerRows();
    checkLimitHelpers();
    checkLeadingTerm();
    checkLimitDiv();
    checkFastPath();
    checkFloatDeviation();
    checkOutputCheck();
    return SxCheck::summary("merging");
}
