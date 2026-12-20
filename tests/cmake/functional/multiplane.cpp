// functional_multiplane: MultiPlaneEffect (ofxsMultiPlane.h) on the fake host of common/MockHost.h, in three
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
// - an output selector registered without a source clip sets nothing, and doesn't crash;
// - getPlaneNeeded reads "All planes" at the time it is given (#474), with getValueAtTime: render actions must not
//   call getValue ("paramGetValue should only be called from within a kOfxActionInstanceChanged or interact action
//   and never from the render actions (which should always use paramGetValueAtTime)", ofxParam.h). The fake host's
//   checkbox is off at time 0 and on at time 1.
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
//   plane, Color.A of an RGBA clip is channel 3;
// - a connected Alpha-only clip (#245, #465): Color.A is channel 0 of the Color plane (the alpha). By default
//   Color.R, Color.G and Color.B are 0; with setAlphaOnlyRedIsAlpha(true), which the plug-in versions that
//   Natron 2.5.0 projects load set, Color.R is channel 0 (the alpha), as in Natron 2.5.0, and Color.G and
//   Color.B are still 0;
// - the switch changes nothing else: with it on, every channel of a disconnected clip (Alpha-only or RGB) is
//   still 0, and the channels of RGB, RGBA and (with the Natron extensions) XY clips are as without it;
// - the selector is read at the time getPlaneNeeded is given (#474): the fake host's selector is B.Color.R at time
//   0 and B.Color.A at time 1; the overload without a time, which the consumers use until their next SupportExt
//   bump, reads it at the timeline's time (1, on a host whose timeline suite gives 1).
//
// Why: before #326 the selector compared the channel with the clip's component count only, so the
// Color.A of a disconnected clip that reports fewer than 4 components read 1, and Shuffle gave an
// opaque output for a disconnected input, which the spec says is "black and transparent"
// (clipGetImage). Natron 2.5.0's plug-ins gave the alpha in Color.R of an Alpha-only clip, and #245 made it
// 0; the projects of 2.5.0 must render as they did, so the versions that they load keep the alpha there.
//
// 3. The planes that the user created on the effect, in the input channel menus that ask for them
// (FetchChoiceParamOptions::addCreatedPlanes), and the "None" option of a channel menu, run through the real
// describeInContextAddPlaneChannelChoice, getClipPreferences (which builds the menus) and getPlaneNeeded, on a host
// with dynamic choices and the multi-plane suite, as Natron.
//
// What it checks:
// - a channel menu of B with addCreatedPlanes lists B's planes and the created ones, and getPlaneNeeded returns a
//   created plane's channel on B;
// - another channel menu of B, built after it, lists only B's planes, and a created plane selected in it is not
//   found: the created planes are not added to the planes kept for B, which every menu of B shares;
// - a channel menu described and fetched with the None option has None first (the described menu too), and
//   getPlaneNeeded returns None as the None plane, with no clip;
// - a channel menu of A and B with addCreatedPlanes lists the created planes for each clip, and "B.depth.Z" is the
//   created plane's channel on B;
// - getClipComponents asks B for the planes selected in its menus, but not for a created plane that B lacks: the
//   effect writes that one; it reads the menus at the action's time (#474);
// - on a host without option IDs on Choice params and without dynamic choices (an OFX 1.4 host with the multi-plane
//   suite v1, as the reference host), where getPlaneNeeded compares labels, "None" is the None plane in a channel menu
//   and in a plane menu.
//
// Why: a menu whose channels are written, as the To menus of a copy, must be able to name a plane that the input
// lacks, as the output plane selector can; the None option lets a channel menu read nothing.
//
// 4. getChoiceOption (ofxsMultiPlane.h), the option at a value of a Choice param, which getPlaneNeeded and
// getSelectedOption read: its name and byLabel false where the host gives option names (kOfxParamPropChoiceEnum),
// its label and byLabel true where it doesn't, and an empty option for a value that is not an option (-1, past the
// last).
//
// Prints one line per failed check and one summary line per section, and exits with 0 if all passed.
#include <algorithm>
#include <cstdio>
#include <cstring>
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

    // "All planes" at the time given (#474): off at time 0, on at time 1
    SxMock::Effect mock(NULL);
    mock.props.s[kOfxImageEffectPropContext] = { kOfxImageEffectContextGeneral };
    mock.addClip(kOfxImageEffectOutputClipName);
    mock.addClip(kOfxImageEffectSimpleSourceClipName);
    std::string optionID, optionLabel;
    OFX::MultiPlane::ImagePlaneDesc::getRGBAComponents().getPlaneOption(&optionID, &optionLabel);
    SxMock::Param& selector = mock.addParam(kSelector, kOfxParamTypeChoice, V{0.});
    selector.props.s[kOfxParamPropChoiceOption] = { optionLabel, kMultiPlanePlaneParamOptionNone };
    SxMock::Param& allPlanes = mock.addParam(kMultiPlaneProcessAllPlanesParam, kOfxParamTypeBoolean, V{0.});
    allPlanes.rate = V{1.};
    TestEffect effect(mock.handle(), false);
    effect.refreshPlaneChoiceMenus(); // the menus that getClipPreferences builds
    typedef OFX::MultiPlane::MultiPlaneEffect MPE;
    for (const double time : {0., 1.}) {
        OFX::Clip* clip = NULL;
        OFX::MultiPlane::ImagePlaneDesc plane;
        int channel = -1;
        const MPE::GetPlaneNeededRetCodeEnum got = effect.getPlaneNeeded(time, kSelector, &clip, &plane, &channel);
        const MPE::GetPlaneNeededRetCodeEnum expected = (time == 0.) ? MPE::eGetPlaneNeededRetCodeReturnedPlane
                                                                     : MPE::eGetPlaneNeededRetCodeReturnedAllPlanes;
        ++gChecks;
        if (got != expected) {
            ++gFailures;
            std::printf("FAIL All planes at time %g: getPlaneNeeded returned %d, expected %d\n", time, (int)got,
                        (int)expected);
        }
    }
}
} // namespace clip_prefs

