// functional_format_resolution: the Format helpers of ofxsFormatResolution.h (#348), the value overload of
// getFormatResolution() and setFormatSizeAndPar(), run on the fake host of common/MockHost.h.
//
// What it checks:
// - getFormatResolution(EParamFormat) gives, for every format, the size and PAR of its label (kParamFormat*Label:
//   "<name> <width>x<height>", then the PAR if it is not 1);
// - getFormatResolution(int) gives the same for every option, and returns false, leaving the size and PAR, for a
//   value that is not an option (-1, eParamFormatCount, 1000, INT_MIN, INT_MAX);
// - setFormatSizeAndPar writes the PAR, then the size, of an option, and writes nothing for another value.
// Why: openfx-misc's generators (Card3D, NoOp, Distortion, Crop, Shadertoy, Reformat) and GeneratorPlugin copied
// the Format handler, which casts the Choice value only once it is known to be an option (casting another value
// is undefined), and writes the PAR before the size.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <climits>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "MockHost.h"

#include "ofxsFormatResolution.h"
#include "ofxsMacros.h" // OVERRIDE

namespace {

int gChecks = 0;
int gFailures = 0;

typedef std::vector<double> V;

void
check(bool ok,
      const char* what,
      int value)
{
    ++gChecks;
    if (!ok) {
        ++gFailures;
        std::printf("FAIL: %s (value %d)\n", what, value);
    }
}

// the labels, in the order of EParamFormat
const char* const kLabels[] = {
    kParamFormatPCVideoLabel, kParamFormatNTSCLabel, kParamFormatPALLabel, kParamFormatNTSC169Label,
    kParamFormatPAL169Label, kParamFormatHD720Label, kParamFormatHDLabel, kParamFormatUHD4KLabel,
    kParamFormat1kSuper35Label, kParamFormat1kCinemascopeLabel, kParamFormat2kSuper35Label,
    kParamFormat2kCinemascopeLabel, kParamFormat2kDCPLabel, kParamFormat4kSuper35Label,
    kParamFormat4kCinemascopeLabel, kParamFormat4kDCPLabel, kParamFormatSquare256Label,
    kParamFormatSquare512Label, kParamFormatSquare1kLabel, kParamFormatSquare2kLabel,
};
static_assert(sizeof(kLabels) / sizeof(kLabels[0]) == OFX::eParamFormatCount, "a label per format");

// the size and PAR of a label: the words after its name
bool
parseLabel(const char* label,
           int* w,
           int* h,
           double* par)
{
    const char* sizeWord = std::strchr(label, ' ');
    if (!sizeWord) {
        return false;
    }
    *par = 1.;
    const int n = std::sscanf(sizeWord, " %dx%d %lf", w, h, par);

    return n >= 2;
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
} // namespace

int
main()
{
    for (int v = 0; v < OFX::eParamFormatCount; ++v) {
        int lw = 0, lh = 0;
        double lpar = 0.;
        check(parseLabel(kLabels[v], &lw, &lh, &lpar), "the label has a size", v);
        int w = -1, h = -1;
        double par = -1.;
        OFX::getFormatResolution(static_cast<OFX::EParamFormat>(v), &w, &h, &par);
        check(w == lw && h == lh && par == lpar, "the format's size and PAR are its label's", v);
        int iw = -1, ih = -1;
        double ipar = -1.;
        check(OFX::getFormatResolution(v, &iw, &ih, &ipar) && iw == w && ih == h && ipar == par,
              "an option's value gives its format", v);
    }
    for (int v : { -1, (int)OFX::eParamFormatCount, 1000, INT_MIN, INT_MAX }) {
        int w = 7, h = 8;
        double par = 9.;
        check(!OFX::getFormatResolution(v, &w, &h, &par) && w == 7 && h == 8 && par == 9.,
              "a value that is not an option leaves the size and PAR", v);
    }

    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;
    SxMock::Effect mock(&host);
    mock.addClip(kOfxImageEffectOutputClipName);
    mock.addParam("size", kOfxParamTypeInteger2D, V{720., 576.});
    mock.addParam("par", kOfxParamTypeDouble, V{16. / 15.});
    TestEffect effect( mock.handle() );
    OFX::Int2DParam* size = effect.fetchInt2DParam("size");
    OFX::DoubleParam* par = effect.fetchDoubleParam("par");
    for (int v : { (int)OFX::eParamFormatNTSC, (int)OFX::eParamFormat2kCinemascope, -1, (int)OFX::eParamFormatCount, 1000 }) {
        host.writes.clear();
        OFX::setFormatSizeAndPar(v, *size, *par);
        int w = 0, h = 0;
        double p = 0.;
        if ( OFX::getFormatResolution(v, &w, &h, &p) ) {
            check(host.writes.size() == 2 &&
                  host.writes[0].param == "par" && host.writes[0].value == V{p} &&
                  host.writes[1].param == "size" && host.writes[1].value == V{(double)w, (double)h},
                  "an option writes its PAR, then its size", v);
        } else {
            check(host.writes.empty(), "a value that is not an option writes nothing", v);
        }
    }
    SxMock::currentHost() = NULL;
    std::printf("format resolution: %d checks, %d failed\n", gChecks, gFailures);

    return gFailures ? 1 : 0;
}
