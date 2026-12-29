// functional_mask_fringe_premult_invert: the Fringe of the shared mask block (ofxsMaskFringe, ofxsMaskMixPix),
// the Invert of the shared (un)premult block (ofxsUnPremult, ofxsPremult with premultInvert), and the runtime
// channel selector helpers (ofxsRGBAProcessing.h), added for openfx-misc#271.
//
// What it checks:
// - ofxsMaskFringe is 4 c (1 - c) for c = m clamped to [0, 1] (1 at 0.5, 0 at 0 and 1, 0 outside [0, 1]), and with
//   Invert Mask its complement 1 - 4 c (1 - c) for every m, continuous at 1 (0.99, 1 and 1.5); a NaN mask is 0;
// - ofxsMaskMixPix gives the Fringe weight where there is no mask pixel (a mask of 0), times Mix, and the
//   former weights without Fringe;
// - ofxsUnPremult and ofxsPremult with premultInvert divide and multiply the colour by d = 1 - alpha where
//   FLT_EPSILON < d < 1 (not at d = 2^-24), leave it unchanged where d >= 1 (alpha <= 0), give a signed 0 where
//   d <= 0 (alpha >= 1, also for an infinite colour) and for a NaN alpha, keep alpha, also for byte samples, and
//   ofxsPremultMaskMixPix passes premultInvert on; without it (the default), they give the former results, bit
//   for bit;
// - without Invert, an infinite alpha (un)premultiplies as FLT_MAX, which gives back a finite colour;
// - the unpremultiplied colour is the plain quotient, with and without Invert: an infinite colour stays +-inf and
//   an overflowing quotient (a huge colour with a tiny alpha, or 1 - alpha) gives +-inf, not +-FLT_MAX, and
//   ofxsPremult takes it back to +-inf, not NaN;
// - ofxsCopyBackUnprocessedChannels copies the channels that are not processed (A of an Alpha image, 0 without
//   a source pixel), and leaves an XY image as the compile-time overload does; ofxsProcessChannelsNone and
//   ofxsProcessChannelsAll tell when no channel and when every channel of an image is processed;
// - the mask clamp (eMaskClampWeight, #358): ofxsMaskClampedWeight, and ofxsMaskMixPix on an Alpha mask image of
//   the fake host, give the weights measured once on the reference host (Invert Mask and Fringe on the raw mask
//   value, times Mix, clamped to [0, 1]: so with Mix 0.5 a mask of 4 applies the effect fully); ofxsMaskMix and
//   ofxsPremultMaskMixPix pass it on (and both default to eMaskClampNone); a NaN mask is 0 and +-inf is +-FLT_MAX, also
//   with Invert Mask; 8-bit and 16-bit masks are normalised first; with Fringe, the weight is Fringe on the raw mask
//   value, then Invert Mask, times Mix, clamped (ofxsMaskFringeUnclamped: with Mix 0.5, Invert Mask and a mask of
//   -0.1 it is 0.72, of 1.001 0.502, of 1.5, 2 and 3 1), a negative Mix gives 0 for every mask, with and without
//   Fringe and Invert Mask (measured: not the clamped product), Mix 1 and 2 give the measured weights, and a NaN
//   mask gives 0; for a Mix in [0, 1], it gives the weights of eMaskClampNone clamped to [0, 1], bit for bit,
//   without Fringe and with Fringe on a mask in [0, 1] (so unchanged for a mask in [0, 1]), and within a few ulp of
//   clamp(Fringe on the raw mask x Mix) outside; and without it (the default) ofxsMaskMixPix gives the former raw
//   weights, bit for bit, also outside [0, 1];
// - the mask clamped before Mix (eMaskClampMask, for openfx-misc's Dissolve): the weight is clamp(mask) x Mix, so a
//   mask of 1.5 with Mix 0.6 gives 0.6 (0.9 with eMaskClampWeight) and a negative one 0, with Invert Mask on the raw
//   mask before the clamp, and Fringe on the mask clamped to [0, 1] (ofxsMaskFringe); on float, 8-bit and 16-bit
//   masks; it is the weight of eMaskClampWeight, bit for bit, for a mask in [0, 1] or with Fringe without Invert
//   Mask, and for a Mix above 1 with eMixClampWeight;
//   with eMixClamp a Mix above 1 is 1, with eMixClampNone Mix extrapolates as without a mask (a NaN Mix gives black);
//   ofxsMaskClampedWeight with eMaskClampNone is the raw weight, bit for bit;
// - ofxsMaskClampFromMajor gives eMaskClampWeight from the first major version with the clamp on, and eMaskClampNone
//   before it, also at compile time; ofxsMixClampFromMajor gives eMixClampWeight and eMixClamp the same way, at compile
//   time;
// - the Mix clamp (MixClampEnum): Mix is clamped to [0, 1] by default (a host may not enforce its hard range); with
//   eMixClampWeight and a mask, a Mix below 0 is 0 and a Mix above 1 multiplies the mask value, then the weight is
//   clamped to [0, 1] (as the reference host's masked Transform renders it: with a mask of 0.25, a Mix of 2 gives
//   0.5, and with a mask of 0.0625, Mix 11 gives 0.6875); Mix is extrapolated without bound with eMixClampNone (as the
//   reference host's CopyRectangle, also at Mix -10 and 11), in ofxsMixPix, ofxsMaskMixPix and ofxsMaskMix, and through
//   ofxsPremultMixPix and ofxsPremultMaskMixPix; on a mask with eMaskClampWeight, eMixClamp clamps Mix before it
//   multiplies the mask; a NaN Mix is 0, or black with eMixClampNone (the source on a mask with eMaskClampWeight); a
//   Mix in [0, 1] is unchanged, bit for bit;
// - the mix of infinite values (ofxsMixValue, ofxsMixPix, ofxsMaskMixPix): an infinity mixed with a finite value
//   stays infinite, also without a source pixel, two overflowing finite products give +-inf (not +-FLT_MAX), and
//   opposite infinities give the one with the larger weight in magnitude (also when extrapolating), 0 for equal
//   weights (Mix 0.5); an infinite product beside a finite one that overflows to the opposite infinity gives the
//   infinity, with or without fused multiply-adds; a NaN input gives 0, as before.
// - ofxsMaskMixWeight (#405) is the weight that ofxsMaskMixPix applies, bit for bit, on float, 8-bit and 16-bit masks
//   (outside [0, 1], NaN, +-inf, no mask pixel, no mask image), with and without a mask, Invert Mask and Fringe, for
//   Mix below 0, above 1, NaN and +-inf, and every mask and Mix clamp; and a few of its weights by value.
// Why: the plug-ins pass these values at every pixel, and their defaults (Fringe, Invert and the mask clamp off, all
// channels) must keep the output of the existing projects.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

#include "MockHost.h"
#include "SxCheck.h"
#include "ofxsMaskMix.h"
#include "ofxsRGBAProcessing.h"