// 2. getPlaneNeeded and a disconnected clip (#326)
namespace disconnected {

typedef OFX::MultiPlane::MultiPlaneEffect MPE;

const char* const kSelector = "channel";

// the timeline suite's getTime of a host whose timeline is at time 1
OfxStatus
timeLineAt1(void*,
            double* time)
{
    *time = 1.;

    return kOfxStatOK;
}

// a multi-plane effect with one input channel selector on the A and B clips
class TestEffect
    : public MPE
{
public:
    TestEffect(OfxImageEffectHandle handle,
               bool alphaOnlyRedIsAlpha)
        : MPE(handle)
    {
        setAlphaOnlyRedIsAlpha(alphaOnlyRedIsAlpha);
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
    bool redIsAlpha = false; // setAlphaOnlyRedIsAlpha(true), as the plug-in versions of Natron 2.5.0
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
    TestEffect effect(mock.handle(), c.redIsAlpha);

    OFX::Clip* clip = NULL;
    OFX::MultiPlane::ImagePlaneDesc plane;
    int channel = -1;
    const MPE::GetPlaneNeededRetCodeEnum got = effect.getPlaneNeeded(0., kSelector, &clip, &plane, &channel);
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
        { "connected Alpha, Color.R, default", true, kOfxImageComponentAlpha, "B.Color.R", k0, -1 },
        { "connected Alpha, Color.G, default", true, kOfxImageComponentAlpha, "B.Color.G", k0, -1 },
        { "connected Alpha, Color.B, default", true, kOfxImageComponentAlpha, "B.Color.B", k0, -1 },
        { "connected Alpha, Color.A, default", true, kOfxImageComponentAlpha, "B.Color.A", kChannel, 0 },
        { "connected Alpha, Color.R, 2.5.0 switch on", true, kOfxImageComponentAlpha, "B.Color.R", kChannel, 0, true },
        { "connected Alpha, Color.G, 2.5.0 switch on", true, kOfxImageComponentAlpha, "B.Color.G", k0, -1, true },
        { "connected Alpha, Color.B, 2.5.0 switch on", true, kOfxImageComponentAlpha, "B.Color.B", k0, -1, true },
        { "connected Alpha, Color.A, 2.5.0 switch on", true, kOfxImageComponentAlpha, "B.Color.A", kChannel, 0, true },
        // the switch changes nothing else: a disconnected clip, and clips with more than one channel
        { "disconnected Alpha, Color.R, 2.5.0 switch on", false, kOfxImageComponentAlpha, "B.Color.R", k0, -1, true },
        { "disconnected RGB, Color.R, 2.5.0 switch on", false, kOfxImageComponentRGB, "B.Color.R", k0, -1, true },
        { "connected RGB, Color.R, 2.5.0 switch on", true, kOfxImageComponentRGB, "B.Color.R", kChannel, 0, true },
        { "connected RGB, Color.A, 2.5.0 switch on", true, kOfxImageComponentRGB, "B.Color.A", k1, -1, true },
        { "connected RGBA, Color.A, 2.5.0 switch on", true, kOfxImageComponentRGBA, "B.Color.A", kChannel, 3, true },
#ifdef OFX_EXTENSIONS_NATRON
        { "connected XY, Color.R, 2.5.0 switch on", true, kNatronOfxImageComponentXY, "B.Color.R", kChannel, 0, true },
        { "connected XY, Color.B, 2.5.0 switch on", true, kNatronOfxImageComponentXY, "B.Color.B", k0, -1, true },
        { "connected XY, Color.A, 2.5.0 switch on", true, kNatronOfxImageComponentXY, "B.Color.A", k1, -1, true },
#endif
    };
    for (const Case& c : cases) {
        runCase(c);
    }

    // the selector at the time given (#474): B.Color.R at time 0, B.Color.A at time 1, of a connected RGBA clip
    SxMock::Effect mock(NULL);
    mock.props.s[kOfxImageEffectPropContext] = { kOfxImageEffectContextGeneral };
    mock.addClip(kOfxImageEffectOutputClipName);
    mock.addClip("A");
    SxMock::Props& b = mock.addClip("B");
    b.i[kOfxImageClipPropConnected] = { 1 };
    b.s[kOfxImageEffectPropComponents] = { kOfxImageComponentRGBA };
    SxMock::Param& selector = mock.addParam(kSelector, kOfxParamTypeChoice, V{0.});
    selector.props.s[kOfxParamPropChoiceOption] = { "B.Color.R", "B.Color.A" };
    selector.rate = V{1.};
    TestEffect effect(mock.handle(), false);
    for (const double time : {0., 1.}) {
        OFX::Clip* clip = NULL;
        OFX::MultiPlane::ImagePlaneDesc plane;
        int channel = -1;
        const MPE::GetPlaneNeededRetCodeEnum got = effect.getPlaneNeeded(time, kSelector, &clip, &plane, &channel);
        const int expected = (time == 0.) ? 0 : 3;
        ++gChecks;
        if ( (got != kChannel) || (channel != expected) ) {
            ++gFailures;
            std::printf("FAIL selector at time %g: getPlaneNeeded returned %d, channel %d, expected channel %d\n",
                        time, (int)got, channel, expected);
        }
    }
    // the overload without a time reads at the timeline's time: 1 on a host whose timeline suite says so, where
    // getValue() would read B.Color.R
    {
        static OfxTimeLineSuiteV1 ts = { timeLineAt1, NULL, NULL };
        OfxTimeLineSuiteV1* const savedTimeLine = OFX::Private::gTimeLineSuite;
        OFX::Private::gTimeLineSuite = &ts;
        OFX::Clip* clip = NULL;
        OFX::MultiPlane::ImagePlaneDesc plane;
        int channel = -1;
        const MPE::GetPlaneNeededRetCodeEnum got = effect.getPlaneNeeded(kSelector, &clip, &plane, &channel);
        OFX::Private::gTimeLineSuite = savedTimeLine;
        ++gChecks;
        if ( (got != kChannel) || (channel != 3) ) {
            ++gFailures;
            std::printf("FAIL selector without a time: getPlaneNeeded returned %d, channel %d, expected channel 3\n",
                        (int)got, channel);
        }
    }
}
} // namespace disconnected

