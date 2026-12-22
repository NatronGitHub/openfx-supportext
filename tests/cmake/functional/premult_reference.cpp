// functional_premult_reference: the (un)premult rule PremultRuleEnum::ePremultRuleReference (ofxsMaskMix.h), the
// reference host's rule, in ofxsUnPremult, ofxsPremult, ofxsPremultPix, ofxsPremultMaskMixPix, ofxsPremultMixPix and
// the copiers PixelCopierUnPremult, PixelCopierPremult and PixelCopierPremultMaskMix (ofxsCopier.h), and that the
// default, ePremultRuleLegacy, gives the former results (openfx-supportext#414).
//
// What it checks, for an RGBA pixel whose input alpha is a, and b = a, or 1 - a with Invert:
// - the values measured black-box on the reference host's Add 0.1 and Multiply 2 with "(un)premult by" at its 11
//   alphas (-0.5, 0, 1e-8, 1e-6, 0.5, 1, 1.5, 2, +-inf, NaN), with and without Invert (kMeasured), and on its Add 0.25
//   and Multiply 2 at subnormal alphas (0, 1.4e-45, 1e-40, 1e-39, 1e-38, FLT_MIN, 1e-30) and colours (0, 1e-41, 0.5,
//   1, and their negatives), with and without Invert (kMeasuredSubnormal): a subnormal b divides, a subnormal result
//   is kept, and a quotient beyond the float range gives +-inf, which the premult keeps. The colours within 4 ulp
//   (subnormals included), infinities and NaN exactly, the output alpha bit for bit;
// - every row of the edge table, against independent formulas: where b <= 0 (-0 and -inf included) the colour is
//   black (+0, bit for bit, as measured); where 0 < b < 1 (1e-8 and 1e-30 included: no FLT_EPSILON threshold) it is
//   divided by b, and the processed colour is multiplied by b (an overflowing quotient gives +inf, which the premult
//   keeps); where b >= 1 (+inf and
//   NaN included) it is neither divided nor multiplied; and the output alpha is the input alpha, bit for bit (not the
//   processed one), in every row, also at Mix 0.5 and with a mask (NaN and 1.5 included); with and without Invert;
// - the same on 8-bit and 16-bit images (a = 0, in between and the maximum, with and without Invert), within the
//   rounding of the integer output;
// - ofxsPremultPix, ofxsPremultMaskMixPix (both overloads) and ofxsPremultMixPix take the input alpha from srcPix;
// - the copiers follow the rule of setPremultMaskMix, against the same formulas: PixelCopierUnPremult divides,
//   PixelCopierPremult multiplies by the alpha of its source, and PixelCopierPremultMaskMix by the alpha of the orig
//   image (of its source without one), at Mix 1 and 0.5 and with a mask, on float, 8-bit and 16-bit images; from an
//   RGBA source to an RGB destination, both premultiply by the source's alpha at every row (float and 8-bit), and an
//   RGB source is copied as it is; an Alpha source into RGBA with an orig image takes the orig's alpha (black
//   colour), and without one is not premultiplied;
// - ePremultRuleLegacy, the default of every function and copier, gives the former results, bit for bit:
//   ofxsUnPremult and PixelCopierUnPremult the values that 898a718 (before the rule) gives (kLegacyUnpremult*), and
//   the premult functions and copiers the unchanged composition of the five-argument ofxsPremult with ofxsPix,
//   ofxsMixPix or ofxsMaskMixPix, on float, 8-bit and 16-bit pixels, at Mix 1, 0.5 and 0, with and without Invert;
// - ofxsPremultRuleFromMajor, and the hint that ofxsPremultDescribeParams gives for each rule.
// Why: the new major versions of the colour plug-ins, the CImg filters and the OCIO plug-ins switch to this rule,
// and the released versions must keep their output.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <iterator> // std::size
#include <memory>
#include <string>
#include <vector>

#include "MockHost.h"
#include "SxCheck.h"
#include "SxNaN.h"

#include "ofxsCopier.h"
#include "ofxsMacros.h" // OVERRIDE
#include "ofxsMaskMix.h"

