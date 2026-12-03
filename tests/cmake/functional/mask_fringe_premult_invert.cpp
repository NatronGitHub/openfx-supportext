// functional_mask_fringe_premult_invert: the Fringe of the shared mask block (ofxsMaskFringe, ofxsMaskMixPix)
// and the Invert of the shared (un)premult block (ofxsUnPremult, ofxsPremult with premultInvert), added for
// openfx-misc#271.
//
// What it checks:
// - ofxsMaskFringe is 4 m (1 - m) for m clamped to [0, 1] (1 at 0.5, 0 at 0 and 1, 0 outside [0, 1]), and with
//   Invert Mask 1 - 4 m (1 - m) for m < 1 and 0 for m >= 1, the weights of openfx-misc's reference cases (on its
//   branch color/fringe-invert-channels); NaN is 0;
// - ofxsMaskMixPix gives the Fringe weight where there is no mask pixel (a mask of 0), times Mix, and the
//   former weights without Fringe;
// - ofxsUnPremult and ofxsPremult with premultInvert divide and multiply the colour by d = 1 - alpha where
//   FLT_EPSILON < d < 1 (not at d = 2^-24), leave it unchanged where d >= 1 (alpha <= 0), give a signed 0 where
//   d <= 0 (alpha >= 1, also for an infinite colour) and for a NaN alpha, keep alpha, also for byte samples, and
//   ofxsPremultMaskMixPix passes premultInvert on; without it (the default), they give the former results, bit
//   for bit.
// Why: the plug-ins pass these values at every pixel, and their defaults (Fringe and Invert off)
// must keep the output of the existing projects.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <cfloat>
#include <cmath>
#include <cstdio>

#include "ofxsMaskMix.h"

namespace {

int gChecks = 0;
int gFailures = 0;

void
check(bool ok,
      const char* what,
      double v)
{
    ++gChecks;
    if (!ok) {
        ++gFailures;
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
        { 0.75f, 0.75f, 0.25f }, { 1.f, 0.f, 0.f }, { 1.5f, 0.f, 0.f },
    };
    for (const auto& v : values) {
        check(closeTo(ofxsMaskFringe(v.m, false), v.weight), "ofxsMaskFringe: 4 m (1 - m), m clamped to [0, 1]", v.m);
        check(closeTo(ofxsMaskFringe(v.m, true), v.inverted), "ofxsMaskFringe inverted: 1 - 4 m (1 - m) below 1, 0 from 1", v.m);
    }
    check(ofxsMaskFringe(NAN, false) == 0.f, "ofxsMaskFringe: NaN gives 0", 0.);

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
} // namespace

int
main()
{
    checkFringe();
    checkPremultInvert();
    std::printf("mask fringe, premult invert: %d checks, %d failed\n", gChecks, gFailures);

    return gFailures ? 1 : 0;
}
