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
//   with Invert Mask; 8-bit and 16-bit masks are normalised first; with Fringe, the weight is that of ofxsMaskFringe
//   times Mix, clamped, also outside [0, 1] and with a negative Mix; for a Mix in [0, 1], it gives the weights of
//   eMaskClampNone clamped to [0, 1], bit for bit (so unchanged for a mask in [0, 1]); and without it (the default)
//   ofxsMaskMixPix gives the former raw weights, bit for bit, also outside [0, 1];
// - ofxsMaskClampFromMajor gives eMaskClampWeight from the first major version with the clamp on, and eMaskClampNone
//   before it, also at compile time;
// - the Mix clamp (MixClampEnum): Mix is clamped to [0, 1] by default (the Mix param has no hard range); with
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
//   weights (Mix 0.5); a NaN input gives 0, as before.
// - ofxsMaskMixWeight (#405) is the weight that ofxsMaskMixPix applies, bit for bit, on float, 8-bit and 16-bit masks
//   (outside [0, 1], NaN, +-inf, no mask pixel, no mask image), with and without a mask, Invert Mask and Fringe, for
//   Mix below 0, above 1, NaN and +-inf, and both clamps; and a few of its weights by value.
// - the premult alpha (PremultAlphaEnum, #414): with ePremultAlphaInput and (un)premult on, ofxsPremult and the
//   ofxsPremult*Pix functions premultiply by the input alpha and output it unchanged, as the reference host
//   measured on the issue's values (Multiply 0.5 and Add 0.25 of every channel, A included, on (0.4, 0.3, 0.2, 0.5));
//   an alpha of 0 or no source pixel gives black; with premultInvert, by 1 - the input alpha; an image without alpha
//   premultiplies by 1, and an Alpha image keeps its input; 8-bit samples too; without (un)premult, and with
//   ePremultAlphaProcessed (the default), the former results, bit for bit; ofxsPremultAlphaFromMajor picks it from
//   a first major version on.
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
        check(std::abs(OFX::ofxsMaskClampedWeight(v.m, true, true, 1.f) - v.expected) <= 1e-5,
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
// the mask values kClampMasks, with Mix 1 and 0.5, Invert Mask and Fringe (eMaskClampWeight, #358). But Fringe with
// Invert Mask is 1 - 4 c (1 - c) with c the mask clamped to [0, 1], times Mix (ofxsMaskFringe): the reference host
// gives { 1, 1, 1, 0, 0, 0, 0 } with Mix 1 and { 1, 1, 0.5, 0, 0, 0, 0 } with Mix 0.5, 1 - 4 m (1 - m) on the raw mask
// below 1 and 0 from 1 on, which jumps from nearly 1 to 0 at 1.
const float kClampMasks[7] = { -1.f, -0.5f, 0.f, 0.5f, 1.f, 1.5f, 4.f };
const struct { float mix; bool invert, fringe; float weight[7]; } kClampReference[] = {
    { 1.f, false, false, { 0.f, 0.f, 0.f, 0.5f, 1.f, 1.f, 1.f } },
    { 1.f, false, true, { 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f } },
    { 1.f, true, false, { 1.f, 1.f, 1.f, 0.5f, 0.f, 0.f, 0.f } },
    { 1.f, true, true, { 1.f, 1.f, 1.f, 0.f, 1.f, 1.f, 1.f } },
    { 0.5f, false, false, { 0.f, 0.f, 0.f, 0.25f, 0.5f, 0.75f, 1.f } },
    { 0.5f, false, true, { 0.f, 0.f, 0.f, 0.5f, 0.f, 0.f, 0.f } },
    { 0.5f, true, false, { 1.f, 0.75f, 0.5f, 0.25f, 0.f, 0.f, 0.f } },
    { 0.5f, true, true, { 0.5f, 0.5f, 0.5f, 0.f, 0.5f, 0.5f, 0.5f } },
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
checkIntegerMaskClamp(const char* depth)
{
    const MaskRow<PIX> mask( { PIX(0), PIX(maxValue / 4 + 1), PIX(maxValue / 2 + 1), PIX(maxValue) } );
    const float tmp[4] = { (float)maxValue, (float)maxValue, (float)maxValue, (float)maxValue };
    const PIX src[4] = { 0, 0, 0, 0 };
    int differ = 0;
    for (int x = 0; x < 4; ++x) {
        const float m = mask.data[x] / (float)maxValue;
        for (const float mix : { 0.5f, 1.f }) {
            for (const bool invert : { false, true }) {
                for (const bool fringe : { false, true }) {
                    PIX dst[4];
                    OFX::ofxsMaskMixPix<PIX, 4, maxValue, true>(tmp, x, 0, src, true, mask.image.get(), mix, invert, dst, fringe,
                                                                OFX::MaskClampEnum::eMaskClampWeight);
                    const float w = OFX::ofxsMaskClampedWeight(m, invert, fringe, mix);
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
            check(closeTo(OFX::ofxsMaskClampedWeight(m, r.invert, r.fringe, r.mix), r.weight[x]),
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
    checkIntegerMaskClamp<unsigned short, 65535>("ofxsMaskMixPix with eMaskClampWeight: a 16-bit mask, normalised");
    checkIntegerMaskClamp<unsigned char, 255>("ofxsMaskMixPix with eMaskClampWeight: an 8-bit mask, normalised");
    // a mask in [-1, 2] and a Mix in [0, 1]: the weights of eMaskClampNone clamped to [0, 1], bit for bit (so
    // unchanged for a mask in [0, 1])
    int differ = 0;
    for (int i = -64; i <= 128; ++i) {
        const float m = i / 64.f;
        for (const float mix : { 0.f, 0.25f, 0.6f, 1.f }) {
            for (const bool invert : { false, true }) {
                for (const bool fringe : { false, true }) {
                    const float raw = rawWeight(m, invert, fringe, mix);
                    const float expected = (std::max)( 0.f, (std::min)(raw, 1.f) );
                    differ += !sameBits(OFX::ofxsMaskClampedWeight(m, invert, fringe, mix), expected);
                }
            }
        }
    }
    check(differ == 0, "ofxsMaskClampedWeight: the weight of eMaskClampNone, clamped to [0, 1]", differ);
    // a NaN Mix gives 0; with Fringe, a NaN mask is a mask of 0, as in ofxsMaskFringe
    check(OFX::ofxsMaskClampedWeight(0.5f, true, true, NAN) == 0.f, "ofxsMaskClampedWeight: a NaN Mix gives 0", 0.);
    check(OFX::ofxsMaskClampedWeight(NAN, false, true, 1.f) == 0.f, "ofxsMaskClampedWeight: a NaN mask gives 0 (Fringe)", 0.);
    check(OFX::ofxsMaskClampedWeight(NAN, true, true, 0.5f) == 0.5f,
          "ofxsMaskClampedWeight: a NaN mask with Fringe and Invert Mask is 0", 0.);
    // Fringe clamps the mask with a negative Mix too (eMixClampNone): outside [0, 1] the weight is 0, not the raw
    // 4 m (1 - m) times Mix (24 at m = 4 and Mix -0.5)
    for (const float m : { -1.f, 1.5f, 4.f }) {
        check(OFX::ofxsMaskClampedWeight(m, false, true, -0.5f) == 0.f, "ofxsMaskClampedWeight: Fringe with a negative Mix", m);
    }
}

// ofxsMaskClampFromMajor at the boundaries of a first major version 3, also as a constant expression
static_assert(OFX::ofxsMaskClampFromMajor(3, 3) == OFX::MaskClampEnum::eMaskClampWeight, "the first major version clamps");
static_assert(OFX::ofxsMaskClampFromMajor(2, 3) == OFX::MaskClampEnum::eMaskClampNone, "the major version before doesn't");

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
// Fringe, for every Mix (negative, above 1, NaN, +-inf) and both clamps. The effect is the maximum and the source 0, so
// that the float output is the weight where it is finite and not 0 (0 elsewhere: the source, or a NaN mix), and the
// 8-bit and 16-bit outputs are the weight times maxValue, rounded. Returns the number of combinations that differ, and
// adds the number tried to *combinations.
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
    const MaskClampEnum maskClamps[] = { MaskClampEnum::eMaskClampNone, MaskClampEnum::eMaskClampWeight };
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
    // a NaN input gives 0, as before
    check(ofxsMixValue(NAN, 0.5f, 0.5f) == 0.f, "ofxsMixValue: a NaN input gives 0", 0.5);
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


// the premult alpha (#414): the reference host leaves the (un)premult channel out of the operation, and premultiplies
// by the input alpha: out.rgb = op(c / a) * a, out.a = a
void
checkPremultAlphaInput()
{
    using OFX::PremultAlphaEnum;
    using OFX::ofxsPremult;
    using OFX::ofxsUnPremult;
    const PremultAlphaEnum processed = PremultAlphaEnum::ePremultAlphaProcessed;
    const PremultAlphaEnum input = PremultAlphaEnum::ePremultAlphaInput;
    const float src[4] = { 0.4f, 0.3f, 0.2f, 0.5f };
    float unp[4];
    ofxsUnPremult<float, 4, 1>(src, unp, true, 3);
    // the operation on every channel, A included: Multiply 0.5 and Add 0.25
    const float multiplied[4] = { unp[0] * 0.5f, unp[1] * 0.5f, unp[2] * 0.5f, unp[3] * 0.5f };
    const float added[4] = { unp[0] + 0.25f, unp[1] + 0.25f, unp[2] + 0.25f, unp[3] + 0.25f };
    const struct { const char* what; const float* tmp; float input[4]; float processed[4]; } cases[] = {
        { "Multiply 0.5", multiplied, { 0.2f, 0.15f, 0.1f, 0.5f }, { 0.1f, 0.075f, 0.05f, 0.25f } },
        { "Add 0.25", added, { 0.525f, 0.425f, 0.325f, 0.5f }, { 0.7875f, 0.6375f, 0.4875f, 0.75f } },
    };
    for (const auto& k : cases) {
        float out[4];
        ofxsPremult<float, 4, 1>(k.tmp, src, out, true, 3, false, input);
        bool ok = (out[3] == 0.5f);
        for (int c = 0; c < 3; ++c) {
            ok = ok && closeTo(out[c], k.input[c]);
        }
        check(ok, k.what, out[0]);
        // the former result (by the processed alpha), bit for bit
        float former[4], fromProcessed[4];
        ofxsPremult<float, 4, 1>(k.tmp, former, true, 3);
        ofxsPremult<float, 4, 1>(k.tmp, src, fromProcessed, true, 3, false, processed);
        ok = true;
        for (int c = 0; c < 4; ++c) {
            ok = ok && sameBits(fromProcessed[c], former[c]) && closeTo(former[c], k.processed[c]);
        }
        check(ok, "ePremultAlphaProcessed: the former result, by the processed alpha", former[3]);
        // without (un)premult: the processed values, as before
        ofxsPremult<float, 4, 1>(k.tmp, src, out, false, 3, false, input);
        check(sameBits(out[3], k.tmp[3]) && sameBits(out[0], k.tmp[0]), "ePremultAlphaInput without (un)premult: the processed values", out[3]);

        // through the ofxsPremult*Pix functions (Mix 1, no mask)
        float pix[4];
        OFX::ofxsPremultPix<float, 4, 1>(k.tmp, true, 3, false, input, src, pix);
        ok = (pix[3] == 0.5f);
        float mm[4], m[4];
        OFX::ofxsPremultMaskMixPix<float, 4, 1, true>(k.tmp, true, 3, false, 0, 0, src, false, NULL, 1.f, false, mm, false,
                                                      OFX::MaskClampEnum::eMaskClampNone, OFX::MixClampEnum::eMixClamp, input);
        OFX::ofxsPremultMixPix<float, 4, 1>(k.tmp, true, 3, src, 1.f, m, false, OFX::MixClampEnum::eMixClamp, input);
        for (int c = 0; c < 4; ++c) {
            ok = ok && closeTo(pix[c], k.input[c]) && sameBits(mm[c], pix[c]) && sameBits(m[c], pix[c]);
        }
        check(ok, "ofxsPremultPix, ofxsPremultMaskMixPix, ofxsPremultMixPix: ePremultAlphaInput", pix[0]);
        // their default: the former result
        OFX::ofxsPremultMaskMixPix<float, 4, 1, true>(k.tmp, true, 3, false, 0, 0, src, false, NULL, 1.f, false, mm, false);
        OFX::ofxsPremultMixPix<float, 4, 1>(k.tmp, true, 3, src, 1.f, m);
        OFX::ofxsPremultPix<float, 4, 1>(k.tmp, true, 3, pix);
        ok = true;
        for (int c = 0; c < 4; ++c) {
            ok = ok && sameBits(mm[c], former[c]) && sameBits(m[c], former[c]) && sameBits(pix[c], former[c]);
        }
        check(ok, "ofxsPremult*Pix default: the former result, bit for bit", mm[3]);
        // Mix 0.5 with the source: alpha is that of the source, the colour half way
        OFX::ofxsPremultMixPix<float, 4, 1>(k.tmp, true, 3, src, 0.5f, m, false, OFX::MixClampEnum::eMixClamp, input);
        check(closeTo(m[0], 0.5 * (k.input[0] + src[0])) && (m[3] == 0.5f), "ofxsPremultMixPix, Mix 0.5, ePremultAlphaInput", m[0]);
    }

    // an alpha of 0 gives black and keeps alpha 0, whatever the operation does to alpha; no source pixel gives black
    {
        const float zero[4] = { 0.3f, 0.3f, 0.3f, 0.f };
        float u[4];
        ofxsUnPremult<float, 4, 1>(zero, u, true, 3);
        const float tmp[4] = { u[0] + 0.25f, u[1] + 0.25f, u[2] + 0.25f, u[3] + 0.25f };
        float out[4];
        ofxsPremult<float, 4, 1>(tmp, zero, out, true, 3, false, input);
        check( (out[0] == 0.f) && (out[1] == 0.f) && (out[2] == 0.f) && (out[3] == 0.f), "ePremultAlphaInput, alpha 0: black", out[0] );
        const float none[4] = { 0.f, 0.f, 0.f, 0.5f };
        ofxsPremult<float, 4, 1>(none, (const float*)NULL, out, true, 3, false, input);
        check( (out[0] == 0.f) && (out[3] == 0.f), "ePremultAlphaInput, no source pixel: black", out[3] );
    }
    // premultInvert: by 1 - the input alpha, alpha unchanged
    {
        const float s[4] = { 0.16f, 0.04f, 0.36f, 0.6f };
        float u[4];
        ofxsUnPremult<float, 4, 1>(s, u, true, 3, true);
        const float tmp[4] = { u[0] * 0.5f, u[1] * 0.5f, u[2] * 0.5f, u[3] * 0.5f };
        float out[4];
        ofxsPremult<float, 4, 1>(tmp, s, out, true, 3, true, input);
        check(closeTo(out[0], 0.08) && closeTo(out[1], 0.02) && closeTo(out[2], 0.18) && (out[3] == 0.6f),
              "ePremultAlphaInput, premultInvert: by 1 - the input alpha", out[0]);
    }
    // 8-bit samples: (102, 76, 52, 128) multiplied by 0.5 keeps alpha 128 and halves the colour
    {
        const unsigned char s[4] = { 102, 76, 52, 128 };
        float u[4];
        ofxsUnPremult<unsigned char, 4, 255>(s, u, true, 3);
        const float tmp[4] = { u[0] * 0.5f, u[1] * 0.5f, u[2] * 0.5f, u[3] * 0.5f };
        unsigned char out[4];
        OFX::ofxsPremultMaskMixPix<unsigned char, 4, 255, true>(tmp, true, 3, false, 0, 0, s, false, NULL, 1.f, false, out, false,
                                                                OFX::MaskClampEnum::eMaskClampNone, OFX::MixClampEnum::eMixClamp, input);
        check( (out[0] == 51) && (out[1] == 38) && (out[2] == 26) && (out[3] == 128), "ePremultAlphaInput, 8-bit", out[2] );
    }
    // an RGB image premultiplies by 1, even if the operation changed its (implicit) alpha; an Alpha image keeps its input
    {
        const float rgb[3] = { 0.4f, 0.3f, 0.2f };
        const float tmp[4] = { 0.2f, 0.15f, 0.1f, 0.5f };
        float out[3];
        ofxsPremult<float, 3, 1>(tmp, rgb, out, true, 3, false, input);
        check( (out[0] == 0.2f) && (out[1] == 0.15f) && (out[2] == 0.1f), "ePremultAlphaInput, RGB: by 1", out[0] );
        const float a[1] = { 0.5f };
        float outA[1];
        ofxsPremult<float, 1, 1>(tmp, a, outA, true, 3, false, input);
        check(outA[0] == 0.5f, "ePremultAlphaInput, Alpha: the input alpha", outA[0]);
    }
    // a negative input alpha is kept, and gives a signed 0 colour
    {
        const float s[4] = { 0.4f, -0.3f, 0.2f, -0.5f };
        const float tmp[4] = { 0.8f, -0.6f, 0.4f, 1.f };
        float out[4];
        ofxsPremult<float, 4, 1>(tmp, s, out, true, 3, false, input);
        check( sameBits(out[0], 0.f) && sameBits(out[1], -0.f) && (out[3] == -0.5f), "ePremultAlphaInput, alpha < 0: signed 0, alpha kept", out[3] );
    }
    // the per-major opt-in, also at compile time
    static_assert(OFX::ofxsPremultAlphaFromMajor(3, 4) == processed, "ofxsPremultAlphaFromMajor: before the first major");
    static_assert(OFX::ofxsPremultAlphaFromMajor(4, 4) == input, "ofxsPremultAlphaFromMajor: from the first major");
    check(OFX::ofxsPremultAlphaFromMajor(5, 4) == input, "ofxsPremultAlphaFromMajor: after the first major", 5);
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
    checkMaskClampFromMajor();
    checkMixClamp();
    checkMixInfinite();
    checkMaskMixWeight();
    checkPremultAlphaInput();
    return SxCheck::summary("mask fringe, premult invert, channels, mask clamp, mix clamp, mask mix weight, premult alpha");
}
