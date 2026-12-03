// functional_lut_exact: the unclamped and exact colour functions of ofxsLut.h (Color::encodeSRGB, decodeSRGB,
// hueOf, rgbToYPbPr709Exact and yPbPrToRGB709Exact), moved from openfx-misc's ColorTransform, against reference
// values computed here in double from the standards' formulas.
//
// What it checks:
// - encodeSRGB and decodeSRGB are the sRGB formula of IEC 61966-2-1 (12.92 below 0.0031308 and 0.04045, the
//   1.055 power curve with exponent 2.4 above), also below 0 (the linear segment) and above 1 (the power
//   curve), within float rounding; the breakpoints take the power curve, and the two functions invert each other;
// - the clamped to_func_srgb and from_func_srgb are unchanged: 0 below 0, and bit for bit encodeSRGB and
//   decodeSRGB from 0 up;
// - hueOf gives the hues of the primaries and secondaries, wraps a negative hue into [0, 1), and gives 0 for a
//   hue that is not finite;
// - rgbToYPbPr709Exact is the BT.709 matrix (Kr = 0.2126, Kb = 0.0722, Pb = (B' - Y') / 1.8556,
//   Pr = (R' - Y') / 1.5748), and yPbPrToRGB709Exact inverts it.
// Why: ColorTransform's sRGB, HSV, HSL and Y'PbPr conversions use them, unclamped, on any float value; the
// plug-ins that use the clamped functions must keep their output.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <cmath>
#include <cstdio>
#include <cstring>

#include "ofxsLut.h"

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
within(double a,
     double b,
     double tol)
{
    return std::abs(a - b) <= tol * (std::max)(1., std::abs(b));
}

// the sRGB formulas, in double
double
encodeRef(double v)
{
    return (v < 0.0031308) ? v * 12.92 : 1.055 * std::pow(v, 1. / 2.4) - 0.055;
}

double
decodeRef(double v)
{
    return (v < 0.04045) ? v / 12.92 : std::pow( (v + 0.055) / 1.055, 2.4 );
}

bool
sameBits(float a,
         float b)
{
    return std::memcmp( &a, &b, sizeof(a) ) == 0;
}
} // namespace

int
main()
{
    using namespace OFX::Color;

    for (const float v : { -2.f, -0.5f, -0.01f, -1e-6f, 0.f, 0.001f, 0.003f, 0.0031308f, 0.004f, 0.04045f, 0.05f,
                           0.18f, 0.5f, 0.9f, 1.f, 1.5f, 4.f, 100.f }) {
        check(within(encodeSRGB(v), encodeRef(v), 2e-6), "encodeSRGB is the sRGB formula", v);
        check(within(decodeSRGB(v), decodeRef(v), 2e-6), "decodeSRGB is the sRGB formula", v);
        check(within(decodeSRGB( encodeSRGB(v) ), v, 4e-6), "decodeSRGB(encodeSRGB(v)) is v", v);
        if (v >= 0.f) {
            check(sameBits( to_func_srgb(v), encodeSRGB(v) ), "to_func_srgb is encodeSRGB from 0 up", v);
            check(sameBits( from_func_srgb(v), decodeSRGB(v) ), "from_func_srgb is decodeSRGB from 0 up", v);
        } else {
            check(to_func_srgb(v) == 0.f, "to_func_srgb is 0 below 0", v);
            check(from_func_srgb(v) == 0.f, "from_func_srgb is 0 below 0", v);
            check(encodeSRGB(v) == v * 12.92f, "encodeSRGB is linear below 0", v);
        }
    }
    // the breakpoints take the power curve, and the curve meets the line there within 1e-7
    check(encodeSRGB(0.0031308f) == 1.055f * std::pow(0.0031308f, 1.f / 2.4f) - 0.055f, "encodeSRGB at 0.0031308", 0.0031308);
    check(within(encodeSRGB(0.0031308f), 0.0031308 * 12.92, 1e-7), "encodeSRGB continuous at 0.0031308", 0.0031308);
    check(decodeSRGB(0.04045f) == std::pow( (0.04045f + 0.055f) * (1.f / 1.055f), 2.4f ), "decodeSRGB at 0.04045", 0.04045);
    check(within(decodeSRGB(0.04045f), 0.04045 / 12.92, 1e-7), "decodeSRGB continuous at 0.04045", 0.04045);

    // hues (OFXS_HUE_CIRCLE is 1): primaries, secondaries, a negative hue wrapped, a hue that is not finite
    struct
    {
        float r, g, b;
        double h;
    } const hues[] = {
        { 1.f, 0.f, 0.f, 0. }, { 1.f, 1.f, 0.f, 1. / 6 }, { 0.f, 1.f, 0.f, 2. / 6 }, { 0.f, 1.f, 1.f, 3. / 6 },
        { 0.f, 0.f, 1.f, 4. / 6 }, { 1.f, 0.f, 1.f, 5. / 6 }, { 2.f, -1.f, 0.5f, 1. - 0.5 / 6 },
    };
    for (const auto& c : hues) {
        const float maxv = (std::max)((std::max)(c.r, c.g), c.b);
        const float minv = (std::min)((std::min)(c.r, c.g), c.b);
        const float h = hueOf(c.r, c.g, c.b, maxv, maxv - minv);
        check(within(h, c.h, 1e-6) && (h >= 0.f) && (h < 1.f), "hueOf", c.h);
    }
    check(hueOf(INFINITY, INFINITY, 0.f, INFINITY, INFINITY) == 0.f, "hueOf is 0 where it is not finite", 0.);

    // the BT.709 Y'PbPr matrix, in double from Kr and Kb, and its inverse
    const float rgbs[][3] = { {1.f, 0.f, 0.f}, {0.f, 1.f, 0.f}, {0.f, 0.f, 1.f}, {1.f, 1.f, 1.f}, {0.25f, 0.5f, 0.75f},
                              {-0.2f, 1.3f, 0.4f} };
    for (const auto& c : rgbs) {
        float y, pb, pr;
        rgbToYPbPr709Exact(c[0], c[1], c[2], &y, &pb, &pr);
        const double yRef = 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2];
        check(within(y, yRef, 1e-6), "rgbToYPbPr709Exact: Y'", yRef);
        check(within(pb, (c[2] - yRef) / 1.8556, 1e-6), "rgbToYPbPr709Exact: Pb", yRef);
        check(within(pr, (c[0] - yRef) / 1.5748, 1e-6), "rgbToYPbPr709Exact: Pr", yRef);
        float r, g, b;
        yPbPrToRGB709Exact(y, pb, pr, &r, &g, &b);
        check(within(r, c[0], 2e-6) && within(g, c[1], 2e-6) && within(b, c[2], 2e-6), "yPbPrToRGB709Exact inverts it", yRef);
    }
    {
        // Pb and Pr are +-0.5 at the primaries' extremes: blue and red, by the definition of 1.8556 and 1.5748
        float y, pb, pr;
        rgbToYPbPr709Exact(0.f, 0.f, 1.f, &y, &pb, &pr);
        check(within(pb, 0.5, 1e-6), "Pb of blue is 0.5", pb);
        rgbToYPbPr709Exact(1.f, 0.f, 0.f, &y, &pb, &pr);
        check(within(pr, 0.5, 1e-6), "Pr of red is 0.5", pr);
    }

    std::printf("lut exact: %d checks, %d failed\n", gChecks, gFailures);

    return gFailures ? 1 : 0;
}