// 3. The created planes and the None option of a channel menu (#372)
namespace created {

typedef OFX::MultiPlane::MultiPlaneEffect MPE;
typedef OFX::MultiPlane::ImagePlaneDesc Plane;

// the menus, in the order MultiPlaneEffect builds them (by name): the one with the created planes first, so that
// what it adds to B's planes would show in the next one
const char* const kCreated = "a_created";
const char* const kOther = "b_other";
const char* const kNone = "c_none";
const char* const kTwo = "d_two";
const char* const kNonePlane = "e_none_plane";

FnOfxImageEffectPlaneSuiteV2 gPlaneSuite; // only fetched (refreshHostFlags), never called

const void*
fetchSuite(OfxPropertySetHandle,
           const char* name,
           int version)
{
    return ( (std::strcmp(name, kFnOfxImageEffectPlaneSuite) == 0) && (version == 1 || version == 2) ) ? &gPlaneSuite : NULL;
}

OfxHost gHost = { NULL, fetchSuite };

bool gChoiceEnums = true; // whether paramDefine gives Choice params option IDs (kOfxParamPropChoiceEnum)

// paramDefine of the fake host (which has none): the param, in the effect's param set, with option enums if
// gChoiceEnums
OfxStatus
paramDefine(OfxParamSetHandle paramSet,
            const char* paramType,
            const char* name,
            OfxPropertySetHandle* propertySet)
{
    SxMock::ParamSet* ps = reinterpret_cast<SxMock::ParamSet*>(paramSet);
    std::unique_ptr<SxMock::Param>& p = ps->params[name];
    p.reset(new SxMock::Param);
    p->name = name;
    p->type = paramType;
    p->props.s[kOfxParamPropChoiceOption]; // no option yet (dimension 0)
    if (gChoiceEnums) {
        p->props.s[kOfxParamPropChoiceEnum];
    }
    *propertySet = p->props.handle();

    return kOfxStatOK;
}

class TestEffect
    : public MPE
{
public:
    explicit TestEffect(OfxImageEffectHandle handle)
        : MPE(handle)
    {
        OFX::Clip* b = fetchClip("B");
        FetchChoiceParamOptions created = FetchChoiceParamOptions::createFetchChoiceParamOptionsForInputChannel();
        created.dependsClips.push_back(b);
        created.addCreatedPlanes = true;
        fetchDynamicMultiplaneChoiceParameter(kCreated, created);
        FetchChoiceParamOptions other = FetchChoiceParamOptions::createFetchChoiceParamOptionsForInputChannel();
        other.dependsClips.push_back(b);
        fetchDynamicMultiplaneChoiceParameter(kOther, other);
        FetchChoiceParamOptions none = FetchChoiceParamOptions::createFetchChoiceParamOptionsForInputChannel();
        none.dependsClips.push_back(b);
        none.addConstantOptions = false;
        none.addNoneOption = true;
        fetchDynamicMultiplaneChoiceParameter(kNone, none);
        if ( paramExists(kTwo) ) {
            FetchChoiceParamOptions two = FetchChoiceParamOptions::createFetchChoiceParamOptionsForInputChannel();
            two.dependsClips.push_back( fetchClip("A") );
            two.dependsClips.push_back(b);
            two.addCreatedPlanes = true;
            fetchDynamicMultiplaneChoiceParameter(kTwo, two);
        }
        if ( paramExists(kNonePlane) ) {
            FetchChoiceParamOptions nonePlane = FetchChoiceParamOptions::createFetchChoiceParamOptionsForInputChannel();
            nonePlane.dependsClips.push_back(b);
            nonePlane.splitPlanesIntoChannelOptions = false;
            nonePlane.addConstantOptions = false;
            nonePlane.addNoneOption = true;
            fetchDynamicMultiplaneChoiceParameter(kNonePlane, nonePlane);
        }
        onAllParametersFetched();
    }

private:
    void render(const OFX::RenderArguments& /*args*/) OVERRIDE {}
};

void
check(bool ok,
      const std::string& what)
{
    ++gChecks;
    if (!ok) {
        ++gFailures;
        std::printf("FAIL %s\n", what.c_str());
    }
}

bool
has(const std::vector<std::string>& v,
    const std::string& s)
{
    return std::find(v.begin(), v.end(), s) != v.end();
}

// the index of the option s in the menu, or -1
int
indexOf(const std::vector<std::string>& v,
        const std::string& s)
{
    const std::vector<std::string>::const_iterator it = std::find(v.begin(), v.end(), s);

    return (it == v.end() ) ? -1 : (int)(it - v.begin());
}

void
run()
{
    OFX::ImageEffectHostDescription* hd = OFX::getImageEffectHostDescription();
    const OFX::ImageEffectHostDescription saved = *hd;
    hd->isMultiPlanar = true;
    hd->supportsDynamicChoices = true;
    std::memset( &gPlaneSuite, 0, sizeof(gPlaneSuite) );
    OfxHost* const savedHost = OFX::Private::gHost;
    OFX::Private::gHost = &gHost;
    static OfxParameterSuiteV1 prs = *OFX::Private::gParamSuite;
    prs.paramDefine = paramDefine;
    OfxParameterSuiteV1* const savedParamSuite = OFX::Private::gParamSuite;
    OFX::Private::gParamSuite = &prs;

    // the described menu with None (this also reads the host's flags: dynamic choices, multi-plane suite v2)
    {
        SxMock::Effect mock(NULL);
        OFX::ImageEffectDescriptor desc( mock.handle() );
        OFX::MultiPlane::Factory::describeInContextAddPlaneChannelChoice(desc, NULL, std::vector<std::string>{"B"}, kNone, "None", "",
                                                                         false /*addConstants*/, true /*addNoneOption*/);
        const SxMock::Param& p = *mock.params.params[kNone];
        const std::vector<std::string>& labels = p.props.s.at(kOfxParamPropChoiceOption);
        const std::vector<std::string>& enums = p.props.s.at(kOfxParamPropChoiceEnum);
        std::string colorR, colorRLabel;
        Plane::getRGBAComponents().getChannelOption(0, &colorR, &colorRLabel);
        check(labels.size() == 5 && labels[0] == kMultiPlanePlaneParamOptionNoneLabel && enums.size() == 5 &&
              enums[0] == kMultiPlanePlaneParamOptionNone && enums[1] == colorR,
              "described with None: None, then the color channels");
    }

    SxMock::Effect mock(NULL);
    mock.props.s[kOfxImageEffectPropContext] = { kOfxImageEffectContextGeneral };
    const std::string uv = Plane::mapPlaneToOFXPlaneString( Plane("uv", "uv", "", std::vector<std::string>{"U", "V"}) );
    const std::string depth = Plane::mapPlaneToOFXPlaneString( Plane("depth", "depth", "", std::vector<std::string>{"Z"}) );
    mock.props.s[kNatronOfxExtraCreatedPlanes] = { depth };
    mock.addClip(kOfxImageEffectOutputClipName);
    mock.addClip("A").s[kFnOfxImageEffectPropComponentsPresent] = { kOfxMultiplaneColorPlaneID };
    SxMock::Props& b = mock.addClip("B");
    b.s[kFnOfxImageEffectPropComponentsPresent] = { kOfxMultiplaneColorPlaneID, uv };
    for (const char* name : { kCreated, kOther, kNone, kTwo }) {
        mock.addParam(name, kOfxParamTypeChoice, V{0.}).props.s[kOfxParamPropChoiceEnum];
    }
    TestEffect effect( mock.handle() );
    SxMock::Props out;
    OFX::ClipPreferencesSetter setter(OFX::PropertySet( out.handle() ), {}, {}, {});
    effect.getClipPreferences(setter); // builds the menus (a host other than Natron 3)

    SxMock::Param& pc = *mock.params.params[kCreated];
    SxMock::Param& po = *mock.params.params[kOther];
    SxMock::Param& pn = *mock.params.params[kNone];
    SxMock::Param& pt = *mock.params.params[kTwo];
    std::string colorA, colorALabel;
    Plane::getRGBAComponents().getChannelOption(3, &colorA, &colorALabel);
    const std::vector<std::string> ec = pc.props.s[kOfxParamPropChoiceEnum];
    const std::vector<std::string> eo = po.props.s[kOfxParamPropChoiceEnum];
    const std::vector<std::string> en = pn.props.s[kOfxParamPropChoiceEnum];
    const std::vector<std::string> et = pt.props.s[kOfxParamPropChoiceEnum];
    check(has(ec, colorA) && has(ec, "uv.U") && has(ec, "depth.Z") && has(ec, kMultiPlaneChannelParamOption1),
          "with addCreatedPlanes: B's channels, the created plane's and the constants");
    check(has(eo, colorA) && has(eo, "uv.U") && !has(eo, "depth.Z"), "without addCreatedPlanes: only B's channels");
    check(!en.empty() && en[0] == kMultiPlanePlaneParamOptionNone && has(en, "uv.V") && !has(en, kMultiPlaneChannelParamOption0),
          "with None and without constants: None first, then B's channels");
    check(has(et, "A.depth.Z") && has(et, "B.depth.Z") && has(et, "B.uv.U") && !has(et, "A.uv.U"),
          "two clips with addCreatedPlanes: each clip's channels, and the created plane's for each");

    OFX::Clip* clip = NULL;
    Plane plane;
    int channel = -1;
    pc.value = V{ (double)indexOf(ec, "depth.Z") };
    MPE::GetPlaneNeededRetCodeEnum got = effect.getPlaneNeeded(0., kCreated, &clip, &plane, &channel);
    check(got == MPE::eGetPlaneNeededRetCodeReturnedChannelInPlane && plane.getPlaneID() == "depth" && channel == 0 &&
          clip && clip->name() == "B", "with addCreatedPlanes: the created plane's channel, on B");
    pc.value = V{ (double)indexOf(ec, "uv.V") };
    got = effect.getPlaneNeeded(0., kCreated, &clip, &plane, &channel);
    check(got == MPE::eGetPlaneNeededRetCodeReturnedChannelInPlane && plane.getPlaneID() == "uv" && channel == 1,
          "with addCreatedPlanes: B's planes are still found");
    pt.value = V{ (double)indexOf(et, "B.depth.Z") };
    clip = NULL;
    got = effect.getPlaneNeeded(0., kTwo, &clip, &plane, &channel);
    check(got == MPE::eGetPlaneNeededRetCodeReturnedChannelInPlane && plane.getPlaneID() == "depth" && channel == 0 &&
          clip && clip->name() == "B", "two clips with addCreatedPlanes: B.depth.Z is the created plane's channel, on B");

    // the planes asked from the clips: B's uv (selected in the other menu), not the created depth (selected in the
    // menus with addCreatedPlanes)
    {
        pc.value = V{ (double)indexOf(ec, "depth.Z") };
        po.value = V{ (double)indexOf(eo, "uv.U") };
        pn.value = V{0.};
        SxMock::Props compsOut;
        std::map<std::string, std::string> propNames;
        for (const char* name : { "A", "B", kOfxImageEffectOutputClipName }) {
            propNames[name] = std::string(kFnOfxImageEffectActionGetClipComponentsPropString) + name;
        }
        OFX::ClipComponentsSetter comps(OFX::PropertySet( compsOut.handle() ), propNames);
        const OFX::ClipComponentsArguments compsArgs = { 0., 0 };
        const OfxStatus st = effect.getClipComponents(compsArgs, comps);
        comps.setOutProperties();
        const std::vector<std::string>& bPlanes = compsOut.s[propNames["B"]];
        check(st == kOfxStatOK && has(bPlanes, uv) && !has(bPlanes, depth),
              "getClipComponents: B is asked for uv, not for the created depth");
        // the selectors at the action's time (#474): the other menu is B's Color channel before uv.U at time 0,
        // uv.U at time 1
        const int u = indexOf(eo, "uv.U");
        check(u > 0 && eo[u - 1].compare(0, 3, "uv.") != 0, "the option before uv.U is not uv's");
        po.value = V{ (double)(u - 1) };
        po.rate = V{1.};
        for (const double time : {0., 1.}) {
            SxMock::Props timeOut;
            OFX::ClipComponentsSetter timeComps(OFX::PropertySet( timeOut.handle() ), propNames);
            const OFX::ClipComponentsArguments timeArgs = { time, 0 };
            const OfxStatus ts = effect.getClipComponents(timeArgs, timeComps);
            timeComps.setOutProperties();
            check(ts == kOfxStatOK && has(timeOut.s[propNames["B"]], uv) == (time == 1.),
                  time == 0. ? "getClipComponents at time 0: B is not asked for uv"
                             : "getClipComponents at time 1: B is asked for uv");
        }
        po.rate.clear();
    }
    // a created plane selected in the other menu (as a host that kept an older menu) is not one of B's
    po.props.s[kOfxParamPropChoiceOption] = { "depth.Z" };
    po.props.s[kOfxParamPropChoiceEnum] = { "depth.Z" };
    po.value = V{0.};
    clip = NULL;
    got = effect.getPlaneNeeded(0., kOther, &clip, &plane, &channel);
    check(got == MPE::eGetPlaneNeededRetCodeFailed, "without addCreatedPlanes: a created plane is not found");
    pn.value = V{0.};
    clip = NULL;
    got = effect.getPlaneNeeded(0., kNone, &clip, &plane, &channel);
    check(got == MPE::eGetPlaneNeededRetCodeReturnedPlane && plane.getNumComponents() == 0 && !clip,
          "None: the None plane, no clip");

    // an OFX 1.4 host with the multi-plane suite v1 (no dynamic choices) and no option IDs on Choice params: the
    // described menus have labels only, and getPlaneNeeded compares the selected option's label
    {
        hd->supportsDynamicChoices = false;
        gChoiceEnums = false;
        SxMock::Effect dmock(NULL);
        OFX::ImageEffectDescriptor desc( dmock.handle() );
        OFX::MultiPlane::Factory::describeInContextAddPlaneChannelChoice(desc, NULL, std::vector<std::string>{"B"}, kNone, "None", "",
                                                                         false /*addConstants*/, true /*addNoneOption*/);
        const SxMock::Param& dp = *dmock.params.params[kNone];
        const std::vector<std::string>& labels = dp.props.s.at(kOfxParamPropChoiceOption);
        check(!labels.empty() && labels[0] == kMultiPlanePlaneParamOptionNoneLabel &&
              dp.props.s.find(kOfxParamPropChoiceEnum) == dp.props.s.end(),
              "no option IDs: described with None, labels only");

        SxMock::Effect lmock(NULL);
        lmock.props.s[kOfxImageEffectPropContext] = { kOfxImageEffectContextGeneral };
        lmock.addClip(kOfxImageEffectOutputClipName);
        lmock.addClip("B");
        for (const char* name : { kCreated, kOther, kNone, kNonePlane }) {
            SxMock::Param& lp = lmock.addParam(name, kOfxParamTypeChoice, V{0.});
            lp.props.s[kOfxParamPropChoiceOption] = labels;
        }
        TestEffect leffect( lmock.handle() );
        clip = NULL;
        got = leffect.getPlaneNeeded(0., kNone, &clip, &plane, &channel);
        check(got == MPE::eGetPlaneNeededRetCodeReturnedPlane && plane.getNumComponents() == 0 && !clip,
              "no option IDs: None in a channel menu is the None plane, no clip");
        clip = NULL;
        got = leffect.getPlaneNeeded(0., kNonePlane, &clip, &plane, &channel);
        check(got == MPE::eGetPlaneNeededRetCodeReturnedPlane && plane.getNumComponents() == 0 && !clip,
              "no option IDs: None in a plane menu is the None plane, no clip");
        gChoiceEnums = true;
    }

    OFX::Private::gParamSuite = savedParamSuite;
    OFX::Private::gHost = savedHost;
    *hd = saved;
}
} // namespace created

