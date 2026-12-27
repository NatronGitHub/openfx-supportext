// functional_lut_nonfinite: the colour conversions of ofxsLut.h (Color::rgb_to_hsv, rgb_to_hsl, rgb_to_hsi, the
// Y'CbCr, Y'PbPr and Y'UV matrices, the XYZ matrices, Lab, the luminances and their inverses) on colours with infinite
// channels, and their finite round trips.
//
// What it checks:
// - no conversion makes a NaN from inputs that are not NaN: every triple of +inf, -inf, 0, -0, 0.5, -0.5 and 2 with an
//   infinite value, through every conversion and every inverse (one +inf or -inf channel, two of the same sign or of
//   opposite signs, three, beside 0 and negative values);
// - the documented limits (ofxsLut.h, "Infinite colours", and each conversion's comment): every infinite value is
//   the same huge value M, so that the hue and saturation are those of the colour's direction ((inf, 0.5, 0.25) is
//   red, (inf, inf, 0.25) yellow, (-inf, inf, 0.25) has the hue 5/12 and the HSV saturation 2), opposite infinities of
//   the same weight cancel (the HSL lightness and the HSI intensity of (-inf, inf, 0.25)), inf * 0 is 0
//   (hsv_to_rgb(0, 1, inf) is (inf, 0, 0), a zero matrix coefficient ignores its infinite channel), the larger
//   weight wins in a matrix row, an infinite grey has the colour differences of black (Cb = Cr = 128/255,
//   Pb = Pr = U = V = 0), Lab a = b = 0 where the f values are the same infinity (a convention, not a limit), and a
//   non-finite hue of hsi_to_rgb is hue 0;
// - finite colours whose max - min or HSI sums overflow (channels beyond about 1.8e19) get the hue and saturation of
//   the colour, not garbage;
// - NaN inputs mixed with infinite ones don't trip MergeLimit's assertion (the outputs may be NaN);
// - rgb_to_hsl fixedOutOfRange keeps the NaN hue of a NaN channel that min and max leave out (its s and l are those
//   of the other channels);
// - the row conversions (Color::convertRow) give the per-pixel functions' output on rows that mix finite, infinite
//   and NaN channels, and copy the alpha of RGBA pixels;
// - finite round trips give the colour back within 4 ulp of its largest channel (Y'PbPr, Rec. 2020 XYZ and Lab), and
//   8 ulp for HSV and HSL, whose hue loses up to 6 (the finite outputs are those of the formulas as they were).
// Why: an infinite colour is a valid pixel value (the NaN rule of ofxsNonFinite.h); openfx-misc's RGBToHSV, HueCorrect,
// RGBToHSL, RGBToHSI, RGBToYCbCr, RGBToYPbPr, RGBToXYZ and RGBToLab, and their inverses, gave NaN for such pixels.
// Removing a guard of ofxsLut.h makes one of these checks fail.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#include "SxCheck.h"
#include "SxNaN.h"

#include "ofxsLut.h"