namespace {

using OFX::PremultRuleEnum;
using SxCheck::check;
using SxCheck::sameBits;

constexpr PremultRuleEnum kLegacy = PremultRuleEnum::ePremultRuleLegacy;
constexpr PremultRuleEnum kReference = PremultRuleEnum::ePremultRuleReference;

static_assert(OFX::ofxsPremultRuleFromMajor(2, 3) == kLegacy, "ofxsPremultRuleFromMajor: Legacy before the first major");
static_assert(OFX::ofxsPremultRuleFromMajor(3, 3) == kReference, "ofxsPremultRuleFromMajor: Reference from it");
static_assert(OFX::ofxsPremultRuleFromMajor(4, 3) == kReference, "ofxsPremultRuleFromMajor: Reference after it");

float
fromBits(std::uint32_t u)
{
    float f;
    std::memcpy( &f, &u, sizeof(f) );

    return f;
}

std::uint32_t
toBits(float f)
{
    std::uint32_t u;
    std::memcpy( &u, &f, sizeof(u) );

    return u;
}

const float kInf = HUGE_VALF;
const float kNaN = fromBits(0x7fc00000u); // the NaN of the measurements

// the rows of the edge table
enum RowEnum
{
    eRowBlack, // b <= 0: black
    eRowDivide, // 0 < b < 1: op(c / b) * b
    eRowStored, // b >= 1, +inf, NaN: op(c)
};

struct EdgeCase
{
    float a; // the input alpha
    bool invert;
    RowEnum row;
    float b; // the factor of eRowDivide
};

// the rows measured black-box on the reference host, and values in between
const EdgeCase kCases[] = {
    { -0.5f, false, eRowBlack, 0.f },
    { -0.f, false, eRowBlack, 0.f },
    { 0.f, false, eRowBlack, 0.f },
    { -kInf, false, eRowBlack, 0.f },
    { 1e-30f, false, eRowDivide, 1e-30f },
    { 1e-8f, false, eRowDivide, 1e-8f },
    { 0.5f, false, eRowDivide, 0.5f },
    { 0.75f, false, eRowDivide, 0.75f },
    { 1.f, false, eRowStored, 1.f },
    { 1.5f, false, eRowStored, 1.f },
    { 2.f, false, eRowStored, 1.f },
    { kInf, false, eRowStored, 1.f },
    { kNaN, false, eRowStored, 1.f },
    // Invert: b = 1 - a
    { 1.5f, true, eRowBlack, 0.f },
    { 1.f, true, eRowBlack, 0.f },
    { kInf, true, eRowBlack, 0.f },
    { 0.75f, true, eRowDivide, 0.25f },
    { 0.5f, true, eRowDivide, 0.5f },
    { 1e-8f, true, eRowStored, 1.f }, // 1 - 1e-8 is 1 in float, as measured
    { 0.f, true, eRowStored, 1.f },
    { -1.f, true, eRowStored, 1.f },
    { -kInf, true, eRowStored, 1.f },
    { kNaN, true, eRowStored, 1.f },
};
constexpr int kNCases = sizeof(kCases) / sizeof(kCases[0]);

// the colours: an ordinary one, a negative one, an infinite one, and one whose quotient by 1e-30 overflows
const float kColours[][3] = {
    { 0.3f, 0.5f, 0.7f }, { -0.25f, 0.f, 2.f }, { kInf, -kInf, 0.125f }, { 1e10f, -1e10f, 3e38f },
};

// the alphas of kMeasured, in its order
const float kMeasuredAlphas[] = { -0.5f, 0.f, 1e-8f, 1e-6f, 0.5f, 1.f, 1.5f, 2.f, kInf, -kInf, kNaN };

// results.md tables N_Add_unpremult(_invert) and N_Multiply2_unpremult(_invert): r, g, b, out a as float32 bits,
// [op: Add 0.1, Multiply 2][invert][alpha of kMeasuredAlphas]
const std::uint32_t kMeasured[2][2][11][4] = {
    {
        {
            { 0x00000000, 0x00000000, 0x00000000, 0xbf000000 },
            { 0x00000000, 0x00000000, 0x00000000, 0x00000000 },
            { 0x3e99999a, 0x3f000000, 0x3f333333, 0x322bcc77 },
            { 0x3e99999d, 0x3f000002, 0x3f333335, 0x358637bd },
            { 0x3eb33334, 0x3f0ccccd, 0x3f400000, 0x3f000000 },
            { 0x3ecccccd, 0x3f19999a, 0x3f4ccccd, 0x3f800000 },
            { 0x3ecccccd, 0x3f19999a, 0x3f4ccccd, 0x3fc00000 },
            { 0x3ecccccd, 0x3f19999a, 0x3f4ccccd, 0x40000000 },
            { 0x3ecccccd, 0x3f19999a, 0x3f4ccccd, 0x7f800000 },
            { 0x00000000, 0x00000000, 0x00000000, 0xff800000 },
            { 0x3ecccccd, 0x3f19999a, 0x3f4ccccd, 0x7fc00000 },
        },
        {
            { 0x3ecccccd, 0x3f19999a, 0x3f4ccccd, 0xbf000000 },
            { 0x3ecccccd, 0x3f19999a, 0x3f4ccccd, 0x00000000 },
            { 0x3ecccccd, 0x3f19999a, 0x3f4ccccd, 0x322bcc77 },
            { 0x3eccccc9, 0x3f199999, 0x3f4ccccb, 0x358637bd },
            { 0x3eb33334, 0x3f0ccccd, 0x3f400000, 0x3f000000 },
            { 0x00000000, 0x00000000, 0x00000000, 0x3f800000 },
            { 0x00000000, 0x00000000, 0x00000000, 0x3fc00000 },
            { 0x00000000, 0x00000000, 0x00000000, 0x40000000 },
            { 0x00000000, 0x00000000, 0x00000000, 0x7f800000 },
            { 0x3ecccccd, 0x3f19999a, 0x3f4ccccd, 0xff800000 },
            { 0x3ecccccd, 0x3f19999a, 0x3f4ccccd, 0x7fc00000 },
        },
    },
    {
        {
            { 0x00000000, 0x00000000, 0x00000000, 0xbf000000 },
            { 0x00000000, 0x00000000, 0x00000000, 0x00000000 },
            { 0x3f19999a, 0x3f800000, 0x3fb33333, 0x322bcc77 },
            { 0x3f19999a, 0x3f800000, 0x3fb33333, 0x358637bd },
            { 0x3f19999a, 0x3f800000, 0x3fb33333, 0x3f000000 },
            { 0x3f19999a, 0x3f800000, 0x3fb33333, 0x3f800000 },
            { 0x3f19999a, 0x3f800000, 0x3fb33333, 0x3fc00000 },
            { 0x3f19999a, 0x3f800000, 0x3fb33333, 0x40000000 },
            { 0x3f19999a, 0x3f800000, 0x3fb33333, 0x7f800000 },
            { 0x00000000, 0x00000000, 0x00000000, 0xff800000 },
            { 0x3f19999a, 0x3f800000, 0x3fb33333, 0x7fc00000 },
        },
        {
            { 0x3f19999a, 0x3f800000, 0x3fb33333, 0xbf000000 },
            { 0x3f19999a, 0x3f800000, 0x3fb33333, 0x00000000 },
            { 0x3f19999a, 0x3f800000, 0x3fb33333, 0x322bcc77 },
            { 0x3f19999a, 0x3f800000, 0x3fb33333, 0x358637bd },
            { 0x3f19999a, 0x3f800000, 0x3fb33333, 0x3f000000 },
            { 0x00000000, 0x00000000, 0x00000000, 0x3f800000 },
            { 0x00000000, 0x00000000, 0x00000000, 0x3fc00000 },
            { 0x00000000, 0x00000000, 0x00000000, 0x40000000 },
            { 0x00000000, 0x00000000, 0x00000000, 0x7f800000 },
            { 0x3f19999a, 0x3f800000, 0x3fb33333, 0xff800000 },
            { 0x3f19999a, 0x3f800000, 0x3fb33333, 0x7fc00000 },
        },
    },
};

// the alphas of kMeasuredSubnormal, as the float32 bits of the measured input: 0, the smallest subnormal (1.4e-45),
// 1e-40, 1e-39 and 1e-38 (subnormals), FLT_MIN and 1e-30
const float kSubnormalAlphas[] = {
    fromBits(0x00000000u), fromBits(0x00000001u), fromBits(0x000116c2u), fromBits(0x000ae398u), fromBits(0x006ce3eeu),
    fromBits(0x00800000u), fromBits(0x0da24260u),
};
// the colours of kMeasuredSubnormal (the pixel is (c, c, -c, alpha)): 0, 1e-41 (subnormal), 0.5 and 1
const float kSubnormalColours[] = {
    fromBits(0x00000000u), fromBits(0x00001be0u), fromBits(0x3f000000u), fromBits(0x3f800000u),
};

// measured black-box on the reference host, its Add 0.25 and Multiply 2 with "(un)premult by" rgba.alpha, without
// and with its invert, on a float EXR: r, g, b, out a as float32 bits,
// [op: Add 0.25, Multiply 2][invert][alpha of kSubnormalAlphas][colour of kSubnormalColours]
const std::uint32_t kMeasuredSubnormal[2][2][7][4][4] = {
    {
        {
            { { 0x00000000, 0x00000000, 0x00000000, 0x00000000 }, { 0x00000000, 0x00000000, 0x00000000, 0x00000000 }, { 0x00000000, 0x00000000, 0x00000000, 0x00000000 }, { 0x00000000, 0x00000000, 0x00000000, 0x00000000 } },
            { { 0x00000000, 0x00000000, 0x00000000, 0x00000001 }, { 0x00001be0, 0x00001be0, 0x80001be0, 0x00000001 }, { 0x7f800000, 0x7f800000, 0xff800000, 0x00000001 }, { 0x7f800000, 0x7f800000, 0xff800000, 0x00000001 } },
            { { 0x000045b0, 0x000045b0, 0x000045b0, 0x000116c2 }, { 0x00006190, 0x00006190, 0x000029d1, 0x000116c2 }, { 0x7f800000, 0x7f800000, 0xff800000, 0x000116c2 }, { 0x7f800000, 0x7f800000, 0xff800000, 0x000116c2 } },
            { { 0x0002b8e6, 0x0002b8e6, 0x0002b8e6, 0x000ae398 }, { 0x0002d4c6, 0x0002d4c6, 0x00029d06, 0x000ae398 }, { 0x7f800000, 0x7f800000, 0xff800000, 0x000ae398 }, { 0x7f800000, 0x7f800000, 0xff800000, 0x000ae398 } },
            { { 0x001b38fc, 0x001b38fc, 0x001b38fc, 0x006ce3ee }, { 0x001b54db, 0x001b54db, 0x001b1d1b, 0x006ce3ee }, { 0x3f000000, 0x3f000000, 0xbf000000, 0x006ce3ee }, { 0x3f800000, 0x3f800000, 0xbf800000, 0x006ce3ee } },
            { { 0x00200000, 0x00200000, 0x00200000, 0x00800000 }, { 0x00201be0, 0x00201be0, 0x001fe420, 0x00800000 }, { 0x3f000000, 0x3f000000, 0xbf000000, 0x00800000 }, { 0x3f800000, 0x3f800000, 0xbf800000, 0x00800000 } },
            { { 0x0ca24260, 0x0ca24260, 0x0ca24260, 0x0da24260 }, { 0x0ca24260, 0x0ca24260, 0x0ca24260, 0x0da24260 }, { 0x3f000000, 0x3f000000, 0xbf000000, 0x0da24260 }, { 0x3f800000, 0x3f800000, 0xbf800000, 0x0da24260 } },
        },
        {
            { { 0x3e800000, 0x3e800000, 0x3e800000, 0x00000000 }, { 0x3e800000, 0x3e800000, 0x3e800000, 0x00000000 }, { 0x3f400000, 0x3f400000, 0xbe800000, 0x00000000 }, { 0x3fa00000, 0x3fa00000, 0xbf400000, 0x00000000 } },
            { { 0x3e800000, 0x3e800000, 0x3e800000, 0x00000001 }, { 0x3e800000, 0x3e800000, 0x3e800000, 0x00000001 }, { 0x3f400000, 0x3f400000, 0xbe800000, 0x00000001 }, { 0x3fa00000, 0x3fa00000, 0xbf400000, 0x00000001 } },
            { { 0x3e800000, 0x3e800000, 0x3e800000, 0x000116c2 }, { 0x3e800000, 0x3e800000, 0x3e800000, 0x000116c2 }, { 0x3f400000, 0x3f400000, 0xbe800000, 0x000116c2 }, { 0x3fa00000, 0x3fa00000, 0xbf400000, 0x000116c2 } },
            { { 0x3e800000, 0x3e800000, 0x3e800000, 0x000ae398 }, { 0x3e800000, 0x3e800000, 0x3e800000, 0x000ae398 }, { 0x3f400000, 0x3f400000, 0xbe800000, 0x000ae398 }, { 0x3fa00000, 0x3fa00000, 0xbf400000, 0x000ae398 } },
            { { 0x3e800000, 0x3e800000, 0x3e800000, 0x006ce3ee }, { 0x3e800000, 0x3e800000, 0x3e800000, 0x006ce3ee }, { 0x3f400000, 0x3f400000, 0xbe800000, 0x006ce3ee }, { 0x3fa00000, 0x3fa00000, 0xbf400000, 0x006ce3ee } },
            { { 0x3e800000, 0x3e800000, 0x3e800000, 0x00800000 }, { 0x3e800000, 0x3e800000, 0x3e800000, 0x00800000 }, { 0x3f400000, 0x3f400000, 0xbe800000, 0x00800000 }, { 0x3fa00000, 0x3fa00000, 0xbf400000, 0x00800000 } },
            { { 0x3e800000, 0x3e800000, 0x3e800000, 0x0da24260 }, { 0x3e800000, 0x3e800000, 0x3e800000, 0x0da24260 }, { 0x3f400000, 0x3f400000, 0xbe800000, 0x0da24260 }, { 0x3fa00000, 0x3fa00000, 0xbf400000, 0x0da24260 } },
        },
    },
    {
        {
            { { 0x00000000, 0x00000000, 0x00000000, 0x00000000 }, { 0x00000000, 0x00000000, 0x00000000, 0x00000000 }, { 0x00000000, 0x00000000, 0x00000000, 0x00000000 }, { 0x00000000, 0x00000000, 0x00000000, 0x00000000 } },
            { { 0x00000000, 0x00000000, 0x80000000, 0x00000001 }, { 0x000037c0, 0x000037c0, 0x800037c0, 0x00000001 }, { 0x7f800000, 0x7f800000, 0xff800000, 0x00000001 }, { 0x7f800000, 0x7f800000, 0xff800000, 0x00000001 } },
            { { 0x00000000, 0x00000000, 0x80000000, 0x000116c2 }, { 0x000037c0, 0x000037c0, 0x800037c0, 0x000116c2 }, { 0x7f800000, 0x7f800000, 0xff800000, 0x000116c2 }, { 0x7f800000, 0x7f800000, 0xff800000, 0x000116c2 } },
            { { 0x00000000, 0x00000000, 0x80000000, 0x000ae398 }, { 0x000037c0, 0x000037c0, 0x800037c0, 0x000ae398 }, { 0x7f800000, 0x7f800000, 0xff800000, 0x000ae398 }, { 0x7f800000, 0x7f800000, 0xff800000, 0x000ae398 } },
            { { 0x00000000, 0x00000000, 0x80000000, 0x006ce3ee }, { 0x000037c0, 0x000037c0, 0x800037c0, 0x006ce3ee }, { 0x3f800000, 0x3f800000, 0xbf800000, 0x006ce3ee }, { 0x40000000, 0x40000000, 0xc0000000, 0x006ce3ee } },
            { { 0x00000000, 0x00000000, 0x80000000, 0x00800000 }, { 0x000037c0, 0x000037c0, 0x800037c0, 0x00800000 }, { 0x3f800000, 0x3f800000, 0xbf800000, 0x00800000 }, { 0x40000000, 0x40000000, 0xc0000000, 0x00800000 } },
            { { 0x00000000, 0x00000000, 0x80000000, 0x0da24260 }, { 0x000037c0, 0x000037c0, 0x800037c0, 0x0da24260 }, { 0x3f800000, 0x3f800000, 0xbf800000, 0x0da24260 }, { 0x40000000, 0x40000000, 0xc0000000, 0x0da24260 } },
        },
        {
            { { 0x00000000, 0x00000000, 0x80000000, 0x00000000 }, { 0x000037c0, 0x000037c0, 0x800037c0, 0x00000000 }, { 0x3f800000, 0x3f800000, 0xbf800000, 0x00000000 }, { 0x40000000, 0x40000000, 0xc0000000, 0x00000000 } },
            { { 0x00000000, 0x00000000, 0x80000000, 0x00000001 }, { 0x000037c0, 0x000037c0, 0x800037c0, 0x00000001 }, { 0x3f800000, 0x3f800000, 0xbf800000, 0x00000001 }, { 0x40000000, 0x40000000, 0xc0000000, 0x00000001 } },
            { { 0x00000000, 0x00000000, 0x80000000, 0x000116c2 }, { 0x000037c0, 0x000037c0, 0x800037c0, 0x000116c2 }, { 0x3f800000, 0x3f800000, 0xbf800000, 0x000116c2 }, { 0x40000000, 0x40000000, 0xc0000000, 0x000116c2 } },
            { { 0x00000000, 0x00000000, 0x80000000, 0x000ae398 }, { 0x000037c0, 0x000037c0, 0x800037c0, 0x000ae398 }, { 0x3f800000, 0x3f800000, 0xbf800000, 0x000ae398 }, { 0x40000000, 0x40000000, 0xc0000000, 0x000ae398 } },
            { { 0x00000000, 0x00000000, 0x80000000, 0x006ce3ee }, { 0x000037c0, 0x000037c0, 0x800037c0, 0x006ce3ee }, { 0x3f800000, 0x3f800000, 0xbf800000, 0x006ce3ee }, { 0x40000000, 0x40000000, 0xc0000000, 0x006ce3ee } },
            { { 0x00000000, 0x00000000, 0x80000000, 0x00800000 }, { 0x000037c0, 0x000037c0, 0x800037c0, 0x00800000 }, { 0x3f800000, 0x3f800000, 0xbf800000, 0x00800000 }, { 0x40000000, 0x40000000, 0xc0000000, 0x00800000 } },
            { { 0x00000000, 0x00000000, 0x80000000, 0x0da24260 }, { 0x000037c0, 0x000037c0, 0x800037c0, 0x0da24260 }, { 0x3f800000, 0x3f800000, 0xbf800000, 0x0da24260 }, { 0x40000000, 0x40000000, 0xc0000000, 0x0da24260 } },
        },
    },
};

// generated by a program built against the headers of 898a718, on the inputs of kCases and kColours, and of
// checkIntegerRows
// ofxsUnPremult (Legacy) of 898a718 on kCases x kColours: float32 bits
const std::uint32_t kLegacyUnpremultFloat[23][4][4] = {
    { { 0x3e99999a, 0x3f000000, 0x3f333333, 0xbf000000 }, { 0xbe800000, 0x00000000, 0x40000000, 0xbf000000 }, { 0x7f800000, 0xff800000, 0x3e000000, 0xbf000000 }, { 0x501502f9, 0xd01502f9, 0x7f61b1e6, 0xbf000000 } },
    { { 0x3e99999a, 0x3f000000, 0x3f333333, 0x80000000 }, { 0xbe800000, 0x00000000, 0x40000000, 0x80000000 }, { 0x7f800000, 0xff800000, 0x3e000000, 0x80000000 }, { 0x501502f9, 0xd01502f9, 0x7f61b1e6, 0x80000000 } },
    { { 0x3e99999a, 0x3f000000, 0x3f333333, 0x00000000 }, { 0xbe800000, 0x00000000, 0x40000000, 0x00000000 }, { 0x7f800000, 0xff800000, 0x3e000000, 0x00000000 }, { 0x501502f9, 0xd01502f9, 0x7f61b1e6, 0x00000000 } },
    { { 0x3e99999a, 0x3f000000, 0x3f333333, 0xff800000 }, { 0xbe800000, 0x00000000, 0x40000000, 0xff800000 }, { 0x7f800000, 0xff800000, 0x3e000000, 0xff800000 }, { 0x501502f9, 0xd01502f9, 0x7f61b1e6, 0xff800000 } },
    { { 0x3e99999a, 0x3f000000, 0x3f333333, 0x0da24260 }, { 0xbe800000, 0x00000000, 0x40000000, 0x0da24260 }, { 0x7f800000, 0xff800000, 0x3e000000, 0x0da24260 }, { 0x501502f9, 0xd01502f9, 0x7f61b1e6, 0x0da24260 } },
    { { 0x3e99999a, 0x3f000000, 0x3f333333, 0x322bcc77 }, { 0xbe800000, 0x00000000, 0x40000000, 0x322bcc77 }, { 0x7f800000, 0xff800000, 0x3e000000, 0x322bcc77 }, { 0x501502f9, 0xd01502f9, 0x7f61b1e6, 0x322bcc77 } },
    { { 0x3f19999a, 0x3f800000, 0x3fb33333, 0x3f000000 }, { 0xbf000000, 0x00000000, 0x40800000, 0x3f000000 }, { 0x7f800000, 0xff800000, 0x3e800000, 0x3f000000 }, { 0x509502f9, 0xd09502f9, 0x7f800000, 0x3f000000 } },
    { { 0x3ecccccd, 0x3f2aaaab, 0x3f6eeeef, 0x3f400000 }, { 0xbeaaaaab, 0x00000000, 0x402aaaab, 0x3f400000 }, { 0x7f800000, 0xff800000, 0x3e2aaaab, 0x3f400000 }, { 0x5046aea1, 0xd046aea1, 0x7f800000, 0x3f400000 } },
    { { 0x3e99999a, 0x3f000000, 0x3f333333, 0x3f800000 }, { 0xbe800000, 0x00000000, 0x40000000, 0x3f800000 }, { 0x7f800000, 0xff800000, 0x3e000000, 0x3f800000 }, { 0x501502f9, 0xd01502f9, 0x7f61b1e6, 0x3f800000 } },
    { { 0x3e4ccccd, 0x3eaaaaab, 0x3eeeeeef, 0x3fc00000 }, { 0xbe2aaaab, 0x00000000, 0x3faaaaab, 0x3fc00000 }, { 0x7f800000, 0xff800000, 0x3daaaaab, 0x3fc00000 }, { 0x4fc6aea1, 0xcfc6aea1, 0x7f167699, 0x3fc00000 } },
    { { 0x3e19999a, 0x3e800000, 0x3eb33333, 0x40000000 }, { 0xbe000000, 0x00000000, 0x3f800000, 0x40000000 }, { 0x7f800000, 0xff800000, 0x3d800000, 0x40000000 }, { 0x4f9502f9, 0xcf9502f9, 0x7ee1b1e6, 0x40000000 } },
    { { 0x0009999a, 0x00100000, 0x00166666, 0x7f800000 }, { 0x80080000, 0x00000000, 0x00400000, 0x7f800000 }, { 0x7f800000, 0xff800000, 0x00040000, 0x7f800000 }, { 0x101502fa, 0x901502fa, 0x3f61b1e7, 0x7f800000 } },
    { { 0x3e99999a, 0x3f000000, 0x3f333333, 0x7fc00000 }, { 0xbe800000, 0x00000000, 0x40000000, 0x7fc00000 }, { 0x7f800000, 0xff800000, 0x3e000000, 0x7fc00000 }, { 0x501502f9, 0xd01502f9, 0x7f61b1e6, 0x7fc00000 } },
    { { 0x3e99999a, 0x3f000000, 0x3f333333, 0x3fc00000 }, { 0xbe800000, 0x00000000, 0x40000000, 0x3fc00000 }, { 0x7f800000, 0xff800000, 0x3e000000, 0x3fc00000 }, { 0x501502f9, 0xd01502f9, 0x7f61b1e6, 0x3fc00000 } },
    { { 0x3e99999a, 0x3f000000, 0x3f333333, 0x3f800000 }, { 0xbe800000, 0x00000000, 0x40000000, 0x3f800000 }, { 0x7f800000, 0xff800000, 0x3e000000, 0x3f800000 }, { 0x501502f9, 0xd01502f9, 0x7f61b1e6, 0x3f800000 } },
    { { 0x3e99999a, 0x3f000000, 0x3f333333, 0x7f800000 }, { 0xbe800000, 0x00000000, 0x40000000, 0x7f800000 }, { 0x7f800000, 0xff800000, 0x3e000000, 0x7f800000 }, { 0x501502f9, 0xd01502f9, 0x7f61b1e6, 0x7f800000 } },
    { { 0x3f99999a, 0x40000000, 0x40333333, 0x3f400000 }, { 0xbf800000, 0x00000000, 0x41000000, 0x3f400000 }, { 0x7f800000, 0xff800000, 0x3f000000, 0x3f400000 }, { 0x511502f9, 0xd11502f9, 0x7f800000, 0x3f400000 } },
    { { 0x3f19999a, 0x3f800000, 0x3fb33333, 0x3f000000 }, { 0xbf000000, 0x00000000, 0x40800000, 0x3f000000 }, { 0x7f800000, 0xff800000, 0x3e800000, 0x3f000000 }, { 0x509502f9, 0xd09502f9, 0x7f800000, 0x3f000000 } },
    { { 0x3e99999a, 0x3f000000, 0x3f333333, 0x322bcc77 }, { 0xbe800000, 0x00000000, 0x40000000, 0x322bcc77 }, { 0x7f800000, 0xff800000, 0x3e000000, 0x322bcc77 }, { 0x501502f9, 0xd01502f9, 0x7f61b1e6, 0x322bcc77 } },
    { { 0x3e99999a, 0x3f000000, 0x3f333333, 0x00000000 }, { 0xbe800000, 0x00000000, 0x40000000, 0x00000000 }, { 0x7f800000, 0xff800000, 0x3e000000, 0x00000000 }, { 0x501502f9, 0xd01502f9, 0x7f61b1e6, 0x00000000 } },
    { { 0x3e99999a, 0x3f000000, 0x3f333333, 0xbf800000 }, { 0xbe800000, 0x00000000, 0x40000000, 0xbf800000 }, { 0x7f800000, 0xff800000, 0x3e000000, 0xbf800000 }, { 0x501502f9, 0xd01502f9, 0x7f61b1e6, 0xbf800000 } },
    { { 0x3e99999a, 0x3f000000, 0x3f333333, 0xff800000 }, { 0xbe800000, 0x00000000, 0x40000000, 0xff800000 }, { 0x7f800000, 0xff800000, 0x3e000000, 0xff800000 }, { 0x501502f9, 0xd01502f9, 0x7f61b1e6, 0xff800000 } },
    { { 0x3e99999a, 0x3f000000, 0x3f333333, 0x7fc00000 }, { 0xbe800000, 0x00000000, 0x40000000, 0x7fc00000 }, { 0x7f800000, 0xff800000, 0x3e000000, 0x7fc00000 }, { 0x501502f9, 0xd01502f9, 0x7f61b1e6, 0x7fc00000 } },
};
// ofxsUnPremult (Legacy) of 898a718 on {max/5, max/3, alpha, alpha}, [invert][alpha]: float32 bits
const std::uint32_t kLegacyUnpremult8[2][5][4] = {
    { { 0x3e4ccccd, 0x3eaaaaab, 0x00000000, 0x00000000 }, { 0x424c0000, 0x42aa0000, 0x3f800000, 0x3b808081 }, { 0x3ecd9b36, 0x3f2b56ad, 0x3f800000, 0x3efefeff }, { 0x3e4d9b36, 0x3eab56ad, 0x3f800000, 0x3f7efeff }, { 0x3e4ccccd, 0x3eaaaaab, 0x3f800000, 0x3f800000 } },
    { { 0x3e4ccccd, 0x3eaaaaab, 0x00000000, 0x00000000 }, { 0x3e4d9b37, 0x3eab56ae, 0x3b810205, 0x3b808081 }, { 0x3ecc0001, 0x3f2a0001, 0x3f7e0001, 0x3efefeff }, { 0x424c0001, 0x42aa0001, 0x437e0001, 0x3f7efeff }, { 0x3e4ccccd, 0x3eaaaaab, 0x3f800000, 0x3f800000 } },
};
// ofxsUnPremult (Legacy) of 898a718 on {max/5, max/3, alpha, alpha}, [invert][alpha]: float32 bits
const std::uint32_t kLegacyUnpremult16[2][5][4] = {
    { { 0x3e4ccccd, 0x3eaaaaab, 0x00000000, 0x00000000 }, { 0x464ccc00, 0x46aaaa00, 0x3f800000, 0x37800080 }, { 0x3ecccd9a, 0x3f2aab55, 0x3f800000, 0x3effff00 }, { 0x3e4ccd9a, 0x3eaaab55, 0x3f800000, 0x3f7fff00 }, { 0x3e4ccccd, 0x3eaaaaab, 0x3f800000, 0x3f800000 } },
    { { 0x3e4ccccd, 0x3eaaaaab, 0x00000000, 0x00000000 }, { 0x3e4ccd9a, 0x3eaaab56, 0x37800100, 0x37800080 }, { 0x3ecccc00, 0x3f2aaa00, 0x3f7ffe00, 0x3effff00 }, { 0x464ccccd, 0x46aaaaab, 0x477fff00, 0x3f7fff00 }, { 0x3e4ccccd, 0x3eaaaaab, 0x3f800000, 0x3f800000 } },
};

std::string
caseId(const char* what,
       const EdgeCase& e,
       int colour)
{
    char buf[200];
    std::snprintf(buf, sizeof(buf), "%s, a = %g%s, colour %d", what, e.a, e.invert ? " (Invert)" : "", colour);

    return buf;
}

// the edge table's factor, by its definition (b <= 0: 0; 0 < b < 1: b; otherwise, NaN included: 1)
float
tableFactor(float a,
            bool invert)
{
    const float b = invert ? 1.f - a : a;
    if (b <= 0.f) {
        return 0.f;
    }

    return (b < 1.f) ? b : 1.f;
}

// what ePremultRuleReference's ofxsUnPremult gives a float sample v of a pixel whose alpha is a
float
expectedUnpremult(float a,
                  bool invert,
                  float v)
{
    const float b = tableFactor(a, invert);

    return ( (b > 0.f) && (b < 1.f) ) ? v / b : v;
}

// what ePremultRuleReference's premult gives a processed value p (float, maxValue 1) of a pixel whose input alpha is a
float
expectedPremult(float a,
                bool invert,
                float p)
{
    const float b = tableFactor(a, invert);
    if (b == 0.f) {
        return 0.f; // +0, the reference host's black
    }

    return (b < 1.f) ? p * b : p;
}

// an Alpha float mask of n pixels: 0.5 at even x, 0 at odd x
struct TestMask
{
    std::vector<float> data;
    SxMock::Props props;
    std::unique_ptr<OFX::Image> image;