namespace choice_option {
typedef std::vector<double> V;
using created::check;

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

void
run()
{
    for (int names = 0; names < 2; ++names) {
        SxMock::Effect mock(NULL);
        mock.addClip(kOfxImageEffectOutputClipName);
        SxMock::Param& p = mock.addParam("menu", kOfxParamTypeChoice, V{0.});
        p.props.s[kOfxParamPropChoiceOption] = { "Red", "Green" };
        if (names) {
            p.props.s[kOfxParamPropChoiceEnum] = { "r", "g" };
        }
        TestEffect effect( mock.handle() );
        const OFX::ChoiceParam* param = effect.fetchChoiceParam("menu");
        const std::string host = names ? "with option names" : "without option names";
        const OFX::MultiPlane::SelectedOption o = OFX::MultiPlane::getChoiceOption(*param, 1);
#ifdef OFX_EXTENSIONS_NATRON
        const bool byName = (names != 0);
#else
        const bool byName = false; // getEnum needs the Natron extensions
#endif
        check(o.option == (byName ? "g" : "Green") && o.byLabel == !byName, "getChoiceOption, host " + host + ": value 1");
        check(OFX::MultiPlane::getChoiceOption(*param, -1).option.empty(), "getChoiceOption, host " + host + ": value -1");
        check(OFX::MultiPlane::getChoiceOption(*param, 2).option.empty(), "getChoiceOption, host " + host + ": value 2");
    }
}
} // namespace choice_option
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
    const int checks2 = gChecks, failures2 = gFailures;
    created::run();
    std::printf("multiplane created planes and None: %d checks, %d failed\n", gChecks - checks2, gFailures - failures2);
    const int checks3 = gChecks, failures3 = gFailures;
    choice_option::run();
    std::printf("multiplane getChoiceOption: %d checks, %d failed\n", gChecks - checks3, gFailures - failures3);

    return gFailures ? 1 : 0;
}