namespace {

using Conversion = void (*)(float, float, float, float*, float*, float*);

const float inf = INFINITY;

struct NamedConversion
{
    const char* name;
    Conversion f;
};

void
hsvWrap(float h,
        float s,
        float v,
        float* r,
        float* g,
        float* b)
{
    OFX::Color::hsv_to_rgb(h, s, v, r, g, b, true);
}

void
hslFixed(float r,
         float g,
         float b,
         float* h,
         float* s,
         float* l)
{
    OFX::Color::rgb_to_hsl(r, g, b, h, s, l, true);
}

void
hslOld(float r,
       float g,
       float b,
       float* h,
       float* s,
       float* l)
{
    OFX::Color::rgb_to_hsl(r, g, b, h, s, l, false);
}

void
hslWrap(float h,
        float s,
        float l,
        float* r,
        float* g,
        float* b)
{
    OFX::Color::hsl_to_rgb(h, s, l, r, g, b, true);
}

void
hsiWrap(float h,
        float s,
        float i,
        float* r,
        float* g,
        float* b)
{
    OFX::Color::hsi_to_rgb(h, s, i, r, g, b, true);
}

// the default arguments are not part of the function types
void
hsvNoWrap(float h,
          float s,
          float v,
          float* r,
          float* g,
          float* b)
{
    OFX::Color::hsv_to_rgb(h, s, v, r, g, b);
}

void
hslNoWrap(float h,
          float s,
          float l,
          float* r,
          float* g,
          float* b)
{
    OFX::Color::hsl_to_rgb(h, s, l, r, g, b);
}

void
hsiNoWrap(float h,
          float s,
          float i,
          float* r,
          float* g,
          float* b)
{
    OFX::Color::hsi_to_rgb(h, s, i, r, g, b);
}

// Color::rec709Luminance, as a conversion with three equal outputs
void
rec709LuminanceOf(float r,
                  float g,
                  float b,
                  float* x,
                  float* y,
                  float* z)
{
    *x = *y = *z = OFX::Color::rec709Luminance(r, g, b);
}

// rec709Luminance on float, as a function (it takes references)
float
rec709LuminanceOfFloat(float r,
                       float g,
                       float b)
{
    return OFX::Color::rec709Luminance(r, g, b);
}

// the luminances of OFX::luminance, as a conversion with three equal outputs
template <OFX::LuminanceMathEnum math>
void
luminanceOf(float r,
            float g,
            float b,
            float* x,
            float* y,
            float* z)
{
    *x = *y = *z = OFX::luminance(r, g, b, math);
}

using namespace OFX::Color;

const NamedConversion kConversions[] = {
    { "rgb_to_hsv", rgb_to_hsv }, { "hsv_to_rgb", hsvNoWrap }, { "hsv_to_rgb wrapHue", hsvWrap },
    { "rgb_to_hsl fixedOutOfRange", hslFixed }, { "rgb_to_hsl", hslOld }, { "hsl_to_rgb", hslNoWrap },
    { "hsl_to_rgb wrapHue", hslWrap }, { "rgb_to_hsi", rgb_to_hsi }, { "hsi_to_rgb", hsiNoWrap },
    { "hsi_to_rgb wrapHue", hsiWrap },
    { "rgb_to_ycbcr601", rgb_to_ycbcr601 }, { "ycbcr_to_rgb601", ycbcr_to_rgb601 },
    { "rgb_to_ycbcr709", rgb_to_ycbcr709 }, { "ycbcr_to_rgb709", ycbcr_to_rgb709 },
    { "rgb_to_ypbpr601", rgb_to_ypbpr601 }, { "ypbpr_to_rgb601", ypbpr_to_rgb601 },
    { "rgb_to_ypbpr709", rgb_to_ypbpr709 }, { "ypbpr_to_rgb709", ypbpr_to_rgb709 },
    { "rgb_to_ypbpr2020", rgb_to_ypbpr2020 }, { "ypbpr_to_rgb2020", ypbpr_to_rgb2020 },
    { "rgbToYPbPr709Exact", rgbToYPbPr709Exact }, { "yPbPrToRGB709Exact", yPbPrToRGB709Exact },
    { "rgb_to_yuv601", rgb_to_yuv601 }, { "yuv_to_rgb601", yuv_to_rgb601 },
    { "rgb_to_yuv709", rgb_to_yuv709 }, { "yuv_to_rgb709", yuv_to_rgb709 },
    { "rgb709_to_xyz", rgb709_to_xyz<float> }, { "xyz_to_rgb709", xyz_to_rgb709<float> },
    { "rgb2020_to_xyz", rgb2020_to_xyz<float> }, { "xyz_to_rgb2020", xyz_to_rgb2020<float> },
    { "rgbACESAP0_to_xyz", rgbACESAP0_to_xyz<float> }, { "xyz_to_rgbACESAP0", xyz_to_rgbACESAP0<float> },
    { "rgbACESAP1_to_xyz", rgbACESAP1_to_xyz<float> }, { "xyz_to_rgbACESAP1", xyz_to_rgbACESAP1<float> },
    { "xyz_to_lab", xyz_to_lab }, { "lab_to_xyz", lab_to_xyz }, { "rgb709_to_lab", rgb709_to_lab },
    { "lab_to_rgb709", lab_to_rgb709 },
    { "luminance Rec709", luminanceOf<OFX::eLuminanceMathRec709> },
    { "luminance Rec2020", luminanceOf<OFX::eLuminanceMathRec2020> },
    { "luminance ACESAP0", luminanceOf<OFX::eLuminanceMathACESAP0> },
    { "luminance ACESAP1", luminanceOf<OFX::eLuminanceMathACESAP1> },
    { "luminance Ccir601", luminanceOf<OFX::eLuminanceMathCcir601> },
    { "luminance Average", luminanceOf<OFX::eLuminanceMathAverage> },
    { "rec709Luminance", rec709LuminanceOf },
};

std::string
describe(const char* name,
         float a,
         float b,
         float c)
{
    char buf[160];
    std::snprintf(buf, sizeof(buf), "%s(%g, %g, %g)", name, a, b, c);

    return buf;
}

// the outputs of f on (a, b, c) are want[0..2] (a NaN in want: any value), within 4 ulp
void
expect(const char* name,
       Conversion f,
       float a,
       float b,
       float c,
       float w0,
       float w1,
       float w2)
{
    float out[3];
    f(a, b, c, &out[0], &out[1], &out[2]);
    const float want[3] = { w0, w1, w2 };
    for (int k = 0; k < 3; ++k) {
        if ( std::isnan(want[k]) ) {
            continue;
        }
        const long long d = SxNaN::ulpDistance(out[k], want[k]);
        if ( !SxCheck::count( (d >= 0) && (d <= 4) ) ) {
            std::printf("FAIL: %s output %d is %.9g, not %.9g\n", describe(name, a, b, c).c_str(), k, out[k], want[k]);
        }
    }
}

// g(f(c)) gives c back within ulps units of 2^-23 x max(1, |c|), the colour's largest channel, for colours in [lo, hi];
// prints the largest difference
void
roundTrip(const char* name,
          Conversion f,
          Conversion g,
          float lo,
          float hi,
          double ulps)
{
    double largest = 0.;
    const int n = 9;
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j < n; ++j) {
            for (int k = 0; k < n; ++k) {
                const float c[3] = { lo + (hi - lo) * i / (n - 1), lo + (hi - lo) * j / (n - 1),
                                     lo + (hi - lo) * k / (n - 1) };
                float t[3], back[3];
                f(c[0], c[1], c[2], &t[0], &t[1], &t[2]);
                g(t[0], t[1], t[2], &back[0], &back[1], &back[2]);
                const double scale = 0x1p-23 * (std::max)( { 1.f, std::abs(c[0]), std::abs(c[1]), std::abs(c[2]) } );
                double d = 0.;
                for (int m = 0; m < 3; ++m) {
                    d = (std::max)( d, std::abs( static_cast<double>(back[m]) - c[m] ) / scale );
                }
                largest = (std::max)(largest, d);
                if ( SxCheck::fails( !(d <= ulps) ) ) {
                    std::printf("FAIL: round trip %s of (%.9g, %.9g, %.9g) gives (%.9g, %.9g, %.9g)\n", name, c[0],
                                c[1], c[2], back[0], back[1], back[2]);
                }
            }
        }
    }
    std::printf("round trip %s: largest difference %.3g ulp\n", name, largest);
}

