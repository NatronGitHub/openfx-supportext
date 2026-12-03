// functional_multiplane_disconnected: the channel that MultiPlaneEffect's getPlaneNeeded selects from a
// disconnected optional clip (#326), run through the real getPlaneNeeded of a minimal subclass on the
// fake host of common/MockHost.h, with an input channel selector on two clips, A and B, as Shuffle's.
//
// What it checks:
// - every channel of a disconnected clip is the constant 0, whatever components the host reports for
//   it: None ("implying a clip is unconnected", kOfxImageEffectPropComponents), or RGB or RGBA, since
//   "Optional input clips can always have their component types remapped" (ofxClipPreferences.rst)
//   and Natron gives a disconnected optional clip another input's components. This holds for Color.A,
//   Color.R and for a plane that isn't built in;
// - the constant options 0 and 1 are kept with a disconnected clip;
// - a connected clip is unchanged: Color.A of an RGB clip is 1, Color.R is channel 0 of the Color
//   plane, Color.A of an RGBA clip is channel 3.
//
// Why: before #326 the selector compared the channel with the clip's component count only, so the
// Color.A of a disconnected clip that reports fewer than 4 components read 1, and Shuffle gave an
// opaque output for a disconnected input, which the spec says is "black and transparent"
// (clipGetImage).
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <cstdio>
#include <string>
#include <vector>

#include "MockHost.h"

#include "ofxsMultiPlane.h"

namespace {

int gChecks = 0;
int gFailures = 0;

typedef std::vector<double> V;
typedef OFX::MultiPlane::MultiPlaneEffect MPE;

const char* const kSelector = "channel";

// a multi-plane effect with one input channel selector on the A and B clips
class TestEffect
    : public MPE
{
public:
    explicit TestEffect(OfxImageEffectHandle handle)
        : MPE(handle)
    {
        FetchChoiceParamOptions args = FetchChoiceParamOptions::createFetchChoiceParamOptionsForInputChannel();
        args.dependsClips.push_back( fetchClip("A") );
        args.dependsClips.push_back( fetchClip("B") );
        fetchDynamicMultiplaneChoiceParameter(kSelector, args);
        onAllParametersFetched();
    }

private:
    void render(const OFX::RenderArguments& /*args*/) OVERRIDE {}
};

struct Case
{
    const char* id;
    bool connected; // B is connected
    const char* components; // the components the host reports for B
    const char* option; // the selected option's label
    MPE::GetPlaneNeededRetCodeEnum expected;
    int channel; // the channel index expected with eGetPlaneNeededRetCodeReturnedChannelInPlane
};

void
runCase(const Case& c)
{
    SxMock::Effect mock(NULL);
    mock.props.s[kOfxImageEffectPropContext] = { kOfxImageEffectContextGeneral };
    mock.addClip(kOfxImageEffectOutputClipName);
    mock.addClip("A");
    SxMock::Props& b = mock.addClip("B");
    b.i[kOfxImageClipPropConnected] = { c.connected ? 1 : 0 };
    b.s[kOfxImageEffectPropComponents] = { c.components };
    // the menu has the selected option only (its label, as a host without kOfxParamPropChoiceEnum shows it)
    SxMock::Param& selector = mock.addParam(kSelector, kOfxParamTypeChoice, V{0.});
    selector.props.s[kOfxParamPropChoiceOption] = { c.option };
    TestEffect effect( mock.handle() );

    OFX::Clip* clip = NULL;
    OFX::MultiPlane::ImagePlaneDesc plane;
    int channel = -1;
    const MPE::GetPlaneNeededRetCodeEnum got = effect.getPlaneNeeded(kSelector, &clip, &plane, &channel);
    ++gChecks;
    if (got != c.expected) {
        ++gFailures;
        std::printf("FAIL %s: getPlaneNeeded returned %d, expected %d\n", c.id, (int)got, (int)c.expected);
    } else if ( (got == MPE::eGetPlaneNeededRetCodeReturnedChannelInPlane) &&
                ( (channel != c.channel) || !plane.isColorPlane() || !clip || (clip->name() != "B") ) ) {
        ++gFailures;
        std::printf("FAIL %s: channel %d of %s on %s, expected channel %d of the Color plane on B\n", c.id, channel,
                    plane.getPlaneID().c_str(), clip ? clip->name().c_str() : "no clip", c.channel);
    }
}
} // namespace

int
main()
{
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;
    const MPE::GetPlaneNeededRetCodeEnum k0 = MPE::eGetPlaneNeededRetCodeReturnedConstant0;
    const MPE::GetPlaneNeededRetCodeEnum k1 = MPE::eGetPlaneNeededRetCodeReturnedConstant1;
    const MPE::GetPlaneNeededRetCodeEnum kChannel = MPE::eGetPlaneNeededRetCodeReturnedChannelInPlane;
    const Case cases[] = {
        { "disconnected None, Color.A", false, kOfxImageComponentNone, "B.Color.A", k0, -1 },
        { "disconnected RGB, Color.A", false, kOfxImageComponentRGB, "B.Color.A", k0, -1 },
        { "disconnected RGBA, Color.A", false, kOfxImageComponentRGBA, "B.Color.A", k0, -1 },
        { "disconnected RGB, Color.R", false, kOfxImageComponentRGB, "B.Color.R", k0, -1 },
        { "disconnected RGB, a plane that isn't built in", false, kOfxImageComponentRGB, "B.depth.Z", k0, -1 },
        { "disconnected, constant 0", false, kOfxImageComponentRGB, kMultiPlaneChannelParamOption0, k0, -1 },
        { "disconnected, constant 1", false, kOfxImageComponentRGB, kMultiPlaneChannelParamOption1, k1, -1 },
        { "connected RGB, Color.A", true, kOfxImageComponentRGB, "B.Color.A", k1, -1 },
        { "connected RGB, Color.R", true, kOfxImageComponentRGB, "B.Color.R", kChannel, 0 },
        { "connected RGBA, Color.A", true, kOfxImageComponentRGBA, "B.Color.A", kChannel, 3 },
    };
    for (const Case& c : cases) {
        runCase(c);
    }
    std::printf("multiplane disconnected clip: %d checks, %d failed\n", gChecks, gFailures);

    return gFailures ? 1 : 0;
}
