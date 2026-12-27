// functional_shared_helpers: the helpers that moved from openfx-misc to SupportExt (#475), on the fake host of
// common/MockHost.h for the clip ones.
//
// What it checks:
// - Color::rec709Luminance (ofxsLut.h) is 0.2125 r + 0.7154 g + 0.0721 b computed in double, bit for bit, for
//   double and float arguments (a float result is the double sum rounded once), and is not rgb709_to_y();
//   kParamLuminanceMathOptionRec709Weights is the option ("Rec. 709", its hint, "rec709");
// - mul0 (ofxsNonFinite.h) is a * b, and 0 when either factor is 0, an infinite or NaN other factor included;
// - MergeComponents::pixelInComponents (ofxsMerging.h) gives the input pixel itself when the components are the
//   Output's (or when it is NULL), and otherwise its conversion: an Alpha pixel is (0, 0, 0, a), RGB and XY pixels
//   are opaque (the maximum value: 1, 255 or 65535), an Alpha Output gets the alpha (1 for RGB and XY);
// - MergeComponents::setClipOwnComponents asks for a connected clip's unmapped components when they are RGBA, RGB or
//   Alpha, and for nothing otherwise (XY, None, or an unconnected clip);
// - MergeComponents::inputComponentsDifferFromOutput is true only for a connected clip whose components are not the
//   Output's;
// - ofxsFrameRangeToInts (ofxsAnalysisScope.h) gives ceil(min) and floor(max), clamped to the int range, and
//   first > last for a range without a whole frame;
// - kOfxsCurveColourRed, Green, Blue and Alpha (ofxsParamHelpers.h) are the curve colours of the plug-ins.
// Why: openfx-misc's Saturation, ColorCorrect, Anaglyph and SoftClip (rec709Luminance), Merge, AddMix and KeyMix
// (the components helpers), Grain and Noise (mul0), MinColor and ImageStatistics (ofxsFrameRangeToInts),
// ColorLookup, Crosstalk and Sampler (the curve colours) each had a copy; their renders stay the same bit for bit with
// the SupportExt one, which is the same code.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <climits>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <string>

#include "MockHost.h"
#include "SxCheck.h"

#include "ofxsAnalysisScope.h"
#include "ofxsLut.h"
#include "ofxsMacros.h" // OVERRIDE
#include "ofxsMerging.h"
#include "ofxsNonFinite.h"
#include "ofxsParamHelpers.h"

using SxCheck::check;
using SxCheck::sameBits;