// the scale of a pixel: its largest finite channel, of the input colour or of the expected outputs. An output that
// nearly cancels (a colour difference, a matrix row near 0) has the rounding error of the colour, not its own: the
// vectorized row and the scalar function may fuse different products (-ffp-contract=fast, GCC's default), and differ
// by many ulp of such an output but by less than one ulp of the colour.
float
pixelScale(const float* in,
           const float* want,
           int nOutputs)
{
    float scale = 0.f;
    for (int k = 0; k < 3; ++k) {
        if ( std::isfinite(in[k]) ) {
            scale = (std::max)( scale, std::abs(in[k]) );
        }
    }
    for (int k = 0; k < nOutputs; ++k) {
        if ( std::isfinite(want[k]) ) {
            scale = (std::max)( scale, std::abs(want[k]) );
        }
    }

    return scale;
}

// the same output within 4 ulp of the pixel's scale (pixelScale) where both are finite; the same infinity, or NaN
// where the other is NaN, otherwise
bool
sameOutput(float a,
           float b,
           float scale)
{
    if ( std::isnan(a) || std::isnan(b) ) {
        return std::isnan(a) && std::isnan(b);
    }
    if ( !std::isfinite(a) || !std::isfinite(b) ) {
        return a == b;
    }
    const float ulp = std::nextafter(scale, INFINITY) - scale;

    return std::abs(static_cast<double>(a) - b) <= 4. * ulp;
}

// Color::convertRow<Conversion, nComponents> gives the output of the per-pixel function on a row that mixes finite colours
// with infinite and NaN channels (so that its NaN repair runs inside the row), and copies the alpha of RGBA pixels
template <class Conversion, int nComponents, class Pixel>
void
rowMatchesPixels(const char* name,
                 Pixel pixel)
{
    const float values[] = { 0.25f, inf, -0.5f, -inf, 2.f, 0.f, NAN, 0.75f, -0.f, 1e30f };
    const int nValues = sizeof(values) / sizeof(values[0]);
    const int n = 2 * nValues * nValues;
    constexpr int outStride = (Conversion::nOutputs == 1) ? 1 : nComponents;
    float in[n * nComponents], out[n * outStride];
    for (int i = 0; i < n; ++i) {
        // mostly finite pixels, an infinite or NaN channel in about one pixel of three
        const bool special = (i % 3 == 1);
        in[i * nComponents] = special ? values[i % nValues] : 0.1f * (i % 7);
        in[i * nComponents + 1] = special ? values[(i / nValues) % nValues] : 0.05f * (i % 11);
        in[i * nComponents + 2] = 0.03f * (i % 13) - 0.1f;
        if constexpr (nComponents == 4) {
            in[i * nComponents + 3] = 0.5f + i;
        }
    }
    OFX::Color::convertRow<Conversion, nComponents>(in, out, n);
    for (int i = 0; i < n; ++i) {
        const float* p = in + i * nComponents;
        const float* q = out + i * outStride;
        float want[3];
        if constexpr (Conversion::nOutputs == 1) {
            want[0] = pixel(p[0], p[1], p[2]);
        } else {
            pixel(p[0], p[1], p[2], &want[0], &want[1], &want[2]);
        }
        const float scale = pixelScale(p, want, Conversion::nOutputs);
        for (int k = 0; k < Conversion::nOutputs; ++k) {
            if ( SxCheck::fails( !sameOutput(q[k], want[k], scale) ) ) {
                std::printf("FAIL: convertRow<%s, %d> of (%g, %g, %g): output %d is %.9g, not %.9g\n", name,
                            nComponents, p[0], p[1], p[2], k, q[k], want[k]);
            }
        }
        if ( (Conversion::nOutputs == 3) && (nComponents == 4) && SxCheck::fails(q[3] != p[3]) ) {
            std::printf("FAIL: convertRow<%s, 4> doesn't copy the alpha %g\n", name, p[3]);
        }
    }
}