    explicit TestMask(int n)
        : data(n)
    {
        for (int x = 0; x < n; ++x) {
            data[x] = (x % 2) ? 0.f : 0.5f;
        }
        const OfxRectI b = { 0, 0, n, 1 };
        SxMock::setImageProps(props, data.data(), b, b, kOfxImageComponentAlpha, kOfxBitDepthFloat, kOfxImageOpaque, "mask");
        image.reset( new OFX::Image( props.handle() ) );
    }
};

// the operations of the measurements, in the order of kMeasured and kMeasuredSubnormal
enum class MeasuredOpEnum
{
    eAdd,
    eMultiply,
};

struct MeasuredOp
{
    MeasuredOpEnum op;
    float value;
    const char* name;
};

const MeasuredOp kMeasuredOps[] = { { MeasuredOpEnum::eAdd, 0.1f, "Add 0.1" }, { MeasuredOpEnum::eMultiply, 2.f, "Multiply 2" } };
const MeasuredOp kSubnormalOps[] = { { MeasuredOpEnum::eAdd, 0.25f, "Add 0.25" }, { MeasuredOpEnum::eMultiply, 2.f, "Multiply 2" } };
static_assert(std::size(kMeasured) == std::size(kMeasuredOps) && std::size(kMeasured[0][0]) == std::size(kMeasuredAlphas),
              "kMeasured: one table per operation and one row per alpha");
static_assert(std::size(kMeasuredSubnormal) == std::size(kSubnormalOps) &&
              std::size(kMeasuredSubnormal[0][0]) == std::size(kSubnormalAlphas) &&
              std::size(kMeasuredSubnormal[0][0][0]) == std::size(kSubnormalColours),
              "kMeasuredSubnormal: one table per operation, one row per alpha and one column per colour");

// the tolerance of the measured colours, in units in the last place (SxNaN::ulpDistance, so below 1 and for
// subnormals too): a few ulp, as for every comparison of float paths (G50); infinities must match exactly, sign
// included, a NaN only a NaN, and -0 matches +0
constexpr long long kMeasuredUlps = 4;

// ofxsUnPremult with ePremultRuleReference on src, the operation op on its colour, then ofxsPremultPix,
// ofxsPremultMaskMixPix and ofxsPremultMixPix (Mix 1, no mask), and whether each of the three pixels matches the
// measured one: the colour within kMeasuredUlps, the alpha bit for bit
bool
matchesMeasured(const float src[4],
                bool invert,
                const MeasuredOp& op,
                const std::uint32_t measured[4])
{
    float unp[4];
    OFX::ofxsUnPremult<float, 4, 1>(src, unp, true, 3, invert, kReference);
    for (int c = 0; c < 3; ++c) {
        unp[c] = (op.op == MeasuredOpEnum::eAdd) ? unp[c] + op.value : unp[c] * op.value;
    }
    float out[3][4];
    OFX::ofxsPremultPix<float, 4, 1>(unp, true, 3, invert, kReference, src, out[0]);
    OFX::ofxsPremultMaskMixPix<float, 4, 1, true>(unp, true, 3, invert, 0, 0, src, false, nullptr, 1.f, false, out[1], false,
                                                  OFX::MaskClampEnum::eMaskClampNone, OFX::MixClampEnum::eMixClamp, kReference);
    OFX::ofxsPremultMixPix<float, 4, 1>(unp, true, 3, src, 1.f, out[2], invert, OFX::MixClampEnum::eMixClamp, kReference);
    float expected[4];
    for (int c = 0; c < 4; ++c) {
        expected[c] = fromBits(measured[c]);
    }
    bool ok = true;
    for (const float* pix : out) {
        for (int c = 0; c < 3; ++c) {
            const long long d = SxNaN::ulpDistance(pix[c], expected[c]);
            ok = ok && (d >= 0) && (d <= kMeasuredUlps);
        }
        ok = ok && sameBits(pix[3], expected[3]);
    }

    return ok;
}

// the values measured on the reference host's Add 0.1 and Multiply 2 at its 11 alphas, colour (0.3, 0.5, 0.7)
void
checkMeasured()
{
    for (std::size_t op = 0; op < std::size(kMeasuredOps); ++op) {
        for (const bool invert : { false, true }) {
            for (std::size_t i = 0; i < std::size(kMeasuredAlphas); ++i) {
                const float src[4] = { 0.3f, 0.5f, 0.7f, kMeasuredAlphas[i] };
                char id[160];
                std::snprintf(id, sizeof(id), "the reference host's %s with (un)premult%s at alpha %g: the measured values",
                              kMeasuredOps[op].name, invert ? " (Invert)" : "", kMeasuredAlphas[i]);
                check(matchesMeasured(src, invert, kMeasuredOps[op], kMeasured[op][invert][i]), id);
            }
        }
    }
}

// the values measured on its Add 0.25 and Multiply 2 at subnormal alphas (openfx-supportext#414): every 0 < b < 1
// divides, subnormals included, so a quotient beyond the float range is +-inf, which the premult keeps (inf * b); a
// quotient that doesn't overflow (c = 1e-41) and c = 0 give finite results; with Invert, b = 1 - a is 1
void
checkMeasuredSubnormal()
{
    for (std::size_t op = 0; op < std::size(kSubnormalOps); ++op) {
        for (const bool invert : { false, true }) {
            for (std::size_t i = 0; i < std::size(kSubnormalAlphas); ++i) {
                for (std::size_t k = 0; k < std::size(kSubnormalColours); ++k) {
                    const float c = kSubnormalColours[k];
                    const float src[4] = { c, c, -c, kSubnormalAlphas[i] };
                    char id[200];
                    std::snprintf(id, sizeof(id), "the reference host's %s with (un)premult%s at alpha %g, colour %g: the measured values",
                                  kSubnormalOps[op].name, invert ? " (Invert)" : "", kSubnormalAlphas[i], c);
                    check(matchesMeasured(src, invert, kSubnormalOps[op], kMeasuredSubnormal[op][invert][i][k]), id);
                }
            }
        }
    }
}

// ofxsUnPremult, ofxsPremult and the pixel functions on float pixels, at every row
void
checkFloatRows()
{
    TestMask mask(2);
    for (const EdgeCase& e : kCases) {
        check(tableFactor(e.a, e.invert) == ( (e.row == eRowBlack) ? 0.f : (e.row == eRowDivide) ? e.b : 1.f ),
              caseId("the edge table: the row of the case", e, 0));
        for (int k = 0; k < 4; ++k) {
            const float src[4] = { kColours[k][0], kColours[k][1], kColours[k][2], e.a };
            float unp[4];
            OFX::ofxsUnPremult<float, 4, 1>(src, unp, true, 3, e.invert, kReference);
            bool unpOk = sameBits(unp[3], e.a);
            for (int c = 0; c < 3; ++c) {
                const float expected = (e.row == eRowDivide) ? src[c] / e.b : src[c];
                unpOk = unpOk && sameBits(unp[c], expected);
            }
            check(unpOk, caseId("ofxsUnPremult: c / b in (0, 1), else as stored; alpha as stored", e, k));

            // a processed pixel whose alpha changed: ofxsPremult multiplies by the input alpha and writes it
            const float processed[4] = { unp[0] + 0.1f, unp[1] * 2.f, unp[2], 0.3f };
            float premultiplied[4];
            OFX::ofxsPremult<float, 4, 1>(processed, premultiplied, true, 3, e.invert, kReference, &e.a);
            bool premultOk = sameBits(premultiplied[3], e.a);
            for (int c = 0; c < 3; ++c) {
                premultOk = premultOk && sameBits( premultiplied[c], expectedPremult(e.a, e.invert, processed[c]) );
            }
            check(premultOk, caseId("ofxsPremult: black, times b, or as processed; the input alpha", e, k));

            // the round trip without processing: the stored colour where b >= 1 or is NaN, within rounding where
            // 0 < b < 1 (+-inf where the quotient overflowed), black where b <= 0
            float dst[4];
            OFX::ofxsPremultPix<float, 4, 1>(unp, true, 3, e.invert, kReference, src, dst);
            bool tripOk = sameBits(dst[3], e.a);
            for (int c = 0; c < 3; ++c) {
                const float v = src[c];
                const bool overflow = (e.row == eRowDivide) && std::isinf(v / e.b);
                bool ok;
                if (e.row == eRowBlack) {
                    ok = (dst[c] == 0.f);
                } else if ( (e.row == eRowStored) || std::isinf(v) ) {
                    ok = sameBits(dst[c], v);
                } else if (overflow) {
                    ok = std::isinf(dst[c]) && ( (dst[c] > 0) == (v > 0) );
                } else {
                    ok = std::fabs(dst[c] - v) <= 2.f * std::fabs(v) * FLT_EPSILON;
                }
                tripOk = tripOk && ok;
            }
            check(tripOk, caseId("ofxsPremultPix after ofxsUnPremult: the edge table's round trip", e, k));

            // the pixel functions at Mix 1 and 0.5, and with a mask of 0.5 (x = 0) and 0 (x = 1): the colour is the
            // expected premultiplied pixel mixed with the source by the unchanged ofxsMaskMixPix, and the alpha is the
            // input alpha, bit for bit
            float expectedTmp[4] = { 0.f, 0.f, 0.f, e.a };
            for (int c = 0; c < 3; ++c) {
                expectedTmp[c] = expectedPremult(e.a, e.invert, processed[c]);
            }
            struct { float mix; bool masked; int x; } runs[] = { { 1.f, false, 0 }, { 0.5f, false, 0 }, { 1.f, true, 0 }, { 1.f, true, 1 } };
            for (const auto& r : runs) {
                float expected[4], viaMaskMix[4], viaMaskMixShort[4], viaMix[4];
                OFX::ofxsMaskMixPix<float, 4, 1, true>(expectedTmp, r.x, 0, src, r.masked, mask.image.get(), r.mix, false, expected);
                OFX::ofxsPremultMaskMixPix<float, 4, 1, true>(processed, true, 3, e.invert, r.x, 0, src, r.masked, mask.image.get(), r.mix, false,
                                                              viaMaskMix, false, OFX::MaskClampEnum::eMaskClampNone,
                                                              OFX::MixClampEnum::eMixClamp, kReference);
                bool ok = sameBits(viaMaskMix[3], e.a);
                for (int c = 0; c < 3; ++c) {
                    ok = ok && sameBits(viaMaskMix[c], expected[c]);
                }
                check(ok, caseId(r.masked ? "ofxsPremultMaskMixPix with a mask: the expected pixel mixed; the input alpha"
                                          : "ofxsPremultMaskMixPix at Mix 1 and 0.5: the expected pixel mixed; the input alpha", e, k));
                if (!r.masked) {
                    OFX::ofxsPremultMixPix<float, 4, 1>(processed, true, 3, src, r.mix, viaMix, e.invert, OFX::MixClampEnum::eMixClamp,
                                                        kReference);
                    bool mixOk = sameBits(viaMix[3], e.a);
                    for (int c = 0; c < 3; ++c) {
                        mixOk = mixOk && sameBits(viaMix[c], expected[c]);
                    }
                    check(mixOk, caseId("ofxsPremultMixPix at Mix 1 and 0.5: the expected pixel mixed; the input alpha", e, k));
                }
                if (!e.invert) {
                    OFX::ofxsPremultMaskMixPix<float, 4, 1, true>(processed, true, 3, r.x, 0, src, r.masked, mask.image.get(), r.mix, false,
                                                                  viaMaskMixShort, kReference);
                    check(std::memcmp( viaMaskMixShort, viaMaskMix, sizeof(viaMaskMix) ) == 0,
                          caseId("ofxsPremultMaskMixPix without Invert and Fringe: the same", e, k));
                }
            }
        }
    }
    // no source pixel: black and transparent, as ofxsUnPremult reads it
    const float processed[4] = { 0.5f, 0.5f, 0.5f, 1.f };
    float dst[4];
    OFX::ofxsPremultPix<float, 4, 1>(processed, true, 3, false, kReference, static_cast<const float*>(NULL), dst);
    check(dst[0] == 0.f && dst[3] == 0.f, "ofxsPremultPix without a source pixel: black and transparent");
    // an RGB pixel has no alpha: neither divided nor multiplied, also with Invert
    const float rgb[3] = { 0.3f, 0.5f, 0.7f };
    for (const bool invert : { false, true }) {
        float unp[4], out[3];
        OFX::ofxsUnPremult<float, 3, 1>(rgb, unp, true, 3, invert, kReference);
        OFX::ofxsPremultPix<float, 3, 1>(unp, true, 3, invert, kReference, rgb, out);
        check(std::memcmp( out, rgb, sizeof(rgb) ) == 0, "an RGB pixel: unchanged by the rule");
    }
}

// 8-bit and 16-bit pixels: only the rows b <= 0 and 0 < b <= 1 occur
template <class PIX, int maxValue>
void
checkIntegerRows(const char* depth)
{
    const int alphas[] = { 0, 1, maxValue / 2, maxValue - 1, maxValue };
    for (const bool invert : { false, true }) {
        for (const int ai : alphas) {
            const PIX src[4] = { PIX(maxValue / 5), PIX(maxValue / 3), PIX(ai), PIX(ai) };
            const float a = ai / (float)maxValue;
            float unp[4];
            OFX::ofxsUnPremult<PIX, 4, maxValue>(src, unp, true, 3, invert, kReference);
            bool unpOk = sameBits(unp[3], a);
            for (int c = 0; c < 3; ++c) {
                unpOk = unpOk && sameBits( unp[c], expectedUnpremult(a, invert, src[c] / (float)maxValue) );
            }
            char id[160];
            std::snprintf(id, sizeof(id), "%s, alpha %d%s", depth, ai, invert ? " (Invert)" : "");
            check(unpOk, std::string(id) + ": ofxsUnPremult divides by b in (0, 1), no FLT_EPSILON threshold");
            const float b = tableFactor(a, invert);
            for (const float mix : { 1.f, 0.5f }) {
                PIX dst[4];
                OFX::ofxsPremultMixPix<PIX, 4, maxValue>(unp, true, 3, src, mix, dst, invert, OFX::MixClampEnum::eMixClamp, kReference);
                bool tripOk = (dst[3] == src[3]);
                for (int c = 0; c < 3; ++c) {
                    // at Mix 1: black where b == 0, else the stored colour within the rounding of the integer output
                    // (the quotient of a colour above the alpha is not clamped); at Mix 0.5, half way to the source
                    const float expected = (mix == 1.f) ? ( (b == 0.f) ? 0.f : (float)src[c] ) : ( (b == 0.f) ? src[c] * 0.5f : (float)src[c] );
                    tripOk = tripOk && (std::fabs(dst[c] - expected) <= 1.f);
                }
                check(tripOk, std::string(id) + ( (mix == 1.f) ? ": the round trip at Mix 1, the input alpha"
                                                                : ": the round trip at Mix 0.5, the input alpha" ));
            }
        }
    }
}

// ePremultRuleLegacy, the default, against the unchanged five-argument ofxsPremult and the pixel, mix and mask
// functions, at Mix 1, 0.5 and 0, with and without Invert
template <class PIX, int maxValue>
void
checkLegacyPixel(const PIX src[4],
                 const float unp[4],
                 bool invert,
                 const std::string& id)
{
    // a processed pixel whose alpha changed: Legacy multiplies by it
    const float processed[4] = { unp[0] * 0.5f, unp[1] + 0.25f, unp[2], unp[3] * 0.75f };
    float tmp[4];
    OFX::ofxsPremult<PIX, 4, maxValue>(processed, tmp, true, 3, invert);
    for (const float mix : { 1.f, 0.5f, 0.f }) {
        PIX expectedPix[4], expectedMix[4], expectedMaskMix[4];
        OFX::ofxsPix<PIX, 4, maxValue>(tmp, expectedPix);
        OFX::ofxsMixPix<PIX, 4, maxValue>(tmp, src, mix, expectedMix);
        OFX::ofxsMaskMixPix<PIX, 4, maxValue, true>(tmp, 0, 0, src, false, NULL, mix, false, expectedMaskMix);
        PIX pixDefault[4], pixLegacy[4], mixDefault[4], mixLegacy[4], maskMixDefault[4], maskMixLegacy[4], maskMixShort[4], maskMixShortLegacy[4];
        OFX::ofxsPremultPix<PIX, 4, maxValue>(processed, true, 3, pixDefault, invert);
        OFX::ofxsPremultPix<PIX, 4, maxValue>(processed, true, 3, invert, kLegacy, src, pixLegacy);
        OFX::ofxsPremultMixPix<PIX, 4, maxValue>(processed, true, 3, src, mix, mixDefault, invert);
        OFX::ofxsPremultMixPix<PIX, 4, maxValue>(processed, true, 3, src, mix, mixLegacy, invert, OFX::MixClampEnum::eMixClamp, kLegacy);
        OFX::ofxsPremultMaskMixPix<PIX, 4, maxValue, true>(processed, true, 3, invert, 0, 0, src, false, NULL, mix, false, maskMixDefault, false);
        OFX::ofxsPremultMaskMixPix<PIX, 4, maxValue, true>(processed, true, 3, invert, 0, 0, src, false, NULL, mix, false, maskMixLegacy, false,
                                                           OFX::MaskClampEnum::eMaskClampNone, OFX::MixClampEnum::eMixClamp, kLegacy);
        const bool pixOk = (std::memcmp( pixDefault, expectedPix, sizeof(expectedPix) ) == 0) &&
                           (std::memcmp( pixLegacy, expectedPix, sizeof(expectedPix) ) == 0);
        const bool mixOk = (std::memcmp( mixDefault, expectedMix, sizeof(expectedMix) ) == 0) &&
                           (std::memcmp( mixLegacy, expectedMix, sizeof(expectedMix) ) == 0);
        bool maskMixOk = (std::memcmp( maskMixDefault, expectedMaskMix, sizeof(expectedMaskMix) ) == 0) &&
                         (std::memcmp( maskMixLegacy, expectedMaskMix, sizeof(expectedMaskMix) ) == 0);
        if (!invert) {
            OFX::ofxsPremultMaskMixPix<PIX, 4, maxValue, true>(processed, true, 3, 0, 0, src, false, NULL, mix, false, maskMixShort);
            OFX::ofxsPremultMaskMixPix<PIX, 4, maxValue, true>(processed, true, 3, 0, 0, src, false, NULL, mix, false, maskMixShortLegacy, kLegacy);
            maskMixOk = maskMixOk && (std::memcmp( maskMixShort, expectedMaskMix, sizeof(expectedMaskMix) ) == 0) &&
                        (std::memcmp( maskMixShortLegacy, expectedMaskMix, sizeof(expectedMaskMix) ) == 0);
        }
        char m[48];
        std::snprintf(m, sizeof(m), ", Mix %g", mix);
        check(pixOk, id + m + ": ofxsPremultPix Legacy, the five-argument ofxsPremult then ofxsPix");
        check(mixOk, id + m + ": ofxsPremultMixPix Legacy, the five-argument ofxsPremult then ofxsMixPix");
        check(maskMixOk, id + m + ": ofxsPremultMaskMixPix Legacy, the five-argument ofxsPremult then ofxsMaskMixPix");
    }
}

template <class PIX, int maxValue>
void
checkLegacyInteger(const std::uint32_t golden[2][5][4],
                   const char* depth)
{
    const int alphas[] = { 0, 1, maxValue / 2, maxValue - 1, maxValue };
    for (int inv = 0; inv < 2; ++inv) {
        for (int i = 0; i < 5; ++i) {
            const PIX src[4] = { PIX(maxValue / 5), PIX(maxValue / 3), PIX(alphas[i]), PIX(alphas[i]) };
            float unpDefault[4], unpLegacy[4];
            OFX::ofxsUnPremult<PIX, 4, maxValue>(src, unpDefault, true, 3, inv == 1);
            OFX::ofxsUnPremult<PIX, 4, maxValue>(src, unpLegacy, true, 3, inv == 1, kLegacy);
            bool ok = true;
            for (int c = 0; c < 4; ++c) {
                ok = ok && (toBits(unpDefault[c]) == golden[inv][i][c]) && (toBits(unpLegacy[c]) == golden[inv][i][c]);
            }
            char id[120];
            std::snprintf(id, sizeof(id), "Legacy %s, alpha %d%s", depth, alphas[i], inv ? " (Invert)" : "");
            check(ok, std::string(id) + ": ofxsUnPremult, the values of 898a718");
            checkLegacyPixel<PIX, maxValue>(src, unpDefault, inv == 1, id);
        }
    }
}

void
checkLegacy()
{
    for (int i = 0; i < kNCases; ++i) {
        const EdgeCase& e = kCases[i];
        for (int k = 0; k < 4; ++k) {
            const float src[4] = { kColours[k][0], kColours[k][1], kColours[k][2], e.a };
            float unpDefault[4], unpLegacy[4];
            OFX::ofxsUnPremult<float, 4, 1>(src, unpDefault, true, 3, e.invert);
            OFX::ofxsUnPremult<float, 4, 1>(src, unpLegacy, true, 3, e.invert, kLegacy);
            bool ok = true;
            for (int c = 0; c < 4; ++c) {
                ok = ok && (toBits(unpDefault[c]) == kLegacyUnpremultFloat[i][k][c]) && (toBits(unpLegacy[c]) == kLegacyUnpremultFloat[i][k][c]);
            }
            check(ok, caseId("Legacy ofxsUnPremult: the values of 898a718", e, k));
            checkLegacyPixel<float, 1>(src, unpDefault, e.invert, caseId("Legacy float", e, k));
        }
    }
    checkLegacyInteger<unsigned char, 255>(kLegacyUnpremult8, "8-bit");
    checkLegacyInteger<unsigned short, 65535>(kLegacyUnpremult16, "16-bit");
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

// an RGBA, RGB or Alpha image of the fake host, one row of n pixels
template <class PIX>
struct TestImage
{
    std::vector<PIX> data;
    SxMock::Props props;
    std::unique_ptr<OFX::Image> image;

    TestImage(int n,
              const char* depth,
              const char* id,
              int nComponents = 4)
        : data(nComponents * n, PIX())
    {
        const OfxRectI b = { 0, 0, n, 1 };
        SxMock::setImageProps(props, data.data(), b, b,
                              (nComponents == 4) ? kOfxImageComponentRGBA : (nComponents == 3) ? kOfxImageComponentRGB : kOfxImageComponentAlpha,
                              depth, kOfxImagePreMultiplied, id);
        image.reset( new OFX::Image( props.handle() ) );
    }
};

// a copier on n pixels, with the rule (the default with useDefault), from src to dst, mixed with orig at Mix mix,
// masked by mask if not NULL
template <class Copier>
void
runCopier(OFX::ImageEffect& effect,
          const OFX::Image* src,
          OFX::Image* dst,
          const OFX::Image* orig,
          int n,
          bool invert,
          PremultRuleEnum rule,
          bool useDefault,
          double mix = 1.,
          const OFX::Image* mask = NULL)
{
    Copier copier(effect);
    copier.setDstImg(dst);
    copier.setSrcImg(src);
    copier.setOrigImg(orig);
    if (useDefault) {
        copier.setPremultMaskMix(true, 3, mix, invert);
    } else {
        copier.setPremultMaskMix(true, 3, mix, invert, rule);
    }
    if (mask) {
        copier.doMasking(true);
        copier.setMaskImg(mask, false);
    }
    copier.setRenderWindow(OfxRectI{ 0, 0, n, 1 }, OfxPointD{ 1., 1. });
    copier.process();
}

// the float copiers, Reference against the formulas and Legacy against 898a718 and the unchanged functions
void
checkFloatCopiers(OFX::ImageEffect& effect)
{
    using UnPremult = OFX::PixelCopierUnPremult<float, 4, 1, float, 4, 1>;
    using Premult = OFX::PixelCopierPremult<float, 4, 1, float, 4, 1>;
    using PremultMaskMix = OFX::PixelCopierPremultMaskMix<float, 4, 1, float, 4, 1>;
    for (const bool invert : { false, true }) {
        std::vector<int> cases;
        for (int i = 0; i < kNCases; ++i) {
            if (kCases[i].invert == invert) {
                cases.push_back(i);
            }
        }
        const int n = (int)cases.size() * 4;
        const std::string inv = invert ? ", Invert" : "";
        TestImage<float> src(n, kOfxBitDepthFloat, "src"), processed(n, kOfxBitDepthFloat, "processed");
        TestMask mask(n);
        for (int p = 0; p < n; ++p) {
            for (int c = 0; c < 3; ++c) {
                src.data[4 * p + c] = kColours[p % 4][c];
            }
            src.data[4 * p + 3] = kCases[cases[p / 4]].a;
        }

        // Reference: PixelCopierUnPremult divides, the alpha as stored
        TestImage<float> unp(n, kOfxBitDepthFloat, "unp");
        runCopier<UnPremult>(effect, src.image.get(), unp.image.get(), NULL, n, invert, kReference, false);
        bool unpOk = true;
        for (int p = 0; p < n; ++p) {
            const float a = src.data[4 * p + 3];
            unpOk = unpOk && sameBits(unp.data[4 * p + 3], a);
            for (int c = 0; c < 3; ++c) {
                unpOk = unpOk && sameBits( unp.data[4 * p + c], expectedUnpremult(a, invert, src.data[4 * p + c]) );
            }
        }
        check(unpOk, "PixelCopierUnPremult, Reference" + inv + ": the edge table");

        // the processed image: the colour changed, the alpha left as the input's (Reference plug-ins don't process it)
        processed.data = unp.data;
        for (int p = 0; p < n; ++p) {
            processed.data[4 * p] += 0.1f;
        }
        TestImage<float> premultOut(n, kOfxBitDepthFloat, "premultOut");
        runCopier<Premult>(effect, processed.image.get(), premultOut.image.get(), NULL, n, invert, kReference, false);
        bool premultOk = true;
        for (int p = 0; p < n; ++p) {
            const float a = processed.data[4 * p + 3];
            premultOk = premultOk && sameBits(premultOut.data[4 * p + 3], a);
            for (int c = 0; c < 3; ++c) {
                premultOk = premultOk && sameBits( premultOut.data[4 * p + c], expectedPremult(a, invert, processed.data[4 * p + c]) );
            }
        }
        check(premultOk, "PixelCopierPremult, Reference" + inv + ": the edge table, by its source's alpha");

        // PixelCopierPremultMaskMix: a processed alpha of 0.3, which the rule ignores; by the orig image's alpha, the
        // colour mixed with the orig pixel by the unchanged ofxsMaskMixPix, at Mix 1 and 0.5 and with a mask, and the
        // output alpha the orig's, bit for bit; without an orig image, by this source's alpha (0.3)
        TestImage<float> processedAlpha(n, kOfxBitDepthFloat, "processedAlpha");
        processedAlpha.data = processed.data;
        for (int p = 0; p < n; ++p) {
            processedAlpha.data[4 * p + 3] = 0.3f;
        }
        struct { double mix; bool masked; bool withOrig; } runs[] = {
            { 1., false, true }, { 0.5, false, true }, { 1., true, true }, { 1., false, false }, { 0.5, false, false },
        };
        for (const auto& r : runs) {
            TestImage<float> out(n, kOfxBitDepthFloat, "out");
            runCopier<PremultMaskMix>(effect, processedAlpha.image.get(), out.image.get(), r.withOrig ? src.image.get() : NULL, n, invert,
                                      kReference, false, r.mix, r.masked ? mask.image.get() : NULL);
            bool ok = true;
            for (int p = 0; p < n; ++p) {
                const float* q = &processedAlpha.data[4 * p];
                const float* o = r.withOrig ? &src.data[4 * p] : NULL;
                const float a = o ? o[3] : q[3];
                float tmp[4] = { 0.f, 0.f, 0.f, a };
                for (int c = 0; c < 3; ++c) {
                    tmp[c] = expectedPremult(a, invert, q[c]);
                }
                float expected[4];
                OFX::ofxsMaskMixPix<float, 4, 1, true>(tmp, p, 0, o, r.masked, mask.image.get(), (float)r.mix, false, expected);
                ok = ok && sameBits(out.data[4 * p + 3], a);
                for (int c = 0; c < 3; ++c) {
                    ok = ok && sameBits(out.data[4 * p + c], expected[c]);
                }
            }
            char id[200];
            std::snprintf(id, sizeof(id), "PixelCopierPremultMaskMix, Reference%s, Mix %g%s%s: the edge table, the input alpha", inv.c_str(),
                          r.mix, r.masked ? ", masked" : "", r.withOrig ? ", by the orig image's alpha" : ", no orig image: by its source's alpha");
            check(ok, id);
        }

        // Legacy, the default: PixelCopierUnPremult gives the values of 898a718; PixelCopierPremult and
        // PixelCopierPremultMaskMix the five-argument ofxsPremult (by the processed alpha), then ofxsMaskMixPix
        for (const bool useDefault : { true, false }) {
            const std::string which = useDefault ? " by default" : "";
            TestImage<float> legacyUnp(n, kOfxBitDepthFloat, "legacyUnp"), legacyPremult(n, kOfxBitDepthFloat, "legacyPremult"),
                             legacyMaskMix(n, kOfxBitDepthFloat, "legacyMaskMix");
            runCopier<UnPremult>(effect, src.image.get(), legacyUnp.image.get(), NULL, n, invert, kLegacy, useDefault);
            runCopier<Premult>(effect, processedAlpha.image.get(), legacyPremult.image.get(), NULL, n, invert, kLegacy, useDefault);
            runCopier<PremultMaskMix>(effect, processedAlpha.image.get(), legacyMaskMix.image.get(), src.image.get(), n, invert, kLegacy,
                                      useDefault, 0.5);
            bool unpLegacyOk = true, premultLegacyOk = true, maskMixLegacyOk = true;
            for (int p = 0; p < n; ++p) {
                for (int c = 0; c < 4; ++c) {
                    unpLegacyOk = unpLegacyOk && (toBits(legacyUnp.data[4 * p + c]) == kLegacyUnpremultFloat[cases[p / 4]][p % 4][c]);
                }
                float tmp[4], expected[4];
                OFX::ofxsPremult<float, 4, 1>(&processedAlpha.data[4 * p], tmp, true, 3, invert);
                premultLegacyOk = premultLegacyOk && (std::memcmp( &legacyPremult.data[4 * p], tmp, sizeof(tmp) ) == 0);
                OFX::ofxsMaskMixPix<float, 4, 1, true>(tmp, p, 0, &src.data[4 * p], false, NULL, 0.5f, false, expected);
                maskMixLegacyOk = maskMixLegacyOk && (std::memcmp( &legacyMaskMix.data[4 * p], expected, sizeof(expected) ) == 0);
            }
            check(unpLegacyOk, "PixelCopierUnPremult, Legacy" + which + inv + ": the values of 898a718");
            check(premultLegacyOk, "PixelCopierPremult, Legacy" + which + inv + ": the five-argument ofxsPremult");
            check(maskMixLegacyOk, "PixelCopierPremultMaskMix, Legacy" + which + inv + ", Mix 0.5: the five-argument ofxsPremult, then ofxsMaskMixPix");
        }
    }
}

// RGBA to RGB: the copiers premultiply by the alpha of the RGBA source with every rule of the table, as Legacy
// premultiplies by it, also with an RGB orig image (which has no alpha); an RGB source is not premultiplied
void
checkRGBCopiers(OFX::ImageEffect& effect)
{
    for (const bool invert : { false, true }) {
        std::vector<int> cases;
        for (int i = 0; i < kNCases; ++i) {
            if (kCases[i].invert == invert) {
                cases.push_back(i);
            }
        }
        const int n = (int)cases.size() * 4;
        TestImage<float> unp(n, kOfxBitDepthFloat, "unpRGBA"), orig(n, kOfxBitDepthFloat, "origRGB", 3);
        for (int p = 0; p < n; ++p) {
            for (int c = 0; c < 3; ++c) {
                // finite colours in [0, 1], for the 8-bit output
                unp.data[4 * p + c] = std::isfinite(kColours[p % 4][c]) ? std::fabs( std::fmod(kColours[p % 4][c], 1.f) ) : 0.5f;
                orig.data[3 * p + c] = 0.25f;
            }
            unp.data[4 * p + 3] = kCases[cases[p / 4]].a;
        }
        const std::string inv = invert ? ", Invert" : "";
        TestImage<float> rgb(n, kOfxBitDepthFloat, "rgb", 3), rgbMaskMix(n, kOfxBitDepthFloat, "rgbMaskMix", 3),
                         rgbMaskMixOrig(n, kOfxBitDepthFloat, "rgbMaskMixOrig", 3);
        TestImage<unsigned char> rgb8(n, kOfxBitDepthByte, "rgb8", 3);
        runCopier<OFX::PixelCopierPremult<float, 4, 1, float, 3, 1> >(effect, unp.image.get(), rgb.image.get(), NULL, n, invert, kReference, false);
        runCopier<OFX::PixelCopierPremultMaskMix<float, 4, 1, float, 3, 1> >(effect, unp.image.get(), rgbMaskMix.image.get(), NULL, n, invert,
                                                                             kReference, false);
        runCopier<OFX::PixelCopierPremultMaskMix<float, 4, 1, float, 3, 1> >(effect, unp.image.get(), rgbMaskMixOrig.image.get(),
                                                                             orig.image.get(), n, invert, kReference, false);
        runCopier<OFX::PixelCopierPremult<float, 4, 1, unsigned char, 3, 255> >(effect, unp.image.get(), rgb8.image.get(), NULL, n, invert,
                                                                                 kReference, false);
        bool ok = true, okMaskMix = true, okOrig = true, ok8 = true;
        for (int p = 0; p < n; ++p) {
            const float a = unp.data[4 * p + 3];
            for (int c = 0; c < 3; ++c) {
                const float expected = expectedPremult(a, invert, unp.data[4 * p + c]);
                ok = ok && sameBits(rgb.data[3 * p + c], expected);
                okMaskMix = okMaskMix && sameBits(rgbMaskMix.data[3 * p + c], expected);
                okOrig = okOrig && sameBits(rgbMaskMixOrig.data[3 * p + c], expected);
                const int expected8 = (int)(std::fmin(std::fmax(expected * 255.f, 0.f), 255.f) + 0.5f);
                ok8 = ok8 && (std::abs(int(rgb8.data[3 * p + c]) - expected8) <= 1);
            }
        }
        check(ok, "PixelCopierPremult RGBA to RGB, Reference" + inv + ": the edge table, by the source's alpha");
        check(okMaskMix, "PixelCopierPremultMaskMix RGBA to RGB, Reference" + inv + ": the edge table, by the source's alpha");
        check(okOrig, "PixelCopierPremultMaskMix RGBA to RGB with an RGB orig image, Reference" + inv + ": by the source's alpha");
        check(ok8, "PixelCopierPremult RGBA float to RGB 8-bit, Reference" + inv + ": the edge table, by the source's alpha");

        // an RGB source has no alpha: copied as it is
        TestImage<float> rgbOut(n, kOfxBitDepthFloat, "rgbOut", 3);
        runCopier<OFX::PixelCopierPremult<float, 3, 1, float, 3, 1> >(effect, orig.image.get(), rgbOut.image.get(), NULL, n, invert, kReference,
                                                                       false);
        check(rgbOut.data == orig.data, "PixelCopierPremult RGB to RGB, Reference" + inv + ": unchanged");
    }

    // an Alpha source into RGBA (no colour): with an RGBA orig image, the orig's alpha, bit for bit, and a black
    // colour; without one, not premultiplied (the source's alpha, and 0 colour)
    const int n = 4;
    TestImage<float> alphaSrc(n, kOfxBitDepthFloat, "alphaSrc", 1), orig(n, kOfxBitDepthFloat, "origRGBA"), withOrig(n, kOfxBitDepthFloat, "withOrig"),
                     noOrig(n, kOfxBitDepthFloat, "noOrig");
    const float origAlphas[n] = { 0.5f, 1.5f, kNaN, -0.5f };
    for (int p = 0; p < n; ++p) {
        alphaSrc.data[p] = 0.25f;
        orig.data[4 * p] = orig.data[4 * p + 1] = orig.data[4 * p + 2] = 0.4f;
        orig.data[4 * p + 3] = origAlphas[p];
    }
    runCopier<OFX::PixelCopierPremultMaskMix<float, 1, 1, float, 4, 1> >(effect, alphaSrc.image.get(), withOrig.image.get(), orig.image.get(), n,
                                                                          false, kReference, false);
    runCopier<OFX::PixelCopierPremultMaskMix<float, 1, 1, float, 4, 1> >(effect, alphaSrc.image.get(), noOrig.image.get(), NULL, n, false,
                                                                          kReference, false);
    bool okWith = true, okWithout = true;
    for (int p = 0; p < n; ++p) {
        okWith = okWith && sameBits(withOrig.data[4 * p + 3], origAlphas[p]);
        okWithout = okWithout && (noOrig.data[4 * p + 3] == 0.25f);
        for (int c = 0; c < 3; ++c) {
            okWith = okWith && (withOrig.data[4 * p + c] == 0.f);
            okWithout = okWithout && (noOrig.data[4 * p + c] == 0.f);
        }
    }
    check(okWith, "PixelCopierPremultMaskMix Alpha to RGBA with an orig image, Reference: the orig's alpha, black");
    check(okWithout, "PixelCopierPremultMaskMix Alpha to RGBA without an orig image, Reference: not premultiplied");
}

// 8-bit and 16-bit copiers: the unpremultiplied colour in float, then premultiplied back to the integer depth by the
// orig image's alpha, at Mix 1 and 0.5
template <class PIX, int maxValue>
void
checkIntegerCopiers(OFX::ImageEffect& effect,
                    const char* depth,
                    const char* bitDepth)
{
    const int alphas[] = { 0, 1, maxValue / 2, maxValue - 1, maxValue };
    const int n = 5;
    for (const bool invert : { false, true }) {
        TestImage<PIX> src(n, bitDepth, "srcInt");
        TestImage<float> unp(n, kOfxBitDepthFloat, "unpInt");
        for (int p = 0; p < n; ++p) {
            src.data[4 * p] = PIX(maxValue / 5);
            src.data[4 * p + 1] = PIX(maxValue / 3);
            src.data[4 * p + 2] = PIX(alphas[p]);
            src.data[4 * p + 3] = PIX(alphas[p]);
        }
        runCopier<OFX::PixelCopierUnPremult<PIX, 4, maxValue, float, 4, 1> >(effect, src.image.get(), unp.image.get(), NULL, n, invert, kReference,
                                                                             false);
        bool unpOk = true;
        for (int p = 0; p < n; ++p) {
            const float a = alphas[p] / (float)maxValue;
            unpOk = unpOk && sameBits(unp.data[4 * p + 3], a);
            for (int c = 0; c < 3; ++c) {
                unpOk = unpOk && sameBits( unp.data[4 * p + c], expectedUnpremult(a, invert, src.data[4 * p + c] / (float)maxValue) );
            }
        }
        const std::string id = std::string(depth) + (invert ? ", Invert" : "");
        check(unpOk, "PixelCopierUnPremult " + id + " to float, Reference: the edge table");
        for (const double mix : { 1., 0.5 }) {
            TestImage<PIX> out(n, bitDepth, "outInt");
            runCopier<OFX::PixelCopierPremultMaskMix<float, 4, 1, PIX, 4, maxValue> >(effect, unp.image.get(), out.image.get(), src.image.get(), n,
                                                                                      invert, kReference, false, mix);
            bool tripOk = true;
            for (int p = 0; p < n; ++p) {
                const float b = tableFactor(alphas[p] / (float)maxValue, invert);
                tripOk = tripOk && (out.data[4 * p + 3] == src.data[4 * p + 3]);
                for (int c = 0; c < 3; ++c) {
                    const float s = src.data[4 * p + c];
                    const float expected = (b == 0.f) ? s * (float)(1. - mix) : s;
                    tripOk = tripOk && (std::fabs(out.data[4 * p + c] - expected) <= 1.f);
                }
            }
            check(tripOk, "PixelCopierPremultMaskMix float to " + id + ", Reference, Mix " + ( (mix == 1.) ? "1" : "0.5" ) +
                  ": the round trip, black where b <= 0, the orig image's alpha");
        }
    }
}

// paramDefine of the fake host (which has none): the param, in the effect's param set
OfxStatus
paramDefine(OfxParamSetHandle paramSet,
            const char* paramType,
            const char* name,
            OfxPropertySetHandle* propertySet)
{
    SxMock::ParamSet* ps = reinterpret_cast<SxMock::ParamSet*>(paramSet);
    std::unique_ptr<SxMock::Param>& p = ps->params[name];
    p.reset(new SxMock::Param);
    p->name = name;
    p->type = paramType;
    if (std::string(paramType) == kOfxParamTypeChoice) {
        // known, but empty: the options that ofxsPremultDescribeParams appends to its (secret) By menu
        p->props.s[kOfxParamPropChoiceOption];
#ifdef kOfxParamPropChoiceEnum
        p->props.s[kOfxParamPropChoiceEnum];
#endif
#ifdef kOfxParamPropChoiceOrder
        p->props.i[kOfxParamPropChoiceOrder];
#endif
    }
    *propertySet = p->props.handle();

    return kOfxStatOK;
}

void
checkHint()
{
    static OfxParameterSuiteV1 prs = *OFX::Private::gParamSuite;
    prs.paramDefine = paramDefine;
    OfxParameterSuiteV1* const saved = OFX::Private::gParamSuite;
    OFX::Private::gParamSuite = &prs;
    for (int r = 0; r < 3; ++r) {
        SxMock::Effect mock(NULL);
        OFX::ImageEffectDescriptor desc( mock.handle() );
        try {
            if (r == 0) {
                OFX::ofxsPremultDescribeParams(desc, NULL);
            } else {
                OFX::ofxsPremultDescribeParams(desc, NULL, true, (r == 2) ? kReference : kLegacy);
            }
        } catch (const std::exception& e) {
            check(false, std::string("ofxsPremultDescribeParams on the fake host: ") + e.what());
            continue;
        }
        const SxMock::Param& p = *mock.params.params[kParamPremult];
        const auto it = p.props.s.find(kOfxParamPropHint);
        const std::string hint = ( it == p.props.s.end() || it->second.empty() ) ? std::string() : it->second[0];
        check(hint == ( (r == 2) ? kParamPremultHintReference : kParamPremultHint ),
              "ofxsPremultDescribeParams: kParamPremultHintReference with Reference, kParamPremultHint by default");
    }
    OFX::Private::gParamSuite = saved;
}
} // namespace

int
main()
{
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;
    static OfxImageEffectSuiteV1 es = *OFX::Private::gEffectSuite;
    es.abort = neverAbort;
    OFX::Private::gEffectSuite = &es;

    checkMeasured();
    checkMeasuredSubnormal();
    checkFloatRows();
    checkIntegerRows<unsigned char, 255>("8-bit");
    checkIntegerRows<unsigned short, 65535>("16-bit");
    checkLegacy();
    {
        SxMock::Effect mock(NULL);
        mock.addClip(kOfxImageEffectOutputClipName);
        TestEffect effect( mock.handle() );
        checkFloatCopiers(effect);
        checkRGBCopiers(effect);
        checkIntegerCopiers<unsigned char, 255>(effect, "8-bit", kOfxBitDepthByte);
        checkIntegerCopiers<unsigned short, 65535>(effect, "16-bit", kOfxBitDepthShort);
    }
    checkHint();

    return SxCheck::summary("premult reference");
}
