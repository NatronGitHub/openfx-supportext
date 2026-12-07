// functional_multiplane: MultiPlaneEffect (ofxsMultiPlane.h) on the fake host of common/MockHost.h, in two
// sections, each with its own minimal subclass (one program, so that ofxsMultiPlane.cpp is compiled once).
//
// 1. The clip components that MultiPlaneEffect's getClipPreferences sets from the output plane selector
// (#246), run through the real getClipPreferences (no dynamic choices, no multi-plane suite: the
// selector's menu is the hard-coded Color plane, RGBA, and its "None" option). A plane that maps to
// other components (3 to RGB, 2 to XY) needs the multi-plane suite or dynamic choices, which the
// fake host doesn't have.
//
// What it checks:
// - in the general context, with a plane selected, the Output clip gets that plane's components,
//   and the selector's source clip is not remapped;
// - in the filter and paint contexts, no clip is remapped: "In all contexts, except for the general
//   context, mandated input clips cannot have their component types remapped, nor can the output"
//   (ofxClipPreferences.rst). The paint context (as the transition and retimer contexts) is stricter:
//   "a plugin cannot change any of the pixel preferences of any of the clips"
//   (ofxImageEffectContexts.rst), although ofxClipPreferences.rst also says that "optional input clips
//   do not have any context specific restrictions on plugin set preferences". MultiPlaneEffect sets
//   none there, which follows both;
// - nothing is set when the selector gives no plane with components: "All planes" checked, a
//   failed lookup (a selected option the menu doesn't have), and "None", which is a plane without
//   components, returned as a plane (only the components check skips it);
// - in every case, no clip preference is set but the expected Output components: no depth, no pixel
//   aspect ratio, and none of the output's own (premultiplication, frame rate, fielding...);
// - an output selector registered without a source clip sets nothing, and doesn't crash.
//
// Why: from 2017 to #246 the base set the components of the selector's first source clip instead of
// the Output clip, in every context, and set a failed or "All planes" selector's clip to None; a
// subclass that relies on the base (WriteOIIO, when its Output Components is hidden) then remapped
// its input.
//
// 2. The channel that MultiPlaneEffect's getPlaneNeeded selects from a disconnected optional clip (#326),
// run through the real getPlaneNeeded, with an input channel selector on two clips, A and B, as Shuffle's.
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
// Prints one line per failed check and one summary line per section, and exits with 0 if all passed.
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "MockHost.h"

#include "ofxsMultiPlane.h"