// the last pixel of a row (the last, partial, block of convertRow, or the last floats of its NaN test) is repaired:
// finite pixels, then one whose plain formula gives NaN (an infinite grey included, for the grey rule), for rows of
// every length up to two blocks and one pixel
template <class Conversion, int nComponents, class Pixel>
void
rowTailIsRepaired(const char* name,
                  Pixel pixel)
{
    constexpr int outStride = (Conversion::nOutputs == 1) ? 1 : nComponents;
    constexpr int maxN = 2 * (64 * nComponents / outStride) + 1; // two blocks of convertRow and one pixel
    const float lasts[][3] = { { inf, -inf, inf }, { inf, inf, inf }, { -inf, -inf, -inf }, { -inf, inf, inf },
                               { inf, inf, -inf } };
    float in[maxN * nComponents], out[maxN * outStride];
    bool tested = false;
    for (const auto& last : lasts) {
        // only a pixel whose plain formula gives NaN tests the repair
        float plain[3] = { 0.f, 0.f, 0.f };
        if constexpr (Conversion::nOutputs == 1) {
            plain[0] = Conversion{}(last[0], last[1], last[2]);
        } else {
            Conversion{}(&plain[0], &plain[1], &plain[2], last[0], last[1], last[2]);
        }
        if ( !std::isnan(plain[0]) && !std::isnan(plain[1]) && !std::isnan(plain[2]) ) {
            continue;
        }
        float want[3];
        if constexpr (Conversion::nOutputs == 1) {
            want[0] = pixel(last[0], last[1], last[2]);
        } else {
            pixel(last[0], last[1], last[2], &want[0], &want[1], &want[2]);
        }
        const float scale = pixelScale(last, want, Conversion::nOutputs);
        for (int n = 1; n <= maxN; ++n) {
            for (int i = 0; i < n * nComponents; ++i) {
                in[i] = 0.01f * (i % 17);
            }
            for (int k = 0; k < 3; ++k) {
                in[(n - 1) * nComponents + k] = last[k];
            }
            OFX::Color::convertRow<Conversion, nComponents>(in, out, n);
            const float* q = out + (n - 1) * outStride;
            for (int k = 0; k < Conversion::nOutputs; ++k) {
                if ( SxCheck::fails( !sameOutput(q[k], want[k], scale) ) ) {
                    std::printf("FAIL: convertRow<%s, %d> of %d pixels, the last (%g, %g, %g): output %d is %.9g, "
                                "not %.9g\n",
                                name, nComponents, n, last[0], last[1], last[2], k, q[k], want[k]);
                }
            }
        }
        tested = true;
    }
    if ( SxCheck::fails(!tested) ) {
        std::printf("FAIL: rowTailIsRepaired<%s>: no last pixel gives NaN in the plain formula\n", name);
    }
}

// pixel is the public per-pixel function of Conversion (rgb709_to_y, rgb_to_ycbcr601, ...), which the repair of
// convertRow must reproduce
template <class Conversion, class Pixel>
void
rowMatchesPixels(const char* name,
                 Pixel pixel)
{
    rowMatchesPixels<Conversion, 3>(name, pixel);
    rowMatchesPixels<Conversion, 4>(name, pixel);
    rowTailIsRepaired<Conversion, 3>(name, pixel);
    rowTailIsRepaired<Conversion, 4>(name, pixel);
}
} // namespace

