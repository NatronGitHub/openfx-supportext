// functional_mask_fringe_premult_invert: the Fringe of the shared mask block (ofxsMaskFringe, ofxsMaskMixPix),
// added for openfx-misc#271.
//
// What it checks:
// - ofxsMaskFringe is 4 m (1 - m) for m clamped to [0, 1] (1 at 0.5, 0 at 0 and 1, 0 outside [0, 1]), and with
//   Invert Mask 1 - 4 m (1 - m) for m < 1 and 0 for m >= 1, the weights of openfx-misc's reference cases (on its
//   branch color/fringe-invert-channels); NaN is 0;
// - ofxsMaskMixPix gives the Fringe weight where there is no mask pixel (a mask of 0), times Mix, and the
//   former weights without Fringe.
// Why: the plug-ins pass these values at every pixel, and their default (Fringe off) must keep the output of the
// existing projects.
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
} // namespace

int
main()
{
    checkFringe();
    std::printf("mask fringe: %d checks, %d failed\n", gChecks, gFailures);

    return gFailures ? 1 : 0;
}