namespace {

int gChecks = 0;
int gFailures = 0;

typedef std::vector<double> V;

// 1. getClipPreferences and the output plane selector (#246)
namespace clip_prefs {

const char* const kSelector = "outputPlane";

// a multi-plane effect with one output plane selector with a "None" option, on the Source clip unless
// noClips
class TestEffect
    : public OFX::MultiPlane::MultiPlaneEffect
{
public:
    TestEffect(OfxImageEffectHandle handle,
               bool noClips)
        : OFX::MultiPlane::MultiPlaneEffect(handle)
    {
        FetchChoiceParamOptions args = FetchChoiceParamOptions::createFetchChoiceParamOptionsForOutputPlane();
        args.addNoneOption = true;
        if (!noClips) {
            args.dependsClips.push_back( fetchClip(kOfxImageEffectSimpleSourceClipName) );
        }
        fetchDynamicMultiplaneChoiceParameter(kSelector, args);
        onAllParametersFetched();
    }

private:
    void render(const OFX::RenderArguments& /*args*/) OVERRIDE {}
};

struct Case
{
    const char* id;
    const char* context;
    bool allPlanes; // "All planes" checked
    int choice; // the selected option: 0 the Color plane, 1 "None", 2 not in the menu (a failed lookup)
    bool noClips; // the selector has no source clip
    const char* output; // the components expected on Output, NULL for none set
};

void
runCase(const Case& c)
{
    SxMock::Effect mock(NULL);
    mock.props.s[kOfxImageEffectPropContext] = { c.context };
    mock.addClip(kOfxImageEffectOutputClipName);
    mock.addClip(kOfxImageEffectSimpleSourceClipName);
    std::string optionID, optionLabel;
    OFX::MultiPlane::ImagePlaneDesc::getRGBAComponents().getPlaneOption(&optionID, &optionLabel);
    SxMock::Param& selector = mock.addParam(kSelector, kOfxParamTypeChoice, V{(double)c.choice});
    // the Color option is the plane's label, as a host without kOfxParamPropChoiceEnum shows it
    selector.props.s[kOfxParamPropChoiceOption] = { optionLabel, kMultiPlanePlaneParamOptionNone };
    mock.addParam(kMultiPlaneProcessAllPlanesParam, kOfxParamTypeBoolean, V{c.allPlanes ? 1. : 0.});
    TestEffect effect(mock.handle(), c.noClips);

    SxMock::Props out;
    // the property names of each clip's depth, components and pixel aspect ratio in out, as a host gives them
    std::map<std::string, std::string> depths, names, pars;
    for (const char* clip : { kOfxImageEffectOutputClipName, kOfxImageEffectSimpleSourceClipName }) {
        depths[clip] = std::string("OfxImageClipPropDepth_") + clip;
        names[clip] = std::string("OfxImageClipPropComponents_") + clip;
        pars[clip] = std::string("OfxImageClipPropPAR_") + clip;
    }
    OFX::ClipPreferencesSetter setter(OFX::PropertySet( out.handle() ), depths, names, pars);
    effect.getClipPreferences(setter);

    const std::string outputProp = names[kOfxImageEffectOutputClipName];
    const std::string sourceProp = names[kOfxImageEffectSimpleSourceClipName];
    ++gChecks;
    if (c.output) {
        if ( !out.s.count(outputProp) || (out.s[outputProp][0] != c.output) ) {
            ++gFailures;
            std::printf( "FAIL %s: Output components %s, expected %s\n", c.id,
                         out.s.count(outputProp) ? out.s[outputProp][0].c_str() : "not set", c.output );
        }
    } else if ( out.s.count(outputProp) ) {
        ++gFailures;
        std::printf("FAIL %s: Output components set to %s, expected none set\n", c.id, out.s[outputProp][0].c_str());
    }
    ++gChecks;
    if ( out.s.count(sourceProp) ) {
        ++gFailures;
        std::printf("FAIL %s: Source remapped to %s\n", c.id, out.s[sourceProp][0].c_str());
    }
    // nothing else: the setter writes every clip preference into out, as a property of one of these types
    ++gChecks;
    const size_t set = out.i.size() + out.d.size() + out.s.size() + out.p.size();
    if ( set != (c.output ? 1u : 0u) ) {
        ++gFailures;
        std::printf("FAIL %s: %zu clip preferences set, expected %d\n", c.id, set, c.output ? 1 : 0);
    }
}

void
run()
{
    const Case cases[] = {
        { "general, Color plane", kOfxImageEffectContextGeneral, false, 0, false, kOfxImageComponentRGBA },
        { "filter, Color plane", kOfxImageEffectContextFilter, false, 0, false, NULL },
        { "paint, Color plane", kOfxImageEffectContextPaint, false, 0, false, NULL },
        { "general, All planes", kOfxImageEffectContextGeneral, true, 0, false, NULL },
        { "general, None", kOfxImageEffectContextGeneral, false, 1, false, NULL },
        { "general, failed lookup", kOfxImageEffectContextGeneral, false, 2, false, NULL },
        { "general, no source clip", kOfxImageEffectContextGeneral, false, 0, true, NULL },
    };
    for (const Case& c : cases) {
        runCase(c);
    }
}
} // namespace clip_prefs

// 2. getPlaneNeeded and a disconnected clip (#326)
namespace disconnected {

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

void
run()
{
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
}
} // namespace disconnected
} // namespace

int
main()
{
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;
    clip_prefs::run();
    std::printf("multiplane clip preferences: %d checks, %d failed\n", gChecks, gFailures);
    const int checks = gChecks, failures = gFailures;
    disconnected::run();
    std::printf("multiplane disconnected clip: %d checks, %d failed\n", gChecks - checks, gFailures - failures);

    return gFailures ? 1 : 0;
}