int
main()
{
    const float nan = NAN; // any value
    const float values[] = { inf, -inf, 0.f, -0.f, 0.5f, -0.5f, 2.f };

    // no NaN from inputs that are not NaN
    for (const NamedConversion& c : kConversions) {
        for (const float a : values) {
            for (const float b : values) {
                for (const float d : values) {
                    if ( !std::isinf(a) && !std::isinf(b) && !std::isinf(d) ) {
                        continue;
                    }
                    float out[3];
                    c.f(a, b, d, &out[0], &out[1], &out[2]);
                    if ( SxCheck::fails( std::isnan(out[0]) || std::isnan(out[1]) || std::isnan(out[2]) ) ) {
                        std::printf( "FAIL: %s is (%g, %g, %g)\n", describe(c.name, a, b, d).c_str(), out[0], out[1],
                                     out[2] );
                    }
                }
            }
        }
    }
    // NaN inputs, with infinite ones: the outputs may be NaN, but the limits are not computed (MergeLimit asserts that
    // its value is not NaN)
    const float withNaN[] = { NAN, inf, -inf, 0.5f };
    for (const NamedConversion& c : kConversions) {
        for (const float a : withNaN) {
            for (const float b : withNaN) {
                for (const float d : withNaN) {
                    float out[3];
                    c.f(a, b, d, &out[0], &out[1], &out[2]);
                }
            }
        }
    }
    // a NaN channel that min and max leave out (std::min and std::max keep their first argument against a NaN):
    // rgb_to_hsl fixedOutOfRange keeps the formula's NaN hue, with the s and l of the other two channels
    const struct { float r, g, b, s, l; } nanHue[] = {
        { 0.5f, NAN, 0.2f, 0.3f / 0.7f, 0.35f }, { 0.f, NAN, 1.f, 1.f, 0.5f }, { 0.f, 1.f, NAN, 1.f, 0.5f },
    };
    for (const auto& c : nanHue) {
        float h, sat, l;
        hslFixed(c.r, c.g, c.b, &h, &sat, &l);
        const long long ds = SxNaN::ulpDistance(sat, c.s);
        const long long dl = SxNaN::ulpDistance(l, c.l);
        if ( !SxCheck::count( std::isnan(h) && (ds >= 0) && (ds <= 4) && (dl >= 0) && (dl <= 4) ) ) {
            std::printf("FAIL: %s is (%g, %g, %g), not (nan, %g, %g)\n",
                        describe("rgb_to_hsl fixedOutOfRange", c.r, c.g, c.b).c_str(), h, sat, l, c.s, c.l);
        }
    }
    // finite values whose max - min, or a matrix row, overflows
    const float big = 3e38f;
    for (const NamedConversion& c : kConversions) {
        float out[3];
        c.f(big, big, -big, &out[0], &out[1], &out[2]);
        if ( SxCheck::fails( std::isnan(out[0]) || std::isnan(out[1]) || std::isnan(out[2]) ) ) {
            std::printf( "FAIL: %s is (%g, %g, %g)\n", describe(c.name, big, big, -big).c_str(), out[0], out[1],
                         out[2] );
        }
    }

    // HSV: the hue and saturation of the direction, v the max
    expect("rgb_to_hsv", rgb_to_hsv, inf, 0.5f, 0.25f, 0.f, 1.f, inf);
    expect("rgb_to_hsv", rgb_to_hsv, inf, inf, 0.25f, 1.f / 6, 1.f, inf);
    expect("rgb_to_hsv", rgb_to_hsv, -inf, inf, 0.25f, 5.f / 12, 2.f, inf);
    expect("rgb_to_hsv", rgb_to_hsv, inf, inf, inf, 0.f, 0.f, inf);
    expect("rgb_to_hsv", rgb_to_hsv, -inf, -inf, -inf, 0.f, 0.f, -inf);
    expect("rgb_to_hsv", rgb_to_hsv, -inf, 0.5f, 0.25f, 0.5f, inf, 0.5f);
    expect("rgb_to_hsv", rgb_to_hsv, -inf, 0.f, 0.f, 0.f, 0.f, 0.f);
    expect("rgb_to_hsv", rgb_to_hsv, 0.f, -inf, inf, 2.f / 3 + 1.f / 12, 2.f, inf); // max b, (r - g) / 2 M = 1/2
    expect("rgb_to_hsv", rgb_to_hsv, big, big, -big, 1.f / 6, 2.f, big); // overflowed max - min: the colour halved
    // inf * 0 is 0: an infinite red; an infinite saturation with v = 0 is black
    expect("hsv_to_rgb", hsvNoWrap, 0.f, 1.f, inf, inf, 0.f, 0.f);
    expect("hsv_to_rgb", hsvNoWrap, 0.f, inf, 0.f, 0.f, 0.f, 0.f);
    expect("hsv_to_rgb", hsvNoWrap, 1.f / 3, 1.f, -inf, 0.f, -inf, 0.f);

    // HSL: l is the limit of (min + max) / 2, h that of the direction
    expect("rgb_to_hsl fixedOutOfRange", hslFixed, -inf, inf, 0.25f, 5.f / 12, nan, 0.f);
    expect("rgb_to_hsl fixedOutOfRange", hslFixed, inf, 0.5f, 0.25f, 0.f, nan, inf);
    expect("rgb_to_hsl fixedOutOfRange", hslFixed, inf, inf, 0.25f, 1.f / 6, nan, inf);
    expect("rgb_to_hsl fixedOutOfRange", hslFixed, inf, inf, inf, 0.f, 0.f, inf);
    expect("rgb_to_hsl fixedOutOfRange", hslFixed, big, big, -big, 1.f / 6, nan, 0.f);
    expect("rgb_to_hsl", hslOld, -inf, inf, 0.25f, nan, nan, 0.f);
    expect("rgb_to_hsl", hslOld, inf, inf, 0.5f, 2.f / 3, nan, inf); // 4 + (r - g) / delta, r - g = M - M = 0
    // l = inf and s = 1: v = l + s - l s = 1, p = 2 l - v = inf
    expect("hsl_to_rgb", hslNoWrap, 0.f, 1.f, inf, 1.f, inf, inf);
    expect("hsl_to_rgb", hslNoWrap, 0.f, 0.5f, inf, inf, inf, inf);
    // v sv f is (v - p) f (sector 1, f = 1/2): s = 2 gives v = 2 - M, p = 3 M, q = v - (v - p) f = M; and 0 where v
    // is 0
    // (s = -1 and l = -inf: v = l (1 + s) = 0, so that q = v = 0)
    expect("hsl_to_rgb", hslNoWrap, 0.25f, 2.f, inf, inf, -inf, inf);
    expect("hsl_to_rgb", hslNoWrap, 0.25f, -1.f, -inf, 0.f, 0.f, -inf);

    // HSI: i is the limit of the sum / 3, h and s those of the direction
    expect("rgb_to_hsi", rgb_to_hsi, inf, -inf, 0.25f, 11.f / 12, inf, 0.25f / 3);
    expect("rgb_to_hsi", rgb_to_hsi, inf, -inf, -0.25f, 11.f / 12, 0.f, -0.25f / 3);
    expect("rgb_to_hsi", rgb_to_hsi, inf, inf, -inf, 1.f / 6, 4.f, inf);
    expect("rgb_to_hsi", rgb_to_hsi, inf, inf, inf, 0.f, 0.f, inf);
    expect("rgb_to_hsi", rgb_to_hsi, inf, inf, 0.25f, 1.f / 6, 1.f, inf);
    expect("rgb_to_hsi", rgb_to_hsi, inf, 0.5f, 0.25f, 0.f, 1.f, inf);
    expect("rgb_to_hsi", rgb_to_hsi, -inf, 0.5f, 0.25f, 0.5f, 0.f, -inf);
    // finite channels that differ by more than about 1.8e19 (den2 overflows) or whose sum overflows
    expect("rgb_to_hsi", rgb_to_hsi, 1e20f, 0.f, 0.f, 0.f, 1.f, 1e20f / 3);
    expect("rgb_to_hsi", rgb_to_hsi, 1e20f, 1e20f, 0.f, 1.f / 6, 1.f, 2e20f / 3);
    expect("rgb_to_hsi", rgb_to_hsi, 0.f, 1e20f, 5e19f, 5.f / 12, 1.f, 5e19f);
    expect("rgb_to_hsi", rgb_to_hsi, big, big, -big, 1.f / 6, 4.f, 1e38f);
    expect("rgb_to_hsi", rgb_to_hsi, big, big, big, 0.f, 0.f, big);
    // a = i (1 - s) is 0 for i = inf, s = 1 (G = 3 i - R - B, whose weight of M is 0 there, keeps the rounding of
    // cos(h) / cos(1/6 - h): any value); an infinite hue is hue 0
    expect("hsi_to_rgb", hsiNoWrap, 0.f, 1.f, inf, inf, nan, 0.f);
    expect("hsi_to_rgb", hsiNoWrap, inf, 0.f, 0.5f, 0.5f, 0.5f, 0.5f);
    expect("hsi_to_rgb", hsiNoWrap, -inf, 1.f, 0.5f, 1.5f, 0.f, 0.f);

    // Y'CbCr, Y'PbPr, Y'UV: the limits along the ray, and an infinite grey has the colour differences of black
    for (const float g : { inf, -inf }) {
        expect("rgb_to_ycbcr601", rgb_to_ycbcr601, g, g, g, g, 128 / 255.f, 128 / 255.f);
        expect("rgb_to_ycbcr709", rgb_to_ycbcr709, g, g, g, g, 128 / 255.f, 128 / 255.f);
        expect("rgb_to_ypbpr601", rgb_to_ypbpr601, g, g, g, g, 0.f, 0.f);
        expect("rgb_to_ypbpr709", rgb_to_ypbpr709, g, g, g, g, 0.f, 0.f);
        expect("rgb_to_ypbpr2020", rgb_to_ypbpr2020, g, g, g, g, 0.f, 0.f);
        expect("rgb_to_yuv601", rgb_to_yuv601, g, g, g, g, 0.f, 0.f);
        expect("rgb_to_yuv709", rgb_to_yuv709, g, g, g, g, 0.f, 0.f);
    }
    expect("rgb_to_ycbcr601", rgb_to_ycbcr601, inf, 0.5f, 0.25f, inf, -inf, inf);
    expect("rgb_to_ycbcr709", rgb_to_ycbcr709, inf, inf, 0.25f, inf, -inf, inf);
    expect("rgb_to_ypbpr601", rgb_to_ypbpr601, inf, 0.5f, 0.25f, inf, -inf, inf);
    expect("rgb_to_ypbpr709", rgb_to_ypbpr709, inf, 0.5f, 0.25f, inf, -inf, inf);
    expect("rgb_to_ypbpr2020", rgb_to_ypbpr2020, inf, 0.5f, 0.25f, inf, -inf, inf);
    expect("rgb_to_ypbpr709", rgb_to_ypbpr709, -inf, inf, 0.25f, inf, -inf, -inf); // Kg > Kr: the luma is +inf
    expect("rgb_to_yuv709", rgb_to_yuv709, 0.5f, inf, inf, inf, inf, -inf);
    // the inverses: the larger weight wins
    expect("ycbcr_to_rgb601", ycbcr_to_rgb601, inf, 0.5f, -inf, -inf, inf, inf); // r: 1.164 M - 1.596 M
    expect("ycbcr_to_rgb709", ycbcr_to_rgb709, inf, -inf, 0.5f, inf, inf, -inf);
    expect("ypbpr_to_rgb601", ypbpr_to_rgb601, inf, -inf, 0.f, inf, inf, -inf);
    expect("ypbpr_to_rgb709", ypbpr_to_rgb709, inf, 0.f, -inf, -inf, inf, inf);
    expect("yuv_to_rgb601", yuv_to_rgb601, inf, -inf, 0.f, inf, inf, -inf);

    // XYZ: the larger weight wins, a zero coefficient ignores its infinite channel
    expect("rgb709_to_xyz", rgb709_to_xyz<float>, inf, -inf, 0.f, inf, -inf, -inf);
    expect("xyz_to_rgb709", xyz_to_rgb709<float>, inf, inf, inf, inf, inf, inf);
    {
        float x, y, z;
        rgb2020_to_xyz(inf, 0.5f, 0.25f, &x, &y, &z);
        SxCheck::check(z == (float)(0.0280726931 * 0.5f + 1.060985058 * 0.25f),
                       "rgb2020_to_xyz(inf, 0.5, 0.25): Z ignores the infinite R (coefficient 0)");
        rgbACESAP0_to_xyz(0.5f, inf, 0.25f, &x, &y, &z);
        SxCheck::check(x == (float)(0.9525523959 * 0.5f + 0.0000936786 * 0.25f) && (z == (float)(1.0088251844 * 0.25f)),
                       "rgbACESAP0_to_xyz(0.5, inf, 0.25): X and Z ignore the infinite G (coefficient 0)");
        xyz_to_rgbACESAP0(0.5f, 0.25f, inf, &x, &y, &z);
        SxCheck::check( (x == -inf) && (y == inf) && (z == inf), "xyz_to_rgbACESAP0(0.5, 0.25, inf)" );
        xyz_to_rgbACESAP0(inf, 0.25f, 0.5f, &x, &y, &z);
        SxCheck::check(z == (float)(0.9912520182 * 0.5f),
                       "xyz_to_rgbACESAP0(inf, 0.25, 0.5): B ignores X (coefficient 0)");
        // the double instantiation, used by openfx-misc's PIK
        double dx, dy, dz;
        rgb709_to_xyz<double>(INFINITY, -INFINITY, 0., &dx, &dy, &dz);
        SxCheck::check( (dx == INFINITY) && (dy == -INFINITY) && (dz == -INFINITY),
                        "rgb709_to_xyz<double>(inf, -inf, 0)" );
    }

    // Lab: L = +-inf, and a, b are 0 where the f values are the same infinity (the convention of xyz_to_lab)
    expect("rgb709_to_lab", rgb709_to_lab, inf, 0.5f, 0.25f, inf, 0.f, 0.f);
    expect("rgb709_to_lab", rgb709_to_lab, inf, inf, inf, inf, 0.f, 0.f);
    expect("xyz_to_lab", xyz_to_lab, inf, -inf, inf, -inf, inf, -inf);
    expect("lab_to_rgb709", lab_to_rgb709, inf, 0.f, 0.f, inf, inf, inf);
    expect("lab_to_xyz", lab_to_xyz, inf, 0.f, inf, inf, inf, inf); // cz = M / 116 - M / 200
    expect("lab_to_xyz", lab_to_xyz, inf, -inf, 0.f, inf, inf, inf); // cx = -M / 500 + M / 116

    // the luminances: opposite infinities of the same weight cancel, otherwise the larger weight wins
    expect("luminance Average", luminanceOf<OFX::eLuminanceMathAverage>, inf, -inf, 0.25f, 0.25f / 3, nan, nan);
    expect("luminance Ccir601", luminanceOf<OFX::eLuminanceMathCcir601>, inf, -inf, 0.f, -inf, nan, nan);
    expect("luminance Rec709", luminanceOf<OFX::eLuminanceMathRec709>, -inf, 0.f, inf, -inf, nan, nan);
    expect("luminance ACESAP0", luminanceOf<OFX::eLuminanceMathACESAP0>, 0.f, inf, inf, inf, nan, nan);
    expect("rec709Luminance", rec709LuminanceOf, inf, inf, -inf, inf, nan, nan);
    expect("rec709Luminance", rec709LuminanceOf, inf, -inf, 0.25f, -inf, nan, nan);

    // finite round trips
    // HSV and HSL: the hue, divided by 6 and multiplied back, loses up to 6 ulp (as before infinite colours were
    // handled: the finite outputs are unchanged)
    roundTrip("hsv", rgb_to_hsv, hsvWrap, 0.f, 1.f, 8.);
    roundTrip("hsv above 1", rgb_to_hsv, hsvWrap, 0.f, 4.f, 8.);
    roundTrip("hsl", hslFixed, hslWrap, 0.f, 1.f, 8.);
    roundTrip("ypbpr601", rgb_to_ypbpr601, ypbpr_to_rgb601, -0.5f, 2.f, 4.);
    roundTrip("ypbpr709", rgb_to_ypbpr709, ypbpr_to_rgb709, -0.5f, 2.f, 4.);
    roundTrip("ypbpr2020", rgb_to_ypbpr2020, ypbpr_to_rgb2020, -0.5f, 2.f, 4.);
    roundTrip("ypbpr709 exact", rgbToYPbPr709Exact, yPbPrToRGB709Exact, -0.5f, 2.f, 4.);
    roundTrip("xyz 2020", rgb2020_to_xyz<float>, xyz_to_rgb2020<float>, -0.5f, 2.f, 4.);
    roundTrip("lab", xyz_to_lab, lab_to_xyz, 0.f, 1.f, 4.);

    // the row conversions give the per-pixel functions' output
    rowMatchesPixels<Rgb709ToY>("Rgb709ToY", rgb709_to_y<float>);
    rowMatchesPixels<Rgb2020ToY>("Rgb2020ToY", rgb2020_to_y<float>);
    rowMatchesPixels<RgbACESAP0ToY>("RgbACESAP0ToY", rgbACESAP0_to_y<float>);
    rowMatchesPixels<RgbACESAP1ToY>("RgbACESAP1ToY", rgbACESAP1_to_y<float>);
    rowMatchesPixels<Rec709Luminance>("Rec709Luminance", rec709LuminanceOfFloat);
    rowMatchesPixels<RgbToYCbCr601>("RgbToYCbCr601", rgb_to_ycbcr601);
    rowMatchesPixels<YCbCrToRgb601>("YCbCrToRgb601", ycbcr_to_rgb601);
    rowMatchesPixels<RgbToYCbCr709>("RgbToYCbCr709", rgb_to_ycbcr709);
    rowMatchesPixels<YCbCrToRgb709>("YCbCrToRgb709", ycbcr_to_rgb709);
    rowMatchesPixels<RgbToYPbPr601>("RgbToYPbPr601", rgb_to_ypbpr601);
    rowMatchesPixels<YPbPrToRgb601>("YPbPrToRgb601", ypbpr_to_rgb601);
    rowMatchesPixels<RgbToYPbPr709>("RgbToYPbPr709", rgb_to_ypbpr709);
    rowMatchesPixels<YPbPrToRgb709>("YPbPrToRgb709", ypbpr_to_rgb709);
    rowMatchesPixels<RgbToYPbPr2020>("RgbToYPbPr2020", rgb_to_ypbpr2020);
    rowMatchesPixels<YPbPrToRgb2020>("YPbPrToRgb2020", ypbpr_to_rgb2020);
    rowMatchesPixels<RgbToYuv601>("RgbToYuv601", rgb_to_yuv601);
    rowMatchesPixels<YuvToRgb601>("YuvToRgb601", yuv_to_rgb601);
    rowMatchesPixels<RgbToYuv709>("RgbToYuv709", rgb_to_yuv709);
    rowMatchesPixels<YuvToRgb709>("YuvToRgb709", yuv_to_rgb709);
    rowMatchesPixels<RgbToYPbPr709Exact>("RgbToYPbPr709Exact", rgbToYPbPr709Exact);
    rowMatchesPixels<YPbPrToRgb709Exact>("YPbPrToRgb709Exact", yPbPrToRGB709Exact);
    rowMatchesPixels<Rgb709ToXyz>("Rgb709ToXyz", rgb709_to_xyz<float>);
    rowMatchesPixels<XyzToRgb709>("XyzToRgb709", xyz_to_rgb709<float>);
    rowMatchesPixels<Rgb2020ToXyz>("Rgb2020ToXyz", rgb2020_to_xyz<float>);
    rowMatchesPixels<XyzToRgb2020>("XyzToRgb2020", xyz_to_rgb2020<float>);
    rowMatchesPixels<RgbACESAP0ToXyz>("RgbACESAP0ToXyz", rgbACESAP0_to_xyz<float>);
    rowMatchesPixels<XyzToRgbACESAP0>("XyzToRgbACESAP0", xyz_to_rgbACESAP0<float>);
    rowMatchesPixels<RgbACESAP1ToXyz>("RgbACESAP1ToXyz", rgbACESAP1_to_xyz<float>);
    rowMatchesPixels<XyzToRgbACESAP1>("XyzToRgbACESAP1", xyz_to_rgbACESAP1<float>);

    return SxCheck::summary("lut nonfinite");
}