namespace {

void
checkRec709Luminance()
{
    const double rgb[][3] = {
        { 0., 0., 0. }, { 1., 1., 1. }, { 0.1, 0.5, 0.9 }, { -0.25, 2., 1e-3 }, { 1e30, -3., 7. }, { 0.3, 0.3, 0.3 },
    };
    for (const auto& c : rgb) {
        const double r = c[0], g = c[1], b = c[2];
        const double expected = 0.2125 * r + 0.7154 * g + 0.0721 * b;
        check( sameBits(OFX::Color::rec709Luminance(r, g, b), expected), "rec709Luminance of doubles" );
        const float rf = (float)r, gf = (float)g, bf = (float)b;
        const float expectedf = (float)(0.2125 * rf + 0.7154 * gf + 0.0721 * bf);
        check( sameBits(OFX::Color::rec709Luminance(rf, gf, bf), expectedf), "rec709Luminance of floats, in double" );
    }
    check( OFX::Color::rec709Luminance(0., 1., 0.) == 0.7154, "the green weight is 0.7154" );
    // by hand: 0.2125 * 0.1 + 0.7154 * 0.5 + 0.0721 * 0.9 = 0.02125 + 0.3577 + 0.06489 = 0.44384
    check( std::fabs(OFX::Color::rec709Luminance(0.1, 0.5, 0.9) - 0.44384) <= 1e-15,
           "rec709Luminance(0.1, 0.5, 0.9) is 0.44384" );
    check( OFX::Color::rec709Luminance(0.f, 1.f, 0.f) != OFX::Color::rgb709_to_y(0.f, 1.f, 0.f),
           "not rgb709_to_y()" );
    const char* const option[] = { kParamLuminanceMathOptionRec709Weights };
    check( std::string(option[0]) == "Rec. 709" &&
           std::string(option[1]) == "Use Rec. 709 (0.2125r + 0.7154g + 0.0721b)." &&
           std::string(option[2]) == "rec709",
           "kParamLuminanceMathOptionRec709Weights is the Rec. 709 option" );
}

void
checkMul0()
{
    const double inf = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    check( sameBits(OFX::mul0(0., inf), 0.) && sameBits(OFX::mul0(-inf, 0.), 0.), "mul0: 0 times inf is 0" );
    check( sameBits(OFX::mul0(0., nan), 0.) && sameBits(OFX::mul0(nan, 0.), 0.), "mul0: 0 times NaN is 0" );
    check( sameBits(OFX::mul0(-0., 3.), 0.), "mul0: -0 times 3 is +0" );
    check( sameBits(OFX::mul0(1.5, -2.25), 1.5 * -2.25) && sameBits(OFX::mul0(inf, 2.), inf), "mul0: a * b" );
    check( std::isnan( OFX::mul0(nan, 2.) ), "mul0: NaN times 2 is NaN" );
}

// pixelInComponents of src (srcN components) to N components, against expected
template <class PIX, int N, int maxValue>
void
checkPixel(const PIX* src,
           int srcN,
           const PIX (&expected)[N],
           const char* what)
{
    PIX buf[N];
    const PIX* got = OFX::MergeComponents::pixelInComponents<PIX, N, maxValue>(src, srcN, buf);
    bool ok = (got == ( (srcN == N) ? src : buf ) );
    for (int c = 0; ok && c < N; ++c) {
        ok = (got[c] == expected[c]);
    }
    check(ok, what);
}

void
checkPixelInComponents()
{
    const float rgba[4] = { 0.1f, 0.2f, 0.3f, 0.4f };
    const float rgb[3] = { 0.1f, 0.2f, 0.3f };
    const float xy[2] = { 0.1f, 0.2f };
    const float a[1] = { 0.4f };
    float buf[4];
    check( (OFX::MergeComponents::pixelInComponents<float, 4, 1>(rgba, 4, buf) == rgba), "RGBA to RGBA: itself" );
    check( (OFX::MergeComponents::pixelInComponents<float, 4, 1>(NULL, 1, buf) == NULL), "NULL stays NULL" );
    checkPixel<float, 4, 1>( rgb, 3, { 0.1f, 0.2f, 0.3f, 1.f }, "RGB to RGBA: opaque" );
    checkPixel<float, 4, 1>( xy, 2, { 0.1f, 0.2f, 0.f, 1.f }, "XY to RGBA: opaque, no blue" );
    checkPixel<float, 4, 1>( a, 1, { 0.f, 0.f, 0.f, 0.4f }, "Alpha to RGBA: (0, 0, 0, a)" );
    checkPixel<float, 3, 1>( rgba, 4, { 0.1f, 0.2f, 0.3f }, "RGBA to RGB" );
    checkPixel<float, 3, 1>( a, 1, { 0.f, 0.f, 0.f }, "Alpha to RGB: black" );
    checkPixel<float, 1, 1>( rgba, 4, { 0.4f }, "RGBA to Alpha: the alpha" );
    checkPixel<float, 1, 1>( rgb, 3, { 1.f }, "RGB to Alpha: 1" );
    checkPixel<float, 1, 1>( xy, 2, { 1.f }, "XY to Alpha: 1" );
    checkPixel<float, 2, 1>( rgba, 4, { 0.1f, 0.2f }, "RGBA to XY" );
    const unsigned char rgb8[3] = { 10, 20, 30 };
    checkPixel<unsigned char, 4, 255>( rgb8, 3, { 10, 20, 30, 255 }, "8-bit RGB to RGBA: opaque is 255" );
    const unsigned short a16[1] = { 1000 };
    checkPixel<unsigned short, 1, 65535>( a16, 1, { 1000 }, "16-bit Alpha to Alpha: itself" );
    const unsigned short rgb16[3] = { 1, 2, 3 };
    checkPixel<unsigned short, 1, 65535>( rgb16, 3, { 65535 }, "16-bit RGB to Alpha: 65535" );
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

struct ClipCase
{
    const char* id;
    bool connected;
    const char* unmapped; // the clip's unmapped components
    const char* components; // its components (after the mapping)
    const char* expected; // what setClipOwnComponents asks for, NULL for nothing
    bool differs; // inputComponentsDifferFromOutput, with an RGBA Output
};

void
checkClipCase(const ClipCase& c)
{
    SxMock::Effect mock(NULL);
    mock.props.s[kOfxImageEffectPropContext] = { kOfxImageEffectContextGeneral };
    mock.addClip(kOfxImageEffectOutputClipName);
    SxMock::Props& src = mock.addClip("A");
    src.i[kOfxImageClipPropConnected] = { c.connected ? 1 : 0 };
    src.s[kOfxImageClipPropUnmappedComponents] = { c.unmapped };
    src.s[kOfxImageEffectPropComponents] = { c.components };
    TestEffect effect( mock.handle() );
    OFX::Clip* clip = effect.fetchClip("A");
    OFX::Clip* dst = effect.fetchClip(kOfxImageEffectOutputClipName);

    SxMock::Props out;
    std::map<std::string, std::string> depths, names, pars;
    for (const char* name : { kOfxImageEffectOutputClipName, "A" }) {
        depths[name] = std::string("OfxImageClipPropDepth_") + name;
        names[name] = std::string("OfxImageClipPropComponents_") + name;
        pars[name] = std::string("OfxImageClipPropPAR_") + name;
    }
    OFX::ClipPreferencesSetter setter(OFX::PropertySet( out.handle() ), depths, names, pars);
    OFX::MergeComponents::setClipOwnComponents(setter, *clip);
    const std::string prop = names["A"];
    const size_t set = out.i.size() + out.d.size() + out.s.size() + out.p.size();
    if (c.expected) {
        check( set == 1 && out.s.count(prop) && out.s[prop][0] == c.expected, c.id,
               "setClipOwnComponents asks for the unmapped components" );
    } else {
        check(set == 0, c.id, "setClipOwnComponents asks for nothing");
    }
    check(OFX::MergeComponents::inputComponentsDifferFromOutput(*clip, *dst) == c.differs, c.id,
          "inputComponentsDifferFromOutput");
}

void
checkClipHelpers()
{
    const ClipCase cases[] = {
        { "RGBA", true, kOfxImageComponentRGBA, kOfxImageComponentRGBA, kOfxImageComponentRGBA, false },
        { "RGB, mapped to RGBA", true, kOfxImageComponentRGB, kOfxImageComponentRGBA, kOfxImageComponentRGB, false },
        { "RGB", true, kOfxImageComponentRGB, kOfxImageComponentRGB, kOfxImageComponentRGB, true },
        { "Alpha", true, kOfxImageComponentAlpha, kOfxImageComponentAlpha, kOfxImageComponentAlpha, true },
        { "None", true, kOfxImageComponentNone, kOfxImageComponentNone, NULL, true },
        { "unconnected Alpha", false, kOfxImageComponentAlpha, kOfxImageComponentAlpha, NULL, false },
#ifdef OFX_EXTENSIONS_NATRON
        { "XY", true, kNatronOfxImageComponentXY, kNatronOfxImageComponentXY, NULL, true },
#endif
    };
    for (const ClipCase& c : cases) {
        checkClipCase(c);
    }
}
void
checkFrameRangeToInts()
{
    const double inf = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    struct Case
    {
        double min, max;
        int first, last;
    };
    const Case cases[] = {
        { 1., 10., 1, 10 },
        { 0.5, 9.5, 1, 9 },
        { -2.25, -0.75, -2, -1 },
        { -inf, inf, INT_MIN, INT_MAX },
        { -1e30, 1e30, INT_MIN, INT_MAX },
        { 3.25, 3.75, 4, 3 }, // no whole frame: first > last
        // the empty ranges: a NaN bound, or wholly outside int
        { 1., nan, 1, 0 },
        { nan, 5., 1, 0 },
        { 3e9, 4e9, 1, 0 },
        { -4e9, -3e9, 1, 0 },
        { 3e9, inf, 1, 0 },
        { 2e9, 3e9, 2000000000, INT_MAX }, // partly above: clamped
    };
    for (const Case& c : cases) {
        int first = 0, last = 0;
        OFX::ofxsFrameRangeToInts(OfxRangeD{c.min, c.max}, &first, &last);
        char what[128];
        std::snprintf(what, sizeof(what), "ofxsFrameRangeToInts(%g, %g) = %d, %d, expected %d, %d",
                      c.min, c.max, first, last, c.first, c.last);
        check(first == c.first && last == c.last, what);
    }
}

void
checkCurveColours()
{
    check(OFX::kOfxsCurveColourRed.r == 0.711519527404004 && OFX::kOfxsCurveColourRed.g == 0.164533420851110 &&
          OFX::kOfxsCurveColourRed.b == 0.164533420851110, "the red curve colour");
    check(OFX::kOfxsCurveColourGreen.r == 0. && OFX::kOfxsCurveColourGreen.g == 0.546986106552894 &&
          OFX::kOfxsCurveColourGreen.b == 0., "the green curve colour");
    check(OFX::kOfxsCurveColourBlue.r == 0.288480472595996 && OFX::kOfxsCurveColourBlue.g == 0.288480472595996 &&
          OFX::kOfxsCurveColourBlue.b == 0.835466579148890, "the blue curve colour");
    check(OFX::kOfxsCurveColourAlpha.r == 0.398979 && OFX::kOfxsCurveColourAlpha.g == 0.398979 &&
          OFX::kOfxsCurveColourAlpha.b == 0.398979, "the alpha curve colour");
}
} // namespace

int
main()
{
    SxMock::install();
    checkRec709Luminance();
    checkMul0();
    checkPixelInComponents();
    checkClipHelpers();
    checkFrameRangeToInts();
    checkCurveColours();

    return SxCheck::summary("shared helpers");
}