namespace {

using SxCheck::sameBits;

void
check(bool ok,
      const char* what,
      double v)
{
    if ( !SxCheck::count(ok) ) {
        std::printf("FAIL: %s (%.9g)\n", what, v);
    }
}

bool
closeTo(double a,
        double b)
{
    return std::abs(a - b) <= 1e-6;
}

void
checkFringe()
{
    using OFX::ofxsMaskFringe;
    const struct { float m, weight, inverted; } values[] = {
        { -0.5f, 0.f, 1.f }, { 0.f, 0.f, 1.f }, { 0.25f, 0.75f, 0.25f }, { 0.5f, 1.f, 0.f },
        { 0.75f, 0.75f, 0.25f }, { 1.f, 0.f, 1.f }, { 1.5f, 0.f, 1.f },
    };
    for (const auto& v : values) {
        check(closeTo(ofxsMaskFringe(v.m, false), v.weight), "ofxsMaskFringe: 4 c (1 - c), c = m clamped to [0, 1]", v.m);
        check(closeTo(ofxsMaskFringe(v.m, true), v.inverted), "ofxsMaskFringe inverted: 1 - 4 c (1 - c)", v.m);
    }
    check(ofxsMaskFringe(NAN, false) == 0.f, "ofxsMaskFringe: a NaN mask is 0", 0.);
    check(ofxsMaskFringe(NAN, true) == 1.f, "ofxsMaskFringe inverted: a NaN mask is 0", 0.);
    // with Invert Mask, the weight is continuous at 1: no line just inside a soft mask edge, and the effect applies
    // fully inside the mask, also with the mask clamp
    const struct { float m, expected; } nearOne[] = { { 0.99f, 0.9604f }, { 1.f, 1.f }, { 1.5f, 1.f } };
    for (const auto& v : nearOne) {
        check(std::abs(ofxsMaskFringe(v.m, true) - v.expected) <= 1e-5, "ofxsMaskFringe inverted near 1: 1 - 4 c (1 - c)", v.m);
        check(std::abs(OFX::ofxsMaskClampedWeight(v.m, true, true, 1.f, OFX::MaskClampEnum::eMaskClampWeight) - v.expected) <= 1e-5,
              "ofxsMaskClampedWeight, Fringe inverted near 1: 1 - 4 c (1 - c)", v.m);
    }
    check(std::abs(ofxsMaskFringe(0.99f, true) - ofxsMaskFringe(1.f, true)) < 0.05f, "ofxsMaskFringe inverted: continuous at 1", 0.99);

    // no mask pixel (the mask is 0 there): the Fringe weight of 0, times Mix
    const float tmp[4] = { 1.f, 1.f, 1.f, 1.f };
    const float src[4] = { 0.f, 0.f, 0.f, 0.f };
    for (const bool invert : { false, true }) {
        for (const bool fringe : { false, true }) {
            float dst[4];
            OFX::ofxsMaskMixPix<float, 4, 1, true>(tmp, 0, 0, src, true, NULL, 0.5f, invert, dst, fringe);
            const float expected = 0.5f * ( fringe ? ofxsMaskFringe(0.f, invert) : (invert ? 1.f : 0.f) );
            check(closeTo(dst[0], expected), "ofxsMaskMixPix: the weight of a mask of 0, times Mix", dst[0]);
        }
    }
}

void
checkPremultInvert()
{
    using OFX::ofxsPremult;
    using OFX::ofxsUnPremult;
    // d = 1 - alpha = 0.4: the colour divided by 0.4, then multiplied by it
    {
        const float src[4] = { 0.16f, 0.04f, -0.36f, 0.6f };
        float unp[4];
        ofxsUnPremult<float, 4, 1>(src, unp, true, 3, true);
        check(closeTo(unp[0], 0.4) && closeTo(unp[1], 0.1) && closeTo(unp[2], -0.9), "ofxsUnPremult inverted: divided by 1 - alpha", unp[0]);
        check(unp[3] == 0.6f, "ofxsUnPremult inverted: alpha unchanged", unp[3]);
        float pre[4];
        ofxsPremult<float, 4, 1>(unp, pre, true, 3, true);
        check(closeTo(pre[0], 0.16) && closeTo(pre[1], 0.04) && closeTo(pre[2], -0.36) && (pre[3] == 0.6f),
              "ofxsPremult inverted: multiplied by 1 - alpha, alpha unchanged", pre[0]);
    }
    // alpha <= 0 (d >= 1): unchanged; alpha >= 1 (d <= 0): no division, a signed 0
    for (const float a : { -0.25f, 0.f }) {
        const float src[4] = { 0.3f, -0.6f, 0.2f, a };
        float unp[4], pre[4];
        ofxsUnPremult<float, 4, 1>(src, unp, true, 3, true);
        ofxsPremult<float, 4, 1>(unp, pre, true, 3, true);
        check( (unp[0] == 0.3f) && (unp[1] == -0.6f) && (pre[0] == 0.3f) && (pre[1] == -0.6f) && (pre[3] == a),
               "inverted (un)premult: alpha <= 0 leaves the colour unchanged", a );
    }
    for (const float a : { 1.f, 1.25f }) {
        const float src[4] = { 0.3f, -0.6f, 0.2f, a };
        float unp[4], pre[4];
        ofxsUnPremult<float, 4, 1>(src, unp, true, 3, true);
        ofxsPremult<float, 4, 1>(unp, pre, true, 3, true);
        check( (unp[0] == 0.3f) && (pre[0] == 0.f) && !std::signbit(pre[0]) && (pre[1] == 0.f) && std::signbit(pre[1]) && (pre[3] == a),
               "inverted (un)premult: alpha >= 1 gives a signed 0", a );
    }
    // an infinite colour at alpha = 1 (d = 0, not divided): the signed 0, not inf * 0 = NaN
    {
        const float src[4] = { INFINITY, -INFINITY, 0.f, 1.f };
        float unp[4], pre[4];
        ofxsUnPremult<float, 4, 1>(src, unp, true, 3, true);
        ofxsPremult<float, 4, 1>(unp, pre, true, 3, true);
        check( (pre[0] == 0.f) && !std::signbit(pre[0]) && (pre[1] == 0.f) && std::signbit(pre[1]) && (pre[2] == 0.f) && (pre[3] == 1.f),
               "inverted (un)premult: an infinite colour at alpha = 1 gives a signed 0", pre[0] );
    }
    // a NaN alpha gives the signed 0 of alpha >= 1, as without Invert (not NaN)
    {
        const float src[4] = { 0.3f, -0.6f, 0.2f, NAN };
        float unp[4], pre[4];
        ofxsUnPremult<float, 4, 1>(src, unp, true, 3, true);
        ofxsPremult<float, 4, 1>(unp, pre, true, 3, true);
        check( (unp[0] == 0.3f) && (pre[0] == 0.f) && !std::signbit(pre[0]) && (pre[1] == 0.f) && std::signbit(pre[1]),
               "inverted (un)premult: a NaN alpha gives a signed 0", pre[0] );
    }
    // the FLT_EPSILON guard: d = 2^-24 is not divided, d = 2^-22 is
    {
        const float src[4] = { 0.5f, 0.f, 0.f, 1.f - 0x1p-24f };
        float unp[4];
        ofxsUnPremult<float, 4, 1>(src, unp, true, 3, true);
        check(unp[0] == 0.5f, "ofxsUnPremult inverted: 1 - alpha = 2^-24 is not divided", unp[0]);
        const float src2[4] = { 0x1p-23f, 0.f, 0.f, 1.f - 0x1p-22f };
        ofxsUnPremult<float, 4, 1>(src2, unp, true, 3, true);
        check(unp[0] == 0.5f, "ofxsUnPremult inverted: 1 - alpha = 2^-22 is divided", unp[0]);
    }
    // ofxsPremultMaskMixPix gives premultInvert to ofxsPremult (1 - alpha = 0.4), and its former overload
    // premultiplies by alpha
    {
        const float unp[4] = { 0.4f, 0.1f, -0.9f, 0.6f };
        float dst[4];
        OFX::ofxsPremultMaskMixPix<float, 4, 1, true>(unp, true, 3, true, 0, 0, NULL, false, NULL, 1.f, false, dst, false);
        check(closeTo(dst[0], 0.16) && closeTo(dst[1], 0.04) && closeTo(dst[2], -0.36) && (dst[3] == 0.6f),
              "ofxsPremultMaskMixPix with premultInvert: multiplied by 1 - alpha", dst[0]);
        OFX::ofxsPremultMaskMixPix<float, 4, 1, true>(unp, true, 3, 0, 0, NULL, false, NULL, 1.f, false, dst);
        check(closeTo(dst[0], 0.24) && (dst[3] == 0.6f), "ofxsPremultMaskMixPix, former overload: multiplied by alpha", dst[0]);
    }
    // byte samples: 1 - 153/255 = 0.4
    {
        const unsigned char src[4] = { 41, 10, 92, 153 };
        float unp[4];
        ofxsUnPremult<unsigned char, 4, 255>(src, unp, true, 3, true);
        check(closeTo(unp[0], 41 / 255. / 0.4) && closeTo(unp[3], 0.6), "ofxsUnPremult inverted, byte", unp[0]);
    }
    // premult off: Invert does nothing
    {
        const float src[4] = { 0.16f, 0.04f, 0.36f, 0.6f };
        float unp[4], pre[4];
        ofxsUnPremult<float, 4, 1>(src, unp, false, 3, true);
        ofxsPremult<float, 4, 1>(unp, pre, false, 3, true);
        check( (unp[0] == 0.16f) && (pre[0] == 0.16f), "(un)premult off: Invert does nothing", unp[0] );
    }
    // the default (no Invert) is the former (un)premult, bit for bit
    for (const float a : { -0.5f, 0.f, 1e-9f, 0.25f, 0.6f, 1.f, 1.5f }) {
        const float src[4] = { 0.3f, -0.6f, 1e30f, a };
        float unp[4], unpDefault[4], pre[4], preDefault[4];
        ofxsUnPremult<float, 4, 1>(src, unp, true, 3, false);
        ofxsUnPremult<float, 4, 1>(src, unpDefault, true, 3);
        ofxsPremult<float, 4, 1>(unp, pre, true, 3, false);
        ofxsPremult<float, 4, 1>(unpDefault, preDefault, true, 3);
        bool same = true;
        for (int c = 0; c < 4; ++c) {
            same = same && (unp[c] == unpDefault[c]) && (pre[c] == preDefault[c]);
        }
        check(same, "(un)premult without Invert: the default", a);
    }
}

// The default (un)premult of an infinite alpha: as by FLT_MAX, a finite colour (c / inf = 0, then 0 * inf, gave
// NaN), the colour of a no-op process, as for a finite alpha >= 1
void
checkInfiniteAlpha()
{
    using OFX::ofxsPremult;
    using OFX::ofxsUnPremult;
    const float src[4] = { 0.5f, -0.25f, 0.f, INFINITY };
    float unp[4], pre[4];
    ofxsUnPremult<float, 4, 1>(src, unp, true, 3);
    ofxsPremult<float, 4, 1>(unp, pre, true, 3);
    check( (std::abs(pre[0] - 0.5f) <= 1e-5f) && (std::abs(pre[1] + 0.25f) <= 1e-5f) && (pre[2] == 0.f) && (pre[3] == FLT_MAX),
           "(un)premult, alpha = +inf: the colour, finite", pre[0] );
    const float zero[4] = { 0.f, -0.f, 0.f, INFINITY };
    ofxsPremult<float, 4, 1>(zero, pre, true, 3);
    check( (pre[0] == 0.f) && !std::signbit(pre[0]) && (pre[1] == 0.f) && std::signbit(pre[1]) && (pre[3] == FLT_MAX),
           "ofxsPremult, alpha = +inf: a colour of 0 stays a signed 0", pre[0] );
}

// An infinite or overflowing unpremultiplied colour is +-inf: the quotient is not clamped to +-FLT_MAX, with or
// without Invert, and premultiplying it back gives +-inf (an operation that would make a NaN guards itself)
void
checkUnpremultInfinite()
{
    using OFX::ofxsPremult;
    using OFX::ofxsUnPremult;
    for (const bool invert : { false, true }) {
        // an infinite colour, alpha = 0.5 (and 1 - alpha = 0.5)
        {
            const float src[4] = { INFINITY, -INFINITY, 0.25f, 0.5f };
            float unp[4], pre[4];
            ofxsUnPremult<float, 4, 1>(src, unp, true, 3, invert);
            check( (unp[0] == INFINITY) && (unp[1] == -INFINITY) && (unp[2] == 0.5f) && (unp[3] == 0.5f),
                   invert ? "ofxsUnPremult inverted: an infinite colour stays +-inf" : "ofxsUnPremult: an infinite colour stays +-inf",
                   unp[0] );
            ofxsPremult<float, 4, 1>(unp, pre, true, 3, invert);
            check( (pre[0] == INFINITY) && (pre[1] == -INFINITY) && (pre[2] == 0.25f) && (pre[3] == 0.5f),
                   invert ? "inverted (un)premult: an infinite colour comes back +-inf" : "(un)premult: an infinite colour comes back +-inf",
                   pre[0] );
        }
        // a huge colour with a tiny alpha (or 1 - alpha) = 2^-20, above FLT_EPSILON: the quotient overflows
        {
            const float tiny = 0x1p-20f;
            const float src[4] = { 1e38f, -1e38f, 0x1p-21f, invert ? 1.f - tiny : tiny };
            float unp[4];
            ofxsUnPremult<float, 4, 1>(src, unp, true, 3, invert);
            check( (unp[0] == INFINITY) && (unp[1] == -INFINITY) && (unp[2] == 0.5f),
                   invert ? "ofxsUnPremult inverted: an overflowing quotient gives +-inf" : "ofxsUnPremult: an overflowing quotient gives +-inf",
                   unp[0] );
        }
    }
    // an infinite colour with an infinite alpha: divided by FLT_MAX, still +-inf, and back
    {
        const float src[4] = { INFINITY, -INFINITY, 0.5f, INFINITY };
        float unp[4], pre[4];
        ofxsUnPremult<float, 4, 1>(src, unp, true, 3);
        ofxsPremult<float, 4, 1>(unp, pre, true, 3);
        check( (unp[0] == INFINITY) && (unp[1] == -INFINITY) && (pre[0] == INFINITY) && (pre[1] == -INFINITY) &&
               (std::abs(pre[2] - 0.5f) <= 1e-5f) && (pre[3] == FLT_MAX),
               "(un)premult, alpha = +inf: an infinite colour stays +-inf", unp[0] );
    }
}

void
checkChannels()
{
    using OFX::OfxsProcessChannels;
    const OfxsProcessChannels rgb = { true, true, true, false };
    const OfxsProcessChannels aOnly = { false, false, false, true };
    const OfxsProcessChannels none = { false, false, false, false };
    {
        const float src[4] = { 0.1f, 0.2f, 0.3f, 0.4f };
        float dst[4] = { 1.f, 2.f, 3.f, 4.f };
        OFX::ofxsCopyBackUnprocessedChannels<float, 4>(src, dst, rgb);
        check( (dst[0] == 1.f) && (dst[1] == 2.f) && (dst[2] == 3.f) && (dst[3] == 0.4f), "RGBA, RGB processed: A copied", dst[3] );
        OFX::ofxsCopyBackUnprocessedChannels<float, 4>(NULL, dst, aOnly);
        check( (dst[0] == 0.f) && (dst[1] == 0.f) && (dst[2] == 0.f) && (dst[3] == 0.4f), "no source pixel: 0", dst[0] );
    }
    {
        const unsigned char src[1] = { 7 };
        unsigned char dst[1] = { 9 };
        OFX::ofxsCopyBackUnprocessedChannels<unsigned char, 1>(src, dst, rgb);
        check(dst[0] == 7, "Alpha image, A not processed: copied", dst[0]);
        dst[0] = 9;
        OFX::ofxsCopyBackUnprocessedChannels<unsigned char, 1>(src, dst, aOnly);
        check(dst[0] == 9, "Alpha image, A processed: kept", dst[0]);
    }
    {
        const float src[2] = { 0.1f, 0.2f };
        float dst[2] = { 1.f, 2.f };
        const OfxsProcessChannels r = { true, false, false, false };
        OFX::ofxsCopyBackUnprocessedChannels<float, 2>(src, dst, r);
        check( (dst[0] == 1.f) && (dst[1] == 2.f), "XY image: processed whole, as the compile-time copy-back", dst[1] );
    }
    check(OFX::ofxsProcessChannelsNone(aOnly, 3) && !OFX::ofxsProcessChannelsNone(aOnly, 4) &&
          OFX::ofxsProcessChannelsNone(rgb, 1) && !OFX::ofxsProcessChannelsNone(none, 2) && OFX::ofxsProcessChannelsNone(none, 4),
          "ofxsProcessChannelsNone", 0.);
    check(OFX::ofxsProcessChannelsAll(rgb, 3) && !OFX::ofxsProcessChannelsAll(rgb, 4) && !OFX::ofxsProcessChannelsAll(rgb, 1) &&
          OFX::ofxsProcessChannelsAll(aOnly, 1) && OFX::ofxsProcessChannelsAll(none, 2),
          "ofxsProcessChannelsAll", 0.);
}
// The weights of the mask clamp, measured once on the reference host (Merge copy and Grade, the same weights) at
// the mask values kClampMasks, with Mix 1 and 0.5, Invert Mask and Fringe (eMaskClampWeight, #358). Fringe with
// Invert Mask is 1 - 4 m (1 - m) on the raw mask, times Mix, clamped, as measured later on 256 mask values in [0, 1]
// and masks from -1 to 3: the reference host gave 0 on the last three masks here, 1, 1.5 and 4, since they are a run
// of masks of 1 or more that touches the end of the row, where it gives 0 with Fringe and Invert Mask: a defect, not
// reproduced.
const float kClampMasks[7] = { -1.f, -0.5f, 0.f, 0.5f, 1.f, 1.5f, 4.f };
const struct { float mix; bool invert, fringe; float weight[7]; } kClampReference[] = {
    { 1.f, false, false, { 0.f, 0.f, 0.f, 0.5f, 1.f, 1.f, 1.f } },
    { 1.f, false, true, { 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f } },
    { 1.f, true, false, { 1.f, 1.f, 1.f, 0.5f, 0.f, 0.f, 0.f } },
    { 1.f, true, true, { 1.f, 1.f, 1.f, 0.f, 1.f, 1.f, 1.f } },
    { 0.5f, false, false, { 0.f, 0.f, 0.f, 0.25f, 0.5f, 0.75f, 1.f } },
    { 0.5f, false, true, { 0.f, 0.f, 0.f, 0.5f, 0.f, 0.f, 0.f } },
    { 0.5f, true, false, { 1.f, 0.75f, 0.5f, 0.25f, 0.f, 0.f, 0.f } },
    { 0.5f, true, true, { 1.f, 1.f, 0.5f, 0.f, 0.5f, 1.f, 1.f } },
};

// The masks of a later measurement on the reference host (Grade, Multiply and Merge, the same weights), with Mix -1,
// -0.5, 1 and 2, with and without Invert Mask and Fringe: a negative Mix gives 0 everywhere; Mix 1 and 2 give these.
const float kNegativeMixMasks[9] = { -1.f, -0.1f, 0.f, 0.25f, 0.5f, 0.75f, 1.f, 1.5f, 4.f };
const struct { float mix; bool invert, fringe; float weight[9]; } kMixReference[] = {
    { 1.f, false, false, { 0.f, 0.f, 0.f, 0.25f, 0.5f, 0.75f, 1.f, 1.f, 1.f } },
    { 1.f, false, true, { 0.f, 0.f, 0.f, 0.75f, 1.f, 0.75f, 0.f, 0.f, 0.f } },
    { 1.f, true, false, { 1.f, 1.f, 1.f, 0.75f, 0.5f, 0.25f, 0.f, 0.f, 0.f } },
    { 1.f, true, true, { 1.f, 1.f, 1.f, 0.25f, 0.f, 0.25f, 0.f, 0.f, 0.f } },
    { 2.f, false, false, { 0.f, 0.f, 0.f, 0.5f, 1.f, 1.f, 1.f, 1.f, 1.f } },
    { 2.f, false, true, { 0.f, 0.f, 0.f, 1.f, 1.f, 1.f, 0.f, 0.f, 0.f } },
    { 2.f, true, false, { 1.f, 1.f, 1.f, 1.f, 1.f, 0.5f, 0.f, 0.f, 0.f } },
    { 2.f, true, true, { 1.f, 1.f, 1.f, 0.5f, 0.f, 0.5f, 0.f, 0.f, 0.f } },
};

// the weight of eMaskClampNone: the raw mask value, inverted or Fringe, times Mix
float
rawWeight(float m,
          bool invert,
          bool fringe,
          float mix)
{
    return ( fringe ? OFX::ofxsMaskFringe(m, invert) : (invert ? 1.f - m : m) ) * mix;
}

// An Alpha mask image of the fake host: one row with the given samples
template <class PIX>
struct MaskRow
{
    std::vector<PIX> data;
    SxMock::Props props;
    std::unique_ptr<OFX::Image> image;

    explicit MaskRow(const std::vector<PIX>& samples)
        : data(samples)
    {
        const int w = (int)data.size();
        const char* depth = (sizeof(PIX) == 4) ? kOfxBitDepthFloat : (sizeof(PIX) == 2) ? kOfxBitDepthShort : kOfxBitDepthByte;
        SxMock::setImageProps(props, data.data(), OfxRectI{ 0, 0, w, 1 }, OfxRectI{ 0, 0, w, 1 }, kOfxImageComponentAlpha, depth,
                              kOfxImageOpaque, "mask");
        image.reset( new OFX::Image( props.handle() ) );
    }
};

// An integer mask with the clamp (8 and 16 bits): the mask levels are normalised by maxValue before Invert, Fringe,
// Mix and the clamp. The effect is maxValue and the source 0, so the output is the weight times maxValue, rounded.
template <class PIX, int maxValue>
void
checkIntegerMaskClamp(const char* depth,
                      OFX::MaskClampEnum maskClamp)
{
    const MaskRow<PIX> mask( { PIX(0), PIX(maxValue / 4 + 1), PIX(maxValue / 2 + 1), PIX(maxValue) } );
    const float tmp[4] = { (float)maxValue, (float)maxValue, (float)maxValue, (float)maxValue };
    const PIX src[4] = { 0, 0, 0, 0 };
    int differ = 0;
    for (int x = 0; x < 4; ++x) {
        const float m = mask.data[x] / (float)maxValue;
        for (const float mix : { 0.5f, 0.6f, 1.f }) {
            for (const bool invert : { false, true }) {
                for (const bool fringe : { false, true }) {
                    PIX dst[4];
                    OFX::ofxsMaskMixPix<PIX, 4, maxValue, true>(tmp, x, 0, src, true, mask.image.get(), mix, invert, dst, fringe,
                                                                maskClamp);
                    const float w = OFX::ofxsMaskClampedWeight(m, invert, fringe, mix, maskClamp);
                    const PIX expected = (w == 0.f) ? PIX(0) : (w == 1.f) ? PIX(maxValue)
                                         : OFX::ofxsClampIfInt<PIX, maxValue>(OFX::ofxsMixValue(tmp[0], 0.f, w), 0, maxValue);
                    differ += (dst[0] != expected);
                }
            }
        }
    }
    check(differ == 0, depth, differ);
}

void
checkMaskClamp()
{
    const OFX::MaskClampEnum kWeight = OFX::MaskClampEnum::eMaskClampWeight;
    SxMock::install();
    const MaskRow<float> maskRow( std::vector<float>(kClampMasks, kClampMasks + 7) );
    const OFX::Image& mask = *maskRow.image;

    // the effect is 1 and the source 0: the output is the weight
    const float tmp[4] = { 1.f, 1.f, 1.f, 1.f };
    const float src[4] = { 0.f, 0.f, 0.f, 0.f };
    for (const auto& r : kClampReference) {
        for (int x = 0; x < 7; ++x) {
            const float m = kClampMasks[x];
            check(closeTo(OFX::ofxsMaskClampedWeight(m, r.invert, r.fringe, r.mix, kWeight), r.weight[x]),
                  "ofxsMaskClampedWeight: the reference host's weight", m);
            float dst[4];
            OFX::ofxsMaskMixPix<float, 4, 1, true>(tmp, x, 0, src, true, &mask, r.mix, r.invert, dst, r.fringe, kWeight);
            check(closeTo(dst[0], r.weight[x]), "ofxsMaskMixPix with eMaskClampWeight: the reference host's weight", m);
            // the default: the raw weight, bit for bit (with Mix 0.5, a mask of 4 gives 2)
            OFX::ofxsMaskMixPix<float, 4, 1, true>(tmp, x, 0, src, true, &mask, r.mix, r.invert, dst, r.fringe);
            check(sameBits(dst[0], rawWeight(m, r.invert, r.fringe, r.mix)), "ofxsMaskMixPix by default: the raw weight", m);
        }
    }
    // ofxsMaskMix and ofxsPremultMaskMixPix pass it on (no source image or pixel: the output is the weight), and
    // there is no mask pixel outside the image (a mask of 0, inverted: Mix)
    {
        float dst[4];
        OFX::ofxsMaskMix<float, 4, 1, true>(tmp, 6, 0, NULL, true, &mask, 0.5f, false, dst, false, kWeight);
        check(dst[0] == 1.f, "ofxsMaskMix with eMaskClampWeight: a mask of 4 with Mix 0.5 gives 1", dst[0]);
        OFX::ofxsPremultMaskMixPix<float, 4, 1, true>(tmp, false, 3, false, 6, 0, NULL, true, &mask, 0.5f, false, dst, false,
                                                     kWeight);
        check(dst[0] == 1.f, "ofxsPremultMaskMixPix with eMaskClampWeight: a mask of 4 with Mix 0.5 gives 1", dst[0]);
        OFX::ofxsMaskMixPix<float, 4, 1, true>(tmp, 9, 0, src, true, &mask, 0.5f, true, dst, false, kWeight);
        check(dst[0] == 0.5f, "ofxsMaskMixPix with eMaskClampWeight: no mask pixel is a mask of 0", dst[0]);
        // the default of ofxsPremultMaskMixPix (with premultInvert and maskFringe) is eMaskClampNone: the raw weight
        OFX::ofxsPremultMaskMixPix<float, 4, 1, true>(tmp, false, 3, false, 6, 0, NULL, true, &mask, 0.5f, false, dst, false);
        check(sameBits(dst[0], 2.f), "ofxsPremultMaskMixPix by default: the raw weight (a mask of 4 with Mix 0.5 gives 2)", dst[0]);
        // and that of ofxsMaskMix (released plug-ins call it without the flag)
        OFX::ofxsMaskMix<float, 4, 1, true>(tmp, 6, 0, NULL, true, &mask, 0.5f, false, dst, false);
        check(sameBits(dst[0], 2.f), "ofxsMaskMix by default: the raw weight (a mask of 4 with Mix 0.5 gives 2)", dst[0]);
    }
    // a non-finite float mask with the clamp, as without it: NaN is a mask of 0 (with Invert Mask, the effect fully),
    // +-inf is +-FLT_MAX (with Invert Mask, 0 and 1)
    {
        const MaskRow<float> nonFinite( { NAN, INFINITY, -INFINITY } );
        const float expected[3] = { 1.f, 0.f, 1.f };
        for (int x = 0; x < 3; ++x) {
            float dst[4];
            OFX::ofxsMaskMixPix<float, 4, 1, true>(tmp, x, 0, src, true, nonFinite.image.get(), 1.f, true, dst, false, kWeight);
            check(dst[0] == expected[x], "ofxsMaskMixPix with eMaskClampWeight and Invert Mask: a NaN mask is 0, +-inf is +-FLT_MAX",
                  nonFinite.data[x]);
        }
    }
    checkIntegerMaskClamp<unsigned short, 65535>("ofxsMaskMixPix with eMaskClampWeight: a 16-bit mask, normalised", kWeight);
    checkIntegerMaskClamp<unsigned char, 255>("ofxsMaskMixPix with eMaskClampWeight: an 8-bit mask, normalised", kWeight);
    // a mask in [-1, 2] and a Mix in [0, 1]: the weights of eMaskClampNone clamped to [0, 1], bit for bit, without
    // Fringe and with Fringe on a mask in [0, 1] (so unchanged for a mask in [0, 1]); with Fringe outside [0, 1],
    // clamp(Fringe on the raw mask x Mix), within a few ulp (computed here in double)
    int differ = 0;
    int differRaw = 0;
    for (int i = -64; i <= 128; ++i) {
        const float m = i / 64.f;
        for (const float mix : { 0.f, 0.25f, 0.6f, 1.f }) {
            for (const bool invert : { false, true }) {
                for (const bool fringe : { false, true }) {
                    const float raw = rawWeight(m, invert, fringe, mix);
                    const float w = OFX::ofxsMaskClampedWeight(m, invert, fringe, mix, kWeight);
                    if ( !fringe || ( (m >= 0.f) && (m <= 1.f) ) ) {
                        differ += !sameBits(w, (std::max)( 0.f, (std::min)(raw, 1.f) ));
                    } else {
                        const double f = 4. * m * (1. - m);
                        const double expected = (std::max)( 0., (std::min)( (invert ? 1. - f : f) * mix, 1. ) );
                        differRaw += !(std::abs(w - expected) <= 4e-7);
                    }
                    differ += !sameBits(OFX::ofxsMaskClampedWeight(m, invert, fringe, mix, OFX::MaskClampEnum::eMaskClampNone), raw);
                }
            }
        }
    }
    check(differ == 0, "ofxsMaskClampedWeight: the weight of eMaskClampNone (raw, and clamped to [0, 1])", differ);
    check(differRaw == 0, "ofxsMaskClampedWeight with Fringe outside [0, 1]: clamp(Fringe on the raw mask x Mix)", differRaw);
    // with Fringe, Invert Mask and Mix 0.5, outside [0, 1] (where the clamped Fringe gave 0.5): Fringe on the raw mask,
    // then Invert Mask, as the reference host computes it; and Fringe with Mix 1, or without Invert Mask, as before
    const struct { float m, weight; } rawFringe[] = {
        { -0.1f, 0.72f }, { 1.001f, 0.502002f }, { 1.5f, 1.f }, { 2.f, 1.f }, { 3.f, 1.f }, { -1.f, 1.f },
    };
    for (const auto& r : rawFringe) {
        check(std::abs(OFX::ofxsMaskClampedWeight(r.m, true, true, 0.5f, kWeight) - r.weight) <= 1e-6,
              "ofxsMaskClampedWeight: Fringe, then Invert Mask, on the raw mask, with Mix 0.5", r.m);
        check(OFX::ofxsMaskClampedWeight(r.m, true, true, 1.f, kWeight) == 1.f, "ofxsMaskClampedWeight: Fringe, Invert Mask, Mix 1", r.m);
        check(OFX::ofxsMaskClampedWeight(r.m, false, true, 0.5f, kWeight) == 0.f, "ofxsMaskClampedWeight: Fringe outside [0, 1]", r.m);
        // eMaskClampNone and eMaskClampMask keep Fringe on the mask clamped to [0, 1] (ofxsMaskFringe): 1 x Mix
        check(OFX::ofxsMaskClampedWeight(r.m, true, true, 0.5f, OFX::MaskClampEnum::eMaskClampNone) == 0.5f,
              "ofxsMaskClampedWeight with eMaskClampNone: Fringe on the clamped mask", r.m);
        check(OFX::ofxsMaskClampedWeight(r.m, true, true, 0.5f, OFX::MaskClampEnum::eMaskClampMask) == 0.5f,
              "ofxsMaskClampedWeight with eMaskClampMask: Fringe on the clamped mask", r.m);
    }
    check(OFX::ofxsMaskFringeUnclamped(1.5f, false) == -3.f && OFX::ofxsMaskFringeUnclamped(1.5f, true) == 4.f &&
          OFX::ofxsMaskFringeUnclamped(0.25f, false) == OFX::ofxsMaskFringe(0.25f, false),
          "ofxsMaskFringeUnclamped: 4 m (1 - m) on the raw mask, and its complement", 1.5);
    // a NaN Mix or mask gives 0, with and without Fringe and Invert Mask
    check(OFX::ofxsMaskClampedWeight(0.5f, true, true, NAN, kWeight) == 0.f, "ofxsMaskClampedWeight: a NaN Mix gives 0", 0.);
    for (const bool invert : { false, true }) {
        for (const bool fringe : { false, true }) {
            check(OFX::ofxsMaskClampedWeight(NAN, invert, fringe, 0.5f, kWeight) == 0.f, "ofxsMaskClampedWeight: a NaN mask gives 0",
                  2 * invert + fringe);
        }
    }
    // a negative Mix (eMixClampNone) gives 0 for every mask, with and without Fringe and Invert Mask, as measured on
    // the reference host (Grade, Multiply and Merge, Mix -0.5 and -1): not the raw 4 m (1 - m) times Mix, clamped
    // (24 at m = 4 and Mix -0.5, 1 at m = -1 and Mix -1), nor 1 - m times Mix (2 at m = 4 and Mix -1)
    int nonZero = 0;
    for (const float m : kNegativeMixMasks) {
        for (const float mix : { -0.5f, -1.f }) {
            for (const bool invert : { false, true }) {
                for (const bool fringe : { false, true }) {
                    nonZero += (OFX::ofxsMaskClampedWeight(m, invert, fringe, mix, kWeight) != 0.f);
                }
            }
        }
    }
    check(nonZero == 0, "ofxsMaskClampedWeight: a negative Mix gives 0", nonZero);
    check(OFX::ofxsMaskClampedWeight(-1.f, false, true, -1.f, kWeight) == 0.f,
          "ofxsMaskClampedWeight: Fringe, a mask of -1 and Mix -1 give 0 (not the clamped product 1)", -1.);
    // and Mix 1 and 2, measured on the same masks: clamp(v x Mix), Fringe on the raw mask (but the reference host's 0
    // with Fringe and Invert Mask on the masks 1, 1.5 and 4, a run at the end of its row, not reproduced)
    for (const auto& r : kMixReference) {
        for (int x = 0; x < 9; ++x) {
            if (r.invert && r.fringe && kNegativeMixMasks[x] >= 1.f) {
                continue;
            }
            check(closeTo(OFX::ofxsMaskClampedWeight(kNegativeMixMasks[x], r.invert, r.fringe, r.mix, kWeight), r.weight[x]),
                  "ofxsMaskClampedWeight: the reference host's weight with Mix 1 and 2", kNegativeMixMasks[x]);
        }
    }
}

// eMaskClampMask: the mask, after Invert Mask and Fringe, is clamped to [0, 1] before Mix multiplies it, as
// openfx-misc's Dissolve measures it with a mask in [-0.5, 1.5] and Which (its Mix) 0.6: clamp(m) x 0.6, so a mask of
// 1.5 gives 0.6, where eMaskClampWeight gives clamp(1.5 x 0.6) = 0.9, and a negative mask gives 0. With Invert Mask,
// measured on the same masks, the weight is clamp(1 - m) x 0.6 (0.6 at a mask of 0, where the weight inverted after
// Mix, 1 - clamp(m) x 0.6, would give 1): Invert Mask applies to the raw mask, as with eMaskClampWeight, and since
// clamp(1 - m) = 1 - clamp(m), the clamp may come before or after it. Fringe was not measured.
const float kClampMaskMix = 0.6f;
const float kClampMaskWeight[7] = { 0.f, 0.f, 0.f, 0.3f, 0.6f, 0.6f, 0.6f }; // clamp(m) x 0.6
const float kClampMaskInvert[7] = { 0.6f, 0.6f, 0.6f, 0.3f, 0.f, 0.f, 0.f }; // clamp(1 - m) x 0.6
const float kClampMaskFringe[7] = { 0.f, 0.f, 0.f, 0.6f, 0.f, 0.f, 0.f }; // 4 c (1 - c) x 0.6
const float kClampMaskFringeInvert[7] = { 0.6f, 0.6f, 0.6f, 0.f, 0.6f, 0.6f, 0.6f }; // (1 - 4 c (1 - c)) x 0.6

void
checkMaskClampMask()
{
    using OFX::MaskClampEnum;
    using OFX::MixClampEnum;
    const MaskClampEnum kMask = MaskClampEnum::eMaskClampMask;
    const MaskClampEnum kWeight = MaskClampEnum::eMaskClampWeight;
    SxMock::install();
    const MaskRow<float> maskRow( std::vector<float>(kClampMasks, kClampMasks + 7) );
    const OFX::Image& mask = *maskRow.image;
    const float tmp[4] = { 1.f, 1.f, 1.f, 1.f };
    const float src[4] = { 0.f, 0.f, 0.f, 0.f };
    const struct { bool invert, fringe; const float* weight; } cases[] = {
        { false, false, kClampMaskWeight }, { true, false, kClampMaskInvert },
        { false, true, kClampMaskFringe }, { true, true, kClampMaskFringeInvert },
    };
    for (const auto& c : cases) {
        for (int x = 0; x < 7; ++x) {
            const float m = kClampMasks[x];
            check(closeTo(OFX::ofxsMaskClampedWeight(m, c.invert, c.fringe, kClampMaskMix, kMask), c.weight[x]),
                  "ofxsMaskClampedWeight with eMaskClampMask: clamp(mask) x Mix", m);
            float dst[4];
            OFX::ofxsMaskMixPix<float, 4, 1, true>(tmp, x, 0, src, true, &mask, kClampMaskMix, c.invert, dst, c.fringe, kMask);
            check(closeTo(dst[0], c.weight[x]), "ofxsMaskMixPix with eMaskClampMask: clamp(mask) x Mix", m);
        }
    }
    // a NaN mask passed straight to ofxsMaskClampedWeight is 0, with and without Invert Mask (ofxsMaskMixPix reads a
    // NaN mask sample as 0 before)
    check(OFX::ofxsMaskClampedWeight(NAN, false, false, 0.6f, kMask) == 0.f, "eMaskClampMask: a NaN mask gives 0", 0.6);
    check(OFX::ofxsMaskClampedWeight(NAN, true, false, 0.6f, kMask) == 0.f, "eMaskClampMask: a NaN mask gives 0 (Invert Mask)", 0.6);
    // the case that tells the two clamps apart: a mask of 1.5 with Mix 0.6
    check(OFX::ofxsMaskClampedWeight(1.5f, false, false, 0.6f, kMask) == 0.6f,
          "eMaskClampMask: a mask of 1.5 with Mix 0.6 is 0.6", 1.5);
    check(closeTo(OFX::ofxsMaskClampedWeight(1.5f, false, false, 0.6f, kWeight), 0.9),
          "eMaskClampWeight: a mask of 1.5 with Mix 0.6 is 0.9", 1.5);
    // for a mask in [0, 1], and with Fringe without Invert Mask for every mask (0 outside [0, 1], where
    // eMaskClampWeight's Fringe on the raw mask is negative), it is the weight of eMaskClampWeight, bit for bit, for
    // a Mix in [0, 1] (with Fringe and Invert Mask outside [0, 1], eMaskClampWeight's raw 1 - 4 m (1 - m) is above 1,
    // and its weight above Mix); for a Mix above 1 with eMixClampWeight (which
    // clamps the weight again) for every mask and Mix; and so are the 8-bit and 16-bit masks, normalised to [0, 1]
    int differ = 0;
    for (int i = -64; i <= 128; ++i) {
        const float m = i / 64.f;
        for (const float mix : { 0.f, 0.25f, 0.6f, 1.f }) {
            for (const bool invert : { false, true }) {
                for (const bool fringe : { false, true }) {
                    if ( (fringe && !invert) || ( (m >= 0.f) && (m <= 1.f) ) ) {
                        differ += !sameBits(OFX::ofxsMaskClampedWeight(m, invert, fringe, mix, kMask),
                                            OFX::ofxsMaskClampedWeight(m, invert, fringe, mix, kWeight));
                    }
                }
            }
        }
    }
    check(differ == 0, "eMaskClampMask: the weight of eMaskClampWeight for a mask in [0, 1], or with Fringe alone", differ);
    differ = 0;
    const MaskRow<float> wide( { -1.f, -0.25f, 0.f, 0.25f, 0.5f, 1.f, 1.5f, 4.f } );
    for (int x = 0; x < 8; ++x) {
        for (const float mix : { 1.5f, 2.f, 11.f, INFINITY }) {
            for (const bool invert : { false, true }) {
                for (const bool fringe : { false, true }) {
                    differ += !sameBits(OFX::ofxsMaskMixWeight<float, 1>(x, 0, true, wide.image.get(), mix, invert, fringe, kMask,
                                                                          MixClampEnum::eMixClampWeight),
                                        OFX::ofxsMaskMixWeight<float, 1>(x, 0, true, wide.image.get(), mix, invert, fringe, kWeight,
                                                                          MixClampEnum::eMixClampWeight));
                }
            }
        }
    }
    check(differ == 0, "eMaskClampMask: the weight of eMaskClampWeight for a Mix above 1 with eMixClampWeight", differ);
    checkIntegerMaskClamp<unsigned short, 65535>("ofxsMaskMixPix with eMaskClampMask: a 16-bit mask, normalised", kMask);
    checkIntegerMaskClamp<unsigned char, 255>("ofxsMaskMixPix with eMaskClampMask: an 8-bit mask, normalised", kMask);
    // a Mix outside [0, 1] (mask 1.5, index 5; mask 0.5, index 3): eMixClamp makes Mix 2 a Mix of 1, so the weight is
    // clamp(mask); eMixClampNone lets Mix extrapolate as without a mask (Mix 2 gives 2, Mix -0.5 gives -0.25), and a
    // NaN Mix gives black, as without a mask (eMaskClampWeight gives the source)
    check(OFX::ofxsMaskMixWeight<float, 1>(5, 0, true, &mask, 2.f, false, false, kMask) == 1.f,
          "eMaskClampMask with eMixClamp: a mask of 1.5 with Mix 2 is 1", 2.);
    check(OFX::ofxsMaskMixWeight<float, 1>(5, 0, true, &mask, 2.f, false, false, kMask, MixClampEnum::eMixClampNone) == 2.f,
          "eMaskClampMask with eMixClampNone: a mask of 1.5 with Mix 2 is 2", 2.);
    check(OFX::ofxsMaskMixWeight<float, 1>(3, 0, true, &mask, -0.5f, false, false, kMask, MixClampEnum::eMixClampNone) == -0.25f,
          "eMaskClampMask with eMixClampNone: a mask of 0.5 with Mix -0.5 is -0.25", -0.5);
    {
        const float srcHalf[4] = { 0.5f, 0.5f, 0.5f, 0.5f };
        float dst[4];
        OFX::ofxsMaskMixPix<float, 4, 1, true>(tmp, 3, 0, srcHalf, true, &mask, NAN, false, dst, false, kMask, MixClampEnum::eMixClampNone);
        check(dst[0] == 0.f, "eMaskClampMask with eMixClampNone: a NaN Mix gives black", dst[0]);
        OFX::ofxsMaskMixPix<float, 4, 1, true>(tmp, 3, 0, srcHalf, true, &mask, NAN, false, dst, false, kWeight, MixClampEnum::eMixClampNone);
        check(dst[0] == 0.5f, "eMaskClampWeight with eMixClampNone: a NaN Mix gives the source", dst[0]);
    }
}

// ofxsMaskClampFromMajor at the boundaries of a first major version 3, also as a constant expression
static_assert(OFX::ofxsMaskClampFromMajor(3, 3) == OFX::MaskClampEnum::eMaskClampWeight, "the first major version clamps");
static_assert(OFX::ofxsMaskClampFromMajor(2, 3) == OFX::MaskClampEnum::eMaskClampNone, "the major version before doesn't");
// ofxsMixClampFromMajor, the same way
static_assert(OFX::ofxsMixClampFromMajor(3, 3) == OFX::MixClampEnum::eMixClampWeight, "the first major version weights Mix");
static_assert(OFX::ofxsMixClampFromMajor(4, 3) == OFX::MixClampEnum::eMixClampWeight, "and the next ones");
static_assert(OFX::ofxsMixClampFromMajor(2, 3) == OFX::MixClampEnum::eMixClamp, "the major version before clamps Mix");

void
checkMaskClampFromMajor()
{
    struct
    {
        unsigned int major;
        unsigned int firstClampedMajor;
        bool clamps;
    } const cases[] = {
        { 3, 3, true }, // the first major version with the clamp
        { 4, 3, true }, // a later one
        { 2, 3, false }, // the one before
        { 0, 3, false },
        { 1, 1, true },
        { 0, 1, false },
        { 0, 0, true }, // every version clamps
    };
    for (const auto& c : cases) {
        const bool clamps = (OFX::ofxsMaskClampFromMajor(c.major, c.firstClampedMajor) == OFX::MaskClampEnum::eMaskClampWeight);
        char what[96];
        std::snprintf(what, sizeof(what), "ofxsMaskClampFromMajor(%u, %u) clamps %d", c.major, c.firstClampedMajor, (int)c.clamps);
        check(clamps == c.clamps, what, (double)clamps);
    }
}

// The Mix clamp (MixClampEnum): ofxsMixClamped, and the mixing functions, which clamp Mix to [0, 1] by default and
// take the other clamps; a Mix in [0, 1] gives the same result with every clamp, bit for bit. The Mix param has no hard
// range: Mix -10 and 11 extrapolate with eMixClampNone, and with eMixClampWeight on a mask Mix 11 multiplies the mask
// value before the weight is clamped to [0, 1].
void
checkMixClamp()
{
    using OFX::MixClampEnum;
    const struct { float mix, clamped; } values[] = {
        { -10.f, 0.f }, { -1.f, 0.f }, { -0.5f, 0.f }, { 0.f, 0.f }, { 0.25f, 0.25f }, { 1.f, 1.f }, { 1.5f, 1.f },
        { 2.f, 1.f }, { 11.f, 1.f },
    };
    for (const auto& v : values) {
        check(OFX::ofxsMixClamped(v.mix, MixClampEnum::eMixClamp) == v.clamped, "ofxsMixClamped: eMixClamp is [0, 1]", v.mix);
        check(OFX::ofxsMixClamped(v.mix, MixClampEnum::eMixClampWeight) == v.clamped, "ofxsMixClamped: eMixClampWeight is [0, 1]", v.mix);
        check(OFX::ofxsMixClamped(v.mix, MixClampEnum::eMixClampNone) == v.mix, "ofxsMixClamped: eMixClampNone is unchanged", v.mix);
    }
    check(OFX::ofxsMixClamped(NAN, MixClampEnum::eMixClamp) == 0.f, "ofxsMixClamped: NaN gives 0 with eMixClamp", 0.);
    check(OFX::ofxsMixClamped(NAN, MixClampEnum::eMixClampWeight) == 0.f, "ofxsMixClamped: NaN gives 0 with eMixClampWeight", 0.);
    check(std::isnan( OFX::ofxsMixClamped(NAN, MixClampEnum::eMixClampNone) ), "ofxsMixClamped: NaN stays NaN with eMixClampNone", 0.);

    // the effect (tmp) is 1 and the source 0.5: the result is 0.5 + 0.5 mix with the clamped mix
    const float tmp[4] = { 1.f, 1.f, 1.f, 1.f };
    const float src[4] = { 0.5f, 0.5f, 0.5f, 0.5f };
    for (const auto& v : values) {
        float dst[4];
        OFX::ofxsMixPix<float, 4, 1>(tmp, src, v.mix, dst);
        check(closeTo(dst[0], 0.5 + 0.5 * v.clamped), "ofxsMixPix: Mix clamped to [0, 1] by default", v.mix);
        OFX::ofxsMixPix<float, 4, 1>(tmp, src, v.mix, dst, MixClampEnum::eMixClampNone);
        check(closeTo(dst[0], 0.5 + 0.5 * v.mix), "ofxsMixPix with eMixClampNone: extrapolated", v.mix);
        // unmasked and masked without a mask image
        OFX::ofxsMaskMixPix<float, 4, 1, false>(tmp, 0, 0, src, false, NULL, v.mix, false, dst);
        check(closeTo(dst[0], 0.5 + 0.5 * v.clamped), "ofxsMaskMixPix unmasked: Mix clamped by default", v.mix);
        OFX::ofxsMaskMixPix<float, 4, 1, true>(tmp, 0, 0, src, false, NULL, v.mix, false, dst, false,
                                                 OFX::MaskClampEnum::eMaskClampNone, MixClampEnum::eMixClampWeight);
        check(closeTo(dst[0], 0.5 + 0.5 * v.clamped), "ofxsMaskMixPix with eMixClampWeight and no mask applied: Mix clamped", v.mix);
        OFX::ofxsMaskMix<float, 4, 1, true>(tmp, 0, 0, NULL, false, NULL, v.mix, false, dst, false,
                                              OFX::MaskClampEnum::eMaskClampNone, MixClampEnum::eMixClampNone);
        check(closeTo(dst[0], v.mix), "ofxsMaskMix with eMixClampNone and no source: tmp times Mix", v.mix);
        if ( (v.mix >= 0.f) && (v.mix <= 1.f) ) {
            float none[4];
            OFX::ofxsMixPix<float, 4, 1>(tmp, src, v.mix, dst);
            OFX::ofxsMixPix<float, 4, 1>(tmp, src, v.mix, none, MixClampEnum::eMixClampNone);
            check(sameBits(dst[0], none[0]), "ofxsMixPix: a Mix in [0, 1] is unchanged by the clamp", v.mix);
        }
    }

    // with a mask (the effect is 1 and the source 0: the output is the weight): eMixClamp clamps Mix, then multiplies
    // the mask value; with eMixClampWeight, a Mix below 0 is 0, a Mix above 1 multiplies the mask value and the weight
    // is clamped to [0, 1], with either mask clamp; a Mix in [0, 1] gives the weight of eMixClampNone, bit for bit, with
    // both (also for a mask outside [0, 1], without the mask clamp). The suites are installed (checkMaskClamp runs
    // first).
    const MaskRow<float> maskRow( { 0.f, 0.0625f, 0.25f, 0.5f, 1.f, 2.f, -1.f } );
    const float zero[4] = { 0.f, 0.f, 0.f, 0.f };
    for (int x = 0; x < 7; ++x) {
        const float m = maskRow.data[x];
        for (const auto& v : values) {
            float dst[4], weight[4], none[4];
            OFX::ofxsMaskMixPix<float, 4, 1, true>(tmp, x, 0, zero, true, maskRow.image.get(), v.mix, false, dst);
            OFX::ofxsMaskMixPix<float, 4, 1, true>(tmp, x, 0, zero, true, maskRow.image.get(), v.mix, false, weight, false,
                                                     OFX::MaskClampEnum::eMaskClampNone, MixClampEnum::eMixClampWeight);
            OFX::ofxsMaskMixPix<float, 4, 1, true>(tmp, x, 0, zero, true, maskRow.image.get(), v.mix, false, none, false,
                                                     OFX::MaskClampEnum::eMaskClampNone, MixClampEnum::eMixClampNone);
            check(closeTo(dst[0], m * v.clamped), "ofxsMaskMixPix with a mask: eMixClamp clamps Mix", m);
            check(closeTo(none[0], m * v.mix), "ofxsMaskMixPix with a mask: eMixClampNone extrapolates", m);
            if (v.mix <= 1.f) {
                const float expected = (v.mix < 0.f) ? 0.f : none[0];
                check(sameBits(dst[0], expected), "ofxsMaskMixPix with a mask: eMixClamp, a Mix in [0, 1] is unchanged", m);
                check(sameBits(weight[0], expected), "ofxsMaskMixPix with a mask: eMixClampWeight, a Mix in [0, 1] is unchanged", m);
            } else {
                const float w = (std::max)( 0.f, (std::min)(m * v.mix, 1.f) );
                check(closeTo(weight[0], w), "ofxsMaskMixPix with a mask: eMixClampWeight above 1, Mix times the mask, clamped", m);
                OFX::ofxsMaskMixPix<float, 4, 1, true>(tmp, x, 0, zero, true, maskRow.image.get(), v.mix, false, weight, false,
                                                         OFX::MaskClampEnum::eMaskClampWeight, MixClampEnum::eMixClampWeight);
                check(closeTo(weight[0], w), "ofxsMaskMixPix with a mask and eMaskClampWeight: eMixClampWeight above 1", m);
            }
        }
    }

    // with a mask and eMaskClampWeight, eMixClamp clamps Mix before it multiplies the mask, then the weight is clamped to
    // [0, 1]: a mask of 0.75 and Mix 2 give the weight 0.75 with eMixClamp (Mix 1), and 1 with eMixClampWeight and
    // eMixClampNone (1.5, clamped); the effect is 1 and the source 0, so the output is the weight
    const MaskRow<float> mask( { 0.75f } );
    const float black[4] = { 0.f, 0.f, 0.f, 0.f };
    const struct { MixClampEnum clamp; float weight; } weights[] = {
        { MixClampEnum::eMixClamp, 0.75f }, { MixClampEnum::eMixClampWeight, 1.f }, { MixClampEnum::eMixClampNone, 1.f },
    };
    for (const auto& w : weights) {
        float dst[4];
        OFX::ofxsMaskMixPix<float, 4, 1, true>(tmp, 0, 0, black, true, mask.image.get(), 2.f, false, dst, false,
                                                 OFX::MaskClampEnum::eMaskClampWeight, w.clamp);
        check(dst[0] == w.weight, "ofxsMaskMixPix with a mask and eMaskClampWeight: the clamped Mix times the mask, clamped",
              (double)w.clamp);
    }

    // eMixClampWeight clamps the weight only where a mask may apply (masked): unmasked, Mix 2 is Mix 1, not extrapolated
    {
        float dst[4];
        OFX::ofxsMaskMixPix<float, 4, 1, false>(tmp, 0, 0, src, false, NULL, 2.f, false, dst, false,
                                                  OFX::MaskClampEnum::eMaskClampNone, MixClampEnum::eMixClampWeight);
        check(dst[0] == 1.f, "ofxsMaskMixPix unmasked with eMixClampWeight: Mix 2 gives the effect", 2.);
    }

    // a NaN Mix with eMixClampNone gives black, except on a mask with eMaskClampWeight, whose weight is 0 (the source);
    // with eMixClampWeight, it is 0 also on a mask (the source)
    {
        float dst[4];
        OFX::ofxsMixPix<float, 4, 1>(tmp, src, NAN, dst, MixClampEnum::eMixClampNone);
        check(dst[0] == 0.f, "ofxsMixPix with eMixClampNone: a NaN Mix gives black", 0.);
        OFX::ofxsMaskMixPix<float, 4, 1, true>(tmp, 0, 0, src, true, mask.image.get(), NAN, false, dst, false,
                                                 OFX::MaskClampEnum::eMaskClampWeight, MixClampEnum::eMixClampNone);
        check(dst[0] == src[0], "ofxsMaskMixPix with eMaskClampWeight and eMixClampNone: a NaN Mix gives the source", 0.);
        OFX::ofxsMaskMixPix<float, 4, 1, true>(tmp, 0, 0, src, true, mask.image.get(), NAN, false, dst, false,
                                                 OFX::MaskClampEnum::eMaskClampNone, MixClampEnum::eMixClampWeight);
        check(dst[0] == src[0], "ofxsMaskMixPix on a mask with eMixClampWeight: a NaN Mix gives the source", 0.);
    }

    // the premult wrappers pass the clamp on (without premult, the effect is unpPix): Mix 2 extrapolates with
    // eMixClampNone, to 0.5 + 0.5 * 2
    {
        float dst[4];
        OFX::ofxsPremultMixPix<float, 4, 1>(tmp, false, 3, src, 2.f, dst, false, MixClampEnum::eMixClampNone);
        check(closeTo(dst[0], 1.5), "ofxsPremultMixPix with eMixClampNone: extrapolated", 2.);
        OFX::ofxsPremultMaskMixPix<float, 4, 1, true>(tmp, false, 3, false, 0, 0, src, false, NULL, 2.f, false, dst, false,
                                                        OFX::MaskClampEnum::eMaskClampNone, MixClampEnum::eMixClampNone);
        check(closeTo(dst[0], 1.5), "ofxsPremultMaskMixPix with eMixClampNone: extrapolated", 2.);
    }
}

// ofxsMaskMixWeight is the weight that ofxsMaskMixPix applies (#405), bit for bit, at every pixel of the mask row and
// at x = mask width, where there is no mask pixel, also with no mask image, with and without a mask, Invert Mask and
// Fringe, for every Mix (negative, above 1, NaN, +-inf) and every mask and Mix clamp. The effect is the maximum and
// the source 0, so that the float output is the weight where it is finite and not 0 (0 elsewhere: the source, or a
// NaN mix), and the 8-bit and 16-bit outputs are the weight times maxValue, rounded. Returns the number of
// combinations that differ, and adds the number tried to *combinations.
template <class PIX, int maxValue>
int
maskMixWeightDifferences(const std::vector<PIX>& samples,
                         int* combinations)
{
    using OFX::MaskClampEnum;
    using OFX::MixClampEnum;
    const MaskRow<PIX> mask(samples);
    const int width = (int)samples.size();
    const float mixes[] = { -1.f, -0.f, 0.f, 0.25f, 0.5f, 1.f, 1.5f, 2.f, 11.f, NAN, INFINITY, -INFINITY };
    const MaskClampEnum maskClamps[] = { MaskClampEnum::eMaskClampNone, MaskClampEnum::eMaskClampWeight, MaskClampEnum::eMaskClampMask };
    const MixClampEnum mixClamps[] = { MixClampEnum::eMixClamp, MixClampEnum::eMixClampWeight, MixClampEnum::eMixClampNone };
    const float tmp[4] = { (float)maxValue, (float)maxValue, (float)maxValue, (float)maxValue };
    const PIX src[4] = { 0, 0, 0, 0 };
    int differ = 0;
    for (const OFX::Image* img : { (const OFX::Image*)mask.image.get(), (const OFX::Image*)NULL }) {
        for (int x = 0; x <= width; ++x) {
            for (const bool domask : { false, true }) {
                for (const bool invert : { false, true }) {
                    for (const bool fringe : { false, true }) {
                        for (const float mix : mixes) {
                            for (const MaskClampEnum maskClamp : maskClamps) {
                                for (const MixClampEnum mixClamp : mixClamps) {
                                    const float w = OFX::ofxsMaskMixWeight<PIX, maxValue>(x, 0, domask, img, mix, invert, fringe,
                                                                                          maskClamp, mixClamp);
                                    PIX dst[4];
                                    OFX::ofxsMaskMixPix<PIX, 4, maxValue, true>(tmp, x, 0, src, domask, img, mix, invert, dst,
                                                                                fringe, maskClamp, mixClamp);
                                    bool same;
                                    if (maxValue == 1) {
                                        same = sameBits( (float)dst[0], ( std::isfinite(w) && (w != 0.f) ) ? w : 0.f );
                                    } else {
                                        const PIX expected = (w == 0.f) ? PIX(0) : (w == 1.f) ? PIX(maxValue)
                                                             : OFX::ofxsClampIfInt<PIX, maxValue>(OFX::ofxsMixValue(tmp[0], 0.f, w), 0, maxValue);
                                        same = (dst[0] == expected);
                                    }
                                    differ += !same;
                                    ++*combinations;
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    return differ;
}

void
checkMaskMixWeight()
{
    using OFX::MaskClampEnum;
    using OFX::MixClampEnum;
    using OFX::ofxsMaskMixWeight;
    SxMock::install();
    int combinations = 0;
    // float: also masks outside [0, 1], NaN and +-inf (+-FLT_MAX), FLT_MAX (overflowing with Mix 2 and eMixClampNone)
    int differ = maskMixWeightDifferences<float, 1>( { -1.f, -0.25f, 0.f, 0.25f, 0.5f, 0.75f, 1.f, 1.5f, 4.f, NAN, INFINITY,
                                                       -INFINITY, FLT_MAX, -FLT_MAX }, &combinations );
    check(differ == 0, "ofxsMaskMixWeight: the weight of ofxsMaskMixPix, float", differ);
    differ = maskMixWeightDifferences<unsigned char, 255>( { 0, 1, 64, 127, 128, 191, 255 }, &combinations );
    check(differ == 0, "ofxsMaskMixWeight: the weight of ofxsMaskMixPix, 8-bit", differ);
    differ = maskMixWeightDifferences<unsigned short, 65535>( { 0, 1, 16385, 32768, 49151, 65535 }, &combinations );
    check(differ == 0, "ofxsMaskMixWeight: the weight of ofxsMaskMixPix, 16-bit", differ);
    std::printf("ofxsMaskMixWeight: %d combinations compared with ofxsMaskMixPix\n", combinations);

    // a few weights by value: without a mask, Mix clamped as mixClamp says (eMixClampWeight too); a mask of 0.25 with
    // Mix 2 and eMixClampWeight gives 0.5; no mask pixel is a mask of 0 (with Invert Mask, Mix; with Fringe, that of
    // ofxsMaskFringe); a NaN mask is 0 and +-inf is +-FLT_MAX, also with eMaskClampNone
    const MaskRow<float> mask( { 0.25f, NAN, INFINITY, 4.f } );
    const OFX::Image* img = mask.image.get();
    check(ofxsMaskMixWeight<float, 1>(0, 0, false, NULL, 2.f, false) == 1.f, "ofxsMaskMixWeight: no mask, Mix 2 is 1", 2.);
    check(ofxsMaskMixWeight<float, 1>(0, 0, false, NULL, 2.f, false, false, MaskClampEnum::eMaskClampNone,
                                      MixClampEnum::eMixClampWeight) == 1.f, "ofxsMaskMixWeight: no mask, eMixClampWeight, Mix 2 is 1", 2.);
    check(ofxsMaskMixWeight<float, 1>(0, 0, false, NULL, 2.f, false, false, MaskClampEnum::eMaskClampNone,
                                      MixClampEnum::eMixClampNone) == 2.f, "ofxsMaskMixWeight: no mask, eMixClampNone, Mix 2 is 2", 2.);
    check(ofxsMaskMixWeight<float, 1>(0, 0, true, img, 2.f, false, false, MaskClampEnum::eMaskClampNone,
                                      MixClampEnum::eMixClampWeight) == 0.5f, "ofxsMaskMixWeight: mask 0.25, eMixClampWeight, Mix 2 is 0.5", 2.);
    check(ofxsMaskMixWeight<float, 1>(0, 0, true, img, 0.5f, false) == 0.125f, "ofxsMaskMixWeight: mask 0.25, Mix 0.5", 0.5);
    check(ofxsMaskMixWeight<float, 1>(9, 0, true, img, 0.5f, false) == 0.f, "ofxsMaskMixWeight: no mask pixel is 0", 0.5);
    check(ofxsMaskMixWeight<float, 1>(9, 0, true, img, 0.5f, true) == 0.5f, "ofxsMaskMixWeight: no mask pixel, inverted, is Mix", 0.5);
    check(ofxsMaskMixWeight<float, 1>(0, 0, true, NULL, 0.5f, true, true) == 0.5f * OFX::ofxsMaskFringe(0.f, true),
          "ofxsMaskMixWeight: no mask image with Fringe is ofxsMaskFringe(0)", 0.5);
    check(ofxsMaskMixWeight<float, 1>(1, 0, true, img, 1.f, true) == 1.f, "ofxsMaskMixWeight: a NaN mask is 0", 1.);
    check(ofxsMaskMixWeight<float, 1>(2, 0, true, img, 0.5f, false) == 0.5f * FLT_MAX, "ofxsMaskMixWeight: an infinite mask is FLT_MAX", 0.5);
    check(ofxsMaskMixWeight<float, 1>(3, 0, true, img, 0.5f, false, false, MaskClampEnum::eMaskClampWeight) == 1.f,
          "ofxsMaskMixWeight: eMaskClampWeight, mask 4 with Mix 0.5 is 1", 0.5);
    // with eMaskClampWeight, Mix is first clamped as mixClamp says: a mask of 0.25 with Mix 2 gives 0.25 with eMixClamp
    // (Mix 1), and 0.5 with eMixClampNone and eMixClampWeight
    check(ofxsMaskMixWeight<float, 1>(0, 0, true, img, 2.f, false, false, MaskClampEnum::eMaskClampWeight) == 0.25f,
          "ofxsMaskMixWeight: eMaskClampWeight, mask 0.25 with Mix 2 and eMixClamp is 0.25", 2.);
    check(ofxsMaskMixWeight<float, 1>(0, 0, true, img, 2.f, false, false, MaskClampEnum::eMaskClampWeight,
                                      MixClampEnum::eMixClampNone) == 0.5f,
          "ofxsMaskMixWeight: eMaskClampWeight, mask 0.25 with Mix 2 and eMixClampNone is 0.5", 2.);
    check(ofxsMaskMixWeight<float, 1>(0, 0, true, img, 2.f, false, false, MaskClampEnum::eMaskClampWeight,
                                      MixClampEnum::eMixClampWeight) == 0.5f,
          "ofxsMaskMixWeight: eMaskClampWeight, mask 0.25 with Mix 2 and eMixClampWeight is 0.5", 2.);
}

// The mix keeps infinities, and guards only the NaNs it would make itself (opposite infinities)
void
checkMixInfinite()
{
    using OFX::ofxsMixValue;
    const float inf = INFINITY;
    // an infinity mixed with a finite value stays infinite, from either side
    check(ofxsMixValue(inf, 0.5f, 0.25f) == inf, "ofxsMixValue: inf mixed with a finite value stays inf", 0.25);
    check(ofxsMixValue(0.5f, -inf, 0.75f) == -inf, "ofxsMixValue: a finite value mixed with -inf stays -inf", 0.75);
    check(ofxsMixValue(inf, inf, 0.5f) == inf, "ofxsMixValue: two equal infinities stay inf", 0.5);
    // two finite products beyond the float range: +-inf, not +-FLT_MAX; a finite exact result stays finite
    check(ofxsMixValue(3e38f, -3e38f, 2.f) == inf, "ofxsMixValue: an overflowing finite mix gives inf", 2.);
    check(ofxsMixValue(3e38f, 3e38f, 3.f) == 3e38f, "ofxsMixValue: two overflowing products that cancel, computed in double", 3.);
    check(ofxsMixValue(3e38f, 3e38f, 2.f) == 3e38f, "ofxsMixValue: one overflowing product, brought back in range, computed in double", 2.);
    // opposite infinities: the infinity with the larger weight, 0 for equal weights
    check(ofxsMixValue(inf, -inf, 0.75f) == inf, "ofxsMixValue: opposite infinities, Mix 0.75 gives tmp", 0.75);
    check(ofxsMixValue(inf, -inf, 0.25f) == -inf, "ofxsMixValue: opposite infinities, Mix 0.25 gives src", 0.25);
    check(ofxsMixValue(inf, -inf, 0.5f) == 0.f, "ofxsMixValue: opposite infinities, Mix 0.5 gives 0", 0.5);
    check(ofxsMixValue(inf, inf, 2.f) == inf, "ofxsMixValue: extrapolated, 2 inf - inf gives inf", 2.);
    check(ofxsMixValue(inf, inf, -1.f) == inf, "ofxsMixValue: extrapolated, -inf + 2 inf gives inf", -1.);
    // an infinite exact product against a finite one that overflows in float to the opposite infinity: the
    // infinity, whether or not the compiler fuses a product into the sum (inf - inf would give a NaN, so 0)
    check(ofxsMixValue(FLT_MAX, inf, FLT_MAX) == -inf, "ofxsMixValue: FLT_MAX FLT_MAX + inf (1 - FLT_MAX) gives -inf", FLT_MAX);
    check(ofxsMixValue(inf, FLT_MAX, -FLT_MAX) == -inf, "ofxsMixValue: inf (-FLT_MAX) + FLT_MAX (1 + FLT_MAX) gives -inf", -FLT_MAX);
    check(ofxsMixValue(-FLT_MAX, -inf, FLT_MAX) == inf, "ofxsMixValue: -FLT_MAX FLT_MAX - inf (1 - FLT_MAX) gives inf", FLT_MAX);
    // a NaN input gives 0, as before, also beside an infinite product
    check(ofxsMixValue(NAN, 0.5f, 0.5f) == 0.f, "ofxsMixValue: a NaN input gives 0", 0.5);
    check(ofxsMixValue(inf, NAN, 0.5f) == 0.f, "ofxsMixValue: an infinite product beside a NaN gives 0", 0.5);
    // through ofxsMixPix and ofxsMaskMixPix, with and without a source pixel
    const float tmp[4] = { inf, -inf, inf, 0.5f };
    const float src[4] = { 0.5f, 0.5f, -inf, 0.5f };
    float dst[4];
    OFX::ofxsMixPix<float, 4, 1>(tmp, src, 0.5f, dst);
    check( (dst[0] == inf) && (dst[1] == -inf) && (dst[2] == 0.f) && (dst[3] == 0.5f), "ofxsMixPix: infinities kept, opposite ones at 0.5 give 0", dst[0] );
    OFX::ofxsMixPix<float, 4, 1>(tmp, NULL, 0.5f, dst);
    check( (dst[0] == inf) && (dst[1] == -inf), "ofxsMixPix without a source: an infinity stays infinite", dst[0] );
    OFX::ofxsMaskMixPix<float, 4, 1, true>(tmp, 0, 0, src, false, NULL, 0.25f, false, dst);
    check( (dst[0] == inf) && (dst[1] == -inf) && (dst[2] == -inf), "ofxsMaskMixPix: infinities kept, opposite ones at 0.25 give src", dst[2] );
    OFX::ofxsMaskMixPix<float, 4, 1, true>(tmp, 0, 0, NULL, false, NULL, 0.25f, false, dst);
    check( (dst[0] == inf) && (dst[1] == -inf), "ofxsMaskMixPix without a source: an infinity stays infinite", dst[0] );
}

} // namespace

int
main()
{
    checkFringe();
    checkPremultInvert();
    checkInfiniteAlpha();
    checkUnpremultInfinite();
    checkChannels();
    checkMaskClamp();
    checkMaskClampMask();
    checkMaskClampFromMajor();
    checkMixClamp();
    checkMixInfinite();
    checkMaskMixWeight();
    return SxCheck::summary("mask fringe, premult invert, channels, mask clamp, mix clamp, mask mix weight");
}
