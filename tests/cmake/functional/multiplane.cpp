// functional_multiplane: MultiPlaneEffect (ofxsMultiPlane.h) on the fake host of common/MockHost.h, in six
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
//   0 and B.Color.A at time 1.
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
//   created plane's channel on B; the color plane, which Natron lists among the created planes (with the project's
//   layers), is skipped there: no second Color entry, and no assert in mapOFXPlaneStringToPlane (asserts stay on in
//   this test, NDEBUG or not);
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
//   and in a plane menu, and Forward.U is the hard-coded channel of B, though B lists no planes.
//
// Why: a menu whose channels are written, as the To menus of a copy, must be able to name a plane that the input
// lacks, as the output plane selector can; the None option lets a channel menu read nothing.
//
// 4. FetchChoiceParamOptions::keepMissingOption, on the host of 3, with and without option names (where the host
// gives none, the options are compared by label): the menus are rebuilt by getClipPreferences after B loses its uv
// plane. The fake host keeps a Choice param's index when its options change; Natron (2.5.0 and 2.6) selects the same
// option name again, which the test does by hand.
//
// What it checks:
// - a channel menu of B, a channel menu of A and B, and a plane menu of B that keep their missing option keep the
//   selected uv.U, B.uv.V and uv, last, with the same name and label; uv.V, not selected, is gone; a menu without
//   keepMissingOption loses uv.U;
// - getPlaneNeeded fails for a kept option, with the menu's clip (B) and a plane without components: the plug-in
//   takes its missing-channel path; getClipComponentsWithMissingMessage() then fails with the persistent error
//   message (kMultiPlaneMessageMissingChannels, or the plug-in's), and posts nothing while every option is present;
//   it sets the pass-through clip that it is given either way, and throws nothing without the message suite; while
//   B is disconnected, the kept channel is the constant 0, as every channel of a disconnected clip (#326) (a plane
//   menu still fails, not checked);
// - another rebuild keeps it once; when B gets uv back, uv.U is B's channel again, once, and uv.V is back;
// - nothing is added when the selected option is one that the clips have (the constant 1, a built-in channel);
// - a hard-coded layer (Forward) that B loses: the kept Forward.U fails too, on B, and is 0 while B is disconnected;
//   with dynamic choices, only the color plane is hard-coded, so such an option fails in a menu without
//   keepMissingOption as well (without dynamic choices, 3 checks that it is still the hard-coded channel).
// - Factory::setChoiceKeepsMissingOption() sets kNatronOfxParamPropChoiceKeepsMissingOption to 1 on the descriptor
//   (the describe helpers don't, unless their keepsMissingOption argument is true), and throws nothing on a host that
//   refuses it; the fetch options' factories with keepMissingOption true set the field (the menus above use them),
//   and leave it false by default;
// - a load whose saved option B lacks (uv.U, B.uv.U, the uv plane), given by the host after the described options with
//   its name as its label and selected (with option names, as Natron, the host with the property): the menus with
//   keepMissingOption keep it last, once, with that label (the plane menu's uv, not uv's label), after two rebuilds,
//   and getPlaneNeeded fails for it on B; the menu without it drops it.
// Not checked: an output plane selector, whose kept option fails with the output clip (the fake host's
// ClipPreferencesSetter has no "Output" clip, so getClipPreferences can't run with one).
//
// Why: a host gives a Choice param a value "from 0 to N-1" (ofxParameter.rst), so a menu rebuilt without the selected
// option moves the value to another option (Natron 2.6 gives the menu's default), and a plug-in such as Copy, which
// must fail or pass B through when a layer that it reads or writes is missing, would read the default channel instead.
//
// 5. getChoiceOption (ofxsMultiPlane.h), the option at a value of a Choice param, which getPlaneNeeded and
// getSelectedOption read: its name and byLabel false where the host gives option names (kOfxParamPropChoiceEnum),
// its label and byLabel true where it doesn't, and an empty option for a value that is not an option (-1, past the
// last).
//
// 6. The color plane of an output plane selector (Shuffle's Output Layer, Premult's and WriteOIIO's) whose source
// clip is disconnected, on the host of 3, with the color plane among the created planes (as Natron lists it), through
// the real menu builder (refreshPlaneChoiceMenus) and getPlaneNeeded.
//
// What it checks:
// - with a disconnected source clip that reports None components, as Natron 2.6 does (kOfxImageEffectPropComponents:
//   "kOfxImageComponentNone (implying a clip is unconnected, not valid for an image)", ofxImageEffect.h), the selector
//   lists the color plane once under its ID (not "none"), and getPlaneNeeded returns it, on Output, with Output's
//   components, or RGBA where Output reports none either;
// - a source clip with components, connected or not (Natron 2.5.0 gave a disconnected clip the components of the
//   clip preferences), still gives its components to the selector's color plane;
// - the input menus of the same clip are unchanged: an input plane menu of a disconnected B lists the None plane in
//   place of its color plane, and an input channel menu's Color.R is 0 for it (#326), channel 0 when B is connected.
//
// Why: the selector mapped its color plane with the source clip's components, so a disconnected source gave the
// None plane, whose option ID is "none": a project saved with Shuffle's default Output Layer (the color plane) and
// only A connected loaded in Natron 2.6, and then failed to render ("The output layer has no channels").
//
// Prints one line per failed check, one summary line per section and one in total, and exits with 0 if all passed.
#ifdef NDEBUG
#error "functional_multiplane needs assert() (the color plane check): build it without NDEBUG"
#endif

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "MockHost.h"
#include "SxCheck.h"

#include "ofxsMultiPlane.h"

namespace {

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
    if (c.output) {
        if ( !SxCheck::count( out.s.count(outputProp) && (out.s[outputProp][0] == c.output) ) ) {
            std::printf( "FAIL %s: Output components %s, expected %s\n", c.id,
                         out.s.count(outputProp) ? out.s[outputProp][0].c_str() : "not set", c.output );
        }
    } else if ( !SxCheck::count( !out.s.count(outputProp) ) ) {
        std::printf("FAIL %s: Output components set to %s, expected none set\n", c.id, out.s[outputProp][0].c_str());
    }
    if ( !SxCheck::count( !out.s.count(sourceProp) ) ) {
        std::printf("FAIL %s: Source remapped to %s\n", c.id, out.s[sourceProp][0].c_str());
    }
    // nothing else: the setter writes every clip preference into out, as a property of one of these types
    const size_t set = out.i.size() + out.d.size() + out.s.size() + out.p.size();
    if ( !SxCheck::count( set == (c.output ? 1u : 0u) ) ) {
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
        if ( !SxCheck::count(got == expected) ) {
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
    const bool wrongChannel = (got == MPE::eGetPlaneNeededRetCodeReturnedChannelInPlane) &&
                              ( (channel != c.channel) || !plane.isColorPlane() || !clip || (clip->name() != "B") );
    if ( !SxCheck::count( (got == c.expected) && !wrongChannel ) ) {
        if (got != c.expected) {
            std::printf("FAIL %s: getPlaneNeeded returned %d, expected %d\n", c.id, (int)got, (int)c.expected);
        } else {
            std::printf("FAIL %s: channel %d of %s on %s, expected channel %d of the Color plane on B\n", c.id, channel,
                        plane.getPlaneID().c_str(), clip ? clip->name().c_str() : "no clip", c.channel);
        }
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
        if ( !SxCheck::count( (got == kChannel) && (channel == expected) ) ) {
            std::printf("FAIL selector at time %g: getPlaneNeeded returned %d, channel %d, expected channel %d\n",
                        time, (int)got, channel, expected);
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

using SxCheck::check;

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
    // Natron lists the color plane with the project's layers, among the created planes
    mock.props.s[kNatronOfxExtraCreatedPlanes] = { kFnOfxImagePlaneColour, depth };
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
    check(std::count(ec.begin(), ec.end(), colorA) == 1 && std::count(et.begin(), et.end(), "B." + colorA) == 1,
          "with addCreatedPlanes: the color plane among the created planes adds nothing");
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
        // without dynamic choices, a hard-coded layer's channel is found whether or not B lists the layer (B lists
        // no planes here)
        std::string fwdU, fwdULabel;
        Plane::getForwardMotionComponents().getChannelOption(0, &fwdU, &fwdULabel);
        const auto f = std::find(labels.begin(), labels.end(), fwdULabel);
        check(f != labels.end(), "no dynamic choices: Forward.U is described");
        lmock.params.params[kNone]->value = V{ (double)(f - labels.begin()) };
        clip = NULL;
        got = leffect.getPlaneNeeded(0., kNone, &clip, &plane, &channel);
        check(got == MPE::eGetPlaneNeededRetCodeReturnedChannelInPlane && plane == Plane::getForwardMotionComponents() &&
              channel == 0 && clip && clip->name() == "B",
              "no dynamic choices: Forward.U is the hard-coded channel, though B lists no planes");
        gChoiceEnums = true;
    }

    OFX::Private::gParamSuite = savedParamSuite;
    OFX::Private::gHost = savedHost;
    *hd = saved;
}

// 4. FetchChoiceParamOptions::keepMissingOption, on the same host as 3

const char* const kKeep = "f_keep";
const char* const kKeepTwo = "g_keep_two";
const char* const kKeepPlane = "h_keep_plane";
const char* const kNoKeep = "i_no_keep";

// a channel menu of B, one of A and B and a plane menu of B that keep their missing option, and a channel menu of B
// that doesn't
class KeepEffect
    : public MPE
{
public:
    explicit KeepEffect(OfxImageEffectHandle handle)
        : MPE(handle)
    {
        OFX::Clip* b = fetchClip("B");
        FetchChoiceParamOptions keep = FetchChoiceParamOptions::createFetchChoiceParamOptionsForInputChannel(true);
        keep.dependsClips.push_back(b);
        fetchDynamicMultiplaneChoiceParameter(kKeep, keep);
        FetchChoiceParamOptions two = keep;
        two.dependsClips.insert(two.dependsClips.begin(), fetchClip("A"));
        fetchDynamicMultiplaneChoiceParameter(kKeepTwo, two);
        FetchChoiceParamOptions plane = FetchChoiceParamOptions::createFetchChoiceParamOptionsForOutputPlane(true);
        plane.isOutputPlaneChoice = false;
        plane.dependsClips.push_back(b);
        fetchDynamicMultiplaneChoiceParameter(kKeepPlane, plane);
        FetchChoiceParamOptions noKeep = FetchChoiceParamOptions::createFetchChoiceParamOptionsForInputChannel();
        noKeep.dependsClips.push_back(b);
        fetchDynamicMultiplaneChoiceParameter(kNoKeep, noKeep);
        onAllParametersFetched();
    }

    void rebuild()
    {
        SxMock::Props out;
        OFX::ClipPreferencesSetter setter(OFX::PropertySet( out.handle() ), {}, {}, {});
        getClipPreferences(setter); // builds the menus (a host other than Natron 3)
    }

    using MPE::getClipComponentsWithMissingMessage; // protected, for a plug-in's getClipComponents

private:
    void render(const OFX::RenderArguments& /*args*/) OVERRIDE {}
};

// the option names of a menu where the host gives them, else its labels
const std::vector<std::string>&
optionsOf(SxMock::Param& p,
          bool names)
{
    return p.props.s[names ? kOfxParamPropChoiceEnum : kOfxParamPropChoiceOption];
}

// the effect's persistent message ("<type>: <message>"), empty if none
std::string gMessage;

OfxStatus
setMessage(void*,
           const char* type,
           const char*,
           const char* format,
           ...)
{
    char msg[256];
    va_list ap;
    va_start(ap, format);
    std::vsnprintf(msg, sizeof(msg), format, ap);
    va_end(ap);
    gMessage = std::string(type) + ": " + msg;

    return kOfxStatOK;
}

OfxStatus
clearMessage(void*)
{
    gMessage.clear();

    return kOfxStatOK;
}

// MultiPlaneEffect::getClipComponentsWithMissingMessage(), with A as the pass-through clip (getClipComponents() sets
// B's, the menus' clip): the status of getClipComponents() (kOfxStatFailed if fails), the persistent error message
// only then (the default one, then a plug-in's own), A as the pass-through clip either way, and on a host without the
// message suite, the same status and no exception
void
checkMissingMessage(KeepEffect& effect,
                    bool fails,
                    const std::string& host)
{
    static OfxMessageSuiteV2 ms;
    ms.setPersistentMessage = setMessage;
    ms.clearPersistentMessage = clearMessage;
    OfxMessageSuiteV2* const saved = OFX::Private::gMessageSuiteV2;
    std::map<std::string, std::string> propNames;
    for (const char* name : { "A", "B", kOfxImageEffectOutputClipName }) {
        propNames[name] = std::string(kFnOfxImageEffectActionGetClipComponentsPropString) + name;
    }
    const OFX::ClipComponentsArguments args = { 0., 0 };
    const OfxStatus expected = fails ? kOfxStatFailed : kOfxStatOK;
    const std::string what = fails ? "a kept missing option: " : "every option present: ";
    for (const char* message : { (const char*)NULL, "Cannot find the vectors" }) {
        for (const bool suite : { true, false }) {
            OFX::Private::gMessageSuiteV2 = suite ? &ms : NULL;
            gMessage.clear();
            SxMock::Props out;
            OFX::ClipComponentsSetter comps(OFX::PropertySet( out.handle() ), propNames);
            OfxStatus st = kOfxStatErrUnknown;
            bool threw = false;
            try {
                st = message ? effect.getClipComponentsWithMissingMessage(args, comps, effect.fetchClip("A"), message)
                             : effect.getClipComponentsWithMissingMessage(args, comps, effect.fetchClip("A"));
            } catch (...) {
                threw = true;
            }
            const std::string posted = !fails ? "" : std::string(kOfxMessageError) + ": " +
                                       (message ? message : kMultiPlaneMessageMissingChannels);
            const std::string id = what + (message ? "a plug-in's message" : "the default message") +
                                   (suite ? "" : ", no message suite") + host;
            check(!threw && st == expected, id, "getClipComponentsWithMissingMessage: getClipComponents' status");
            check(gMessage == (suite ? posted : ""), id,
                  "getClipComponentsWithMissingMessage: the message, on failure only");
            check(out.s[kFnOfxImageEffectPropPassThroughClip] == std::vector<std::string>{"A"}, id,
                  "getClipComponentsWithMissingMessage: the pass-through clip is A");
        }
    }
    OFX::Private::gMessageSuiteV2 = saved;
}

// selects the option s, as a host that keeps the selected option by name when the menu changes (Natron, also 2.5.0)
void
select(SxMock::Param& p,
       bool names,
       const std::string& s)
{
    p.value = V{ (double)indexOf(optionsOf(p, names), s) };
}

void
runKeepMissing()
{
    typedef MPE::FetchChoiceParamOptions Options;
    check(Options::createFetchChoiceParamOptionsForInputChannel(true).keepMissingOption &&
          Options::createFetchChoiceParamOptionsForOutputPlane(true).keepMissingOption &&
          !Options::createFetchChoiceParamOptionsForInputChannel().keepMissingOption &&
          !Options::createFetchChoiceParamOptionsForOutputPlane().keepMissingOption,
          "the fetch options' factories set keepMissingOption as given, false by default");
    OFX::ImageEffectHostDescription* hd = OFX::getImageEffectHostDescription();
    const OFX::ImageEffectHostDescription saved = *hd;
    hd->isMultiPlanar = true;
    hd->supportsDynamicChoices = true;
    OfxHost* const savedHost = OFX::Private::gHost;
    OFX::Private::gHost = &gHost;
    // a describe reads the host's flags (dynamic choices, multi-plane suite v2), as in 3
    {
        static OfxParameterSuiteV1 prs = *OFX::Private::gParamSuite;
        prs.paramDefine = paramDefine;
        OfxParameterSuiteV1* const savedParamSuite = OFX::Private::gParamSuite;
        OFX::Private::gParamSuite = &prs;
        SxMock::Effect dmock(NULL);
        OFX::ImageEffectDescriptor desc( dmock.handle() );
        OFX::ChoiceParamDescriptor* d = OFX::MultiPlane::Factory::describeInContextAddPlaneChoice(desc, NULL, kKeepPlane, "Plane", "");
#ifdef OFX_EXTENSIONS_NATRON
        // the plug-in tells the host that it keeps the missing option: not the describe helper, the setter
        const std::map<std::string, std::vector<int> >& di = dmock.params.params[kKeepPlane]->props.i;
        check(di.find(kNatronOfxParamPropChoiceKeepsMissingOption) == di.end(),
              "describe: the plane menu doesn't set kNatronOfxParamPropChoiceKeepsMissingOption");
        OFX::MultiPlane::Factory::setChoiceKeepsMissingOption(d);
        check(di.find(kNatronOfxParamPropChoiceKeepsMissingOption) != di.end() &&
              di.at(kNatronOfxParamPropChoiceKeepsMissingOption) == std::vector<int>{1},
              "describe: setChoiceKeepsMissingOption() sets kNatronOfxParamPropChoiceKeepsMissingOption to 1");
        // a host without the property (OFX 1.4, the reference host, Natron before it) refuses it: nothing is thrown
        static OfxPropertySuiteV1 lacking = *OFX::Private::gPropSuite;
        lacking.propSetInt = [](OfxPropertySetHandle h, const char* n, int i, int v) -> OfxStatus {
            return (std::strcmp(n, kNatronOfxParamPropChoiceKeepsMissingOption) == 0) ? kOfxStatErrUnknown
                                                                                      : SxMock::propSetInt(h, n, i, v);
        };
        OfxPropertySuiteV1* const savedPropSuite = OFX::Private::gPropSuite;
        OFX::Private::gPropSuite = &lacking;
        OFX::ChoiceParamDescriptor* l =
            OFX::MultiPlane::Factory::describeInContextAddPlaneChannelChoice(desc, NULL, std::vector<std::string>{"B"},
                                                                             kKeep, "Keep", "");
        bool threw = false;
        try {
            OFX::MultiPlane::Factory::setChoiceKeepsMissingOption(l);
        } catch (...) {
            threw = true;
        }
        OFX::Private::gPropSuite = savedPropSuite;
        const std::map<std::string, std::vector<int> >& li = dmock.params.params[kKeep]->props.i;
        check(!threw && li.find(kNatronOfxParamPropChoiceKeepsMissingOption) == li.end(),
              "describe: setChoiceKeepsMissingOption() on a host without the property throws nothing");
        // a channel menu described with the default keepsMissingOption, on a host that has the property: unset
        OFX::MultiPlane::Factory::describeInContextAddPlaneChannelChoice(desc, NULL, std::vector<std::string>{"B"},
                                                                         "k_channel_default", "Channel", "");
        const std::map<std::string, std::vector<int> >& ci = dmock.params.params["k_channel_default"]->props.i;
        check(ci.find(kNatronOfxParamPropChoiceKeepsMissingOption) == ci.end(),
              "describe: the channel menu doesn't set kNatronOfxParamPropChoiceKeepsMissingOption by default");
        // the describe helpers' keepsMissingOption argument calls it
        OFX::MultiPlane::Factory::describeInContextAddPlaneChoice(desc, NULL, kNoKeep, "Plane", "",
                                                                  /*keepsMissingOption=*/ true);
        OFX::MultiPlane::Factory::describeInContextAddPlaneChannelChoice(desc, NULL, std::vector<std::string>{"B"},
                                                                         kKeepTwo, "Keep", "", /*addConstants=*/ true,
                                                                         /*addNoneOption=*/ false,
                                                                         /*keepsMissingOption=*/ true);
        for (const char* name : { kNoKeep, kKeepTwo }) {
            const std::map<std::string, std::vector<int> >& ki = dmock.params.params[name]->props.i;
            check(ki.find(kNatronOfxParamPropChoiceKeepsMissingOption) != ki.end() &&
                  ki.at(kNatronOfxParamPropChoiceKeepsMissingOption) == std::vector<int>{1}, name,
                  "describe: keepsMissingOption true sets kNatronOfxParamPropChoiceKeepsMissingOption to 1");
        }
#else
        (void)d;
#endif
        OFX::Private::gParamSuite = savedParamSuite;
    }

    // with and without option names (kOfxParamPropChoiceEnum): the options are compared by name, or by label
    for (const bool names : { true, false }) {
#ifndef OFX_EXTENSIONS_NATRON
        if (names) {
            continue; // getEnum needs the Natron extensions
        }
#endif
        const std::string host = names ? " (option names)" : " (labels)";
        SxMock::Effect mock(NULL);
        mock.props.s[kOfxImageEffectPropContext] = { kOfxImageEffectContextGeneral };
        const Plane uvPlane( "uv", "uv", "", std::vector<std::string>{"U", "V"} );
        const std::string uv = Plane::mapPlaneToOFXPlaneString(uvPlane);
        mock.addClip(kOfxImageEffectOutputClipName);
        mock.addClip("A").s[kFnOfxImageEffectPropComponentsPresent] = { kOfxMultiplaneColorPlaneID };
        SxMock::Props& b = mock.addClip("B");
        b.s[kFnOfxImageEffectPropComponentsPresent] = { kOfxMultiplaneColorPlaneID, uv };
        for (const char* name : { kKeep, kKeepTwo, kKeepPlane, kNoKeep }) {
            SxMock::Param& p = mock.addParam(name, kOfxParamTypeChoice, V{0.});
            p.props.s[kOfxParamPropChoiceOption];
            if (names) {
                p.props.s[kOfxParamPropChoiceEnum];
            }
        }
        KeepEffect effect( mock.handle() );
        effect.rebuild();
        SxMock::Param& pk = *mock.params.params[kKeep];
        SxMock::Param& pt = *mock.params.params[kKeepTwo];
        SxMock::Param& pp = *mock.params.params[kKeepPlane];
        SxMock::Param& pn = *mock.params.params[kNoKeep];
        std::string uvU, uvULabel, uvV, uvVLabel, uvName, uvLabel;
        uvPlane.getChannelOption(0, &uvU, &uvULabel);
        uvPlane.getChannelOption(1, &uvV, &uvVLabel);
        uvPlane.getPlaneOption(&uvName, &uvLabel);
        const std::string u = names ? uvU : uvULabel;
        const std::string v = std::string("B.") + (names ? uvV : uvVLabel);
        const std::string plane = names ? uvName : uvLabel;
        select(pk, names, u);
        select(pt, names, v);
        select(pp, names, plane);
        select(pn, names, u);
        const std::size_t nk = optionsOf(pk, names).size(), nt = optionsOf(pt, names).size(), np = optionsOf(pp, names).size();
        check(pk.value[0] >= 0 && pt.value[0] >= 0 && pp.value[0] >= 0 && pn.value[0] >= 0, "uv is in the menus" + host);
        checkMissingMessage(effect, false, host);

        // B loses uv: the menus that keep their missing option have it last, with its name and label
        b.s[kFnOfxImageEffectPropComponentsPresent] = { kOfxMultiplaneColorPlaneID };
        effect.rebuild();
        const std::vector<std::string> ek = optionsOf(pk, names);
        const std::vector<std::string> et = optionsOf(pt, names);
        const std::vector<std::string> ep = optionsOf(pp, names);
        check(ek.size() == nk - 1 && ek.back() == u && std::count(ek.begin(), ek.end(), u) == 1 && !has(ek, uvV) &&
              !has(ek, uvVLabel), "channel menu: the selected uv.U is kept last, uv.V is gone" + host);
        check(pk.props.s[kOfxParamPropChoiceOption].back() == uvULabel &&
              (!names || pk.props.s[kOfxParamPropChoiceEnum].back() == uvU), "channel menu: the kept option's name and label" + host);
        check(et.size() == nt - 1 && et.back() == v, "channel menu of A and B: the selected B.uv.V is kept last" + host);
        check(ep.size() == np && ep.back() == plane, "plane menu: the selected uv plane is kept last" + host);
        check(!has(optionsOf(pn, names), u), "without keepMissingOption: uv.U is gone" + host);

        // getPlaneNeeded fails for the kept option, with the menu's clip and no plane; the effect reads it by name
        select(pk, names, u);
        select(pt, names, v);
        select(pp, names, plane);
        OFX::Clip* clip = NULL;
        Plane got;
        int channel = -1;
        MPE::GetPlaneNeededRetCodeEnum ret = effect.getPlaneNeeded(0., kKeep, &clip, &got, &channel);
        check(ret == MPE::eGetPlaneNeededRetCodeFailed && clip && clip->name() == "B" && got.getNumComponents() == 0,
              "channel menu: getPlaneNeeded fails for the kept uv.U, on B" + host);
        clip = NULL;
        ret = effect.getPlaneNeeded(0., kKeepTwo, &clip, &got, &channel);
        check(ret == MPE::eGetPlaneNeededRetCodeFailed && clip && clip->name() == "B",
              "channel menu of A and B: getPlaneNeeded fails for the kept B.uv.V, on B" + host);
        clip = NULL;
        ret = effect.getPlaneNeeded(0., kKeepPlane, &clip, &got, &channel);
        check(ret == MPE::eGetPlaneNeededRetCodeFailed && clip && clip->name() == "B",
              "plane menu: getPlaneNeeded fails for the kept uv, on B" + host);
        checkMissingMessage(effect, true, host);
        // ... and gives the constant 0 while B is disconnected, as for any channel of a disconnected clip (#326)
        b.i[kOfxImageClipPropConnected] = { 0 };
        ret = effect.getPlaneNeeded(0., kKeep, &clip, &got, &channel);
        check(ret == MPE::eGetPlaneNeededRetCodeReturnedConstant0, "channel menu: the kept uv.U of a disconnected B is 0" + host);
        b.i[kOfxImageClipPropConnected] = { 1 };

        // another rebuild keeps it once
        effect.rebuild();
        check(optionsOf(pk, names).size() == nk - 1 && optionsOf(pk, names).back() == u,
              "channel menu: a second rebuild keeps uv.U once" + host);

        // B gets uv back: uv.U is found again, at its place, once
        b.s[kFnOfxImageEffectPropComponentsPresent] = { kOfxMultiplaneColorPlaneID, uv };
        select(pk, names, u);
        effect.rebuild();
        const std::vector<std::string> back = optionsOf(pk, names);
        check(back.size() == nk && std::count(back.begin(), back.end(), u) == 1 && has(back, names ? uvV : uvVLabel),
              "channel menu: uv back in B, uv.U once and uv.V again" + host);
        select(pk, names, u);
        ret = effect.getPlaneNeeded(0., kKeep, &clip, &got, &channel);
        check(ret == MPE::eGetPlaneNeededRetCodeReturnedChannelInPlane && got.getPlaneID() == "uv" && channel == 0,
              "channel menu: uv back in B, uv.U is its channel 0" + host);

        // an option that the clips have is never added: a constant, a built-in channel
        select(pk, names, kMultiPlaneChannelParamOption1);
        b.s[kFnOfxImageEffectPropComponentsPresent] = { kOfxMultiplaneColorPlaneID };
        effect.rebuild();
        check(optionsOf(pk, names).size() == nk - 2 && optionsOf(pk, names).back() != u,
              "channel menu: with 1 selected, nothing is kept" + host);
        std::string colorR, colorRLabel;
        Plane::getRGBAComponents().getChannelOption(0, &colorR, &colorRLabel);
        const std::string r = names ? colorR : colorRLabel;
        select(pk, names, r);
        check(pk.value[0] >= 0, "channel menu: Color.R is an option" + host);
        effect.rebuild();
        const std::vector<std::string> withR = optionsOf(pk, names);
        check(withR.size() == nk - 2 && std::count(withR.begin(), withR.end(), r) == 1,
              "channel menu: with Color.R selected, nothing is kept" + host);

        // a hard-coded layer (Forward) that B loses: the kept Forward.U fails too, not only a custom layer's channel
        const Plane& forwardPlane = Plane::getForwardMotionComponents();
        std::string fwdU, fwdULabel;
        forwardPlane.getChannelOption(0, &fwdU, &fwdULabel);
        const std::string f = names ? fwdU : fwdULabel;
        b.s[kFnOfxImageEffectPropComponentsPresent] = { kOfxMultiplaneColorPlaneID, kFnOfxImagePlaneForwardMotionVector };
        effect.rebuild();
        select(pk, names, f);
        ret = effect.getPlaneNeeded(0., kKeep, &clip, &got, &channel);
        check(ret == MPE::eGetPlaneNeededRetCodeReturnedChannelInPlane && got == forwardPlane && channel == 0,
              "channel menu: Forward.U of B is its channel 0" + host);
        b.s[kFnOfxImageEffectPropComponentsPresent] = { kOfxMultiplaneColorPlaneID };
        effect.rebuild();
        select(pk, names, f);
        check(!optionsOf(pk, names).empty() && optionsOf(pk, names).back() == f,
              "channel menu: the selected Forward.U that B lost is kept last" + host);
        clip = NULL;
        ret = effect.getPlaneNeeded(0., kKeep, &clip, &got, &channel);
        check(ret == MPE::eGetPlaneNeededRetCodeFailed && clip && clip->name() == "B" && got.getNumComponents() == 0,
              "channel menu: getPlaneNeeded fails for the kept Forward.U, on B" + host);
        b.i[kOfxImageClipPropConnected] = { 0 };
        ret = effect.getPlaneNeeded(0., kKeep, &clip, &got, &channel);
        check(ret == MPE::eGetPlaneNeededRetCodeReturnedConstant0, "channel menu: the kept Forward.U of a disconnected B is 0" + host);
        b.i[kOfxImageClipPropConnected] = { 1 };
        // a menu without keepMissingOption fails too, for Forward.U that B lacks (a stale option, as a host may give
        // before the menu is rebuilt): with dynamic choices, only the color plane is hard-coded
        pn.props.s[kOfxParamPropChoiceOption].push_back(fwdULabel);
        if (names) {
            pn.props.s[kOfxParamPropChoiceEnum].push_back(fwdU);
        }
        select(pn, names, f);
        ret = effect.getPlaneNeeded(0., kNoKeep, &clip, &got, &channel);
        check(ret == MPE::eGetPlaneNeededRetCodeFailed,
              "without keepMissingOption: getPlaneNeeded fails for Forward.U, which B lacks" + host);
    }

    // a load whose saved option B lacks, on a host that appends it (kNatronOfxParamPropChoiceKeepsMissingOption): the
    // described options (here None), then the saved option, with its name as its label, selected. Natron, the host
    // with the property, gives option names.
#ifdef OFX_EXTENSIONS_NATRON
    const Plane uvPlane( "uv", "uv", "", std::vector<std::string>{"U", "V"} );
    std::string uvU, uvULabel, uvName, uvLabel;
    uvPlane.getChannelOption(0, &uvU, &uvULabel);
    uvPlane.getPlaneOption(&uvName, &uvLabel);
    check(uvLabel != uvName, "the uv plane's label is not its name");
    SxMock::Effect mock(NULL);
    mock.props.s[kOfxImageEffectPropContext] = { kOfxImageEffectContextGeneral };
    mock.addClip(kOfxImageEffectOutputClipName);
    mock.addClip("A").s[kFnOfxImageEffectPropComponentsPresent] = { kOfxMultiplaneColorPlaneID };
    mock.addClip("B").s[kFnOfxImageEffectPropComponentsPresent] = { kOfxMultiplaneColorPlaneID };
    const std::pair<const char*, std::string> loaded[] = {
        { kKeep, uvU }, { kKeepTwo, "B." + uvU }, { kKeepPlane, uvName }, { kNoKeep, uvU },
    };
    for (const auto& l : loaded) {
        SxMock::Param& p = mock.addParam(l.first, kOfxParamTypeChoice, V{1.});
        p.props.s[kOfxParamPropChoiceOption] = { kMultiPlanePlaneParamOptionNoneLabel, l.second };
        p.props.s[kOfxParamPropChoiceEnum] = { kMultiPlanePlaneParamOptionNone, l.second };
    }
    KeepEffect effect( mock.handle() );
    effect.rebuild();
    for (const auto& l : loaded) {
        SxMock::Param& p = *mock.params.params[l.first];
        const std::vector<std::string>& o = optionsOf(p, true);
        select(p, true, l.second);
        const bool keeps = (l.first != kNoKeep);
        check( (has(o, l.second) == keeps) && ( !keeps || ( (o.back() == l.second) &&
                                                          (p.props.s[kOfxParamPropChoiceOption].back() == l.second) &&
                                                          (std::count(o.begin(), o.end(), l.second) == 1) ) ),
               std::string(l.first) + ( keeps ? ": the saved option is kept last, with the host's label"
                                              : ": without keepMissingOption, the saved option is gone" ) );
        if (keeps) {
            OFX::Clip* clip = NULL;
            Plane got;
            int channel = -1;
            const MPE::GetPlaneNeededRetCodeEnum ret = effect.getPlaneNeeded(0., l.first, &clip, &got, &channel);
            check(ret == MPE::eGetPlaneNeededRetCodeFailed && clip && clip->name() == "B",
                  std::string(l.first) + ": getPlaneNeeded fails for the saved option, on B");
        }
    }
    // another rebuild keeps it, once, with the host's label
    effect.rebuild();
    SxMock::Param& pp = *mock.params.params[kKeepPlane];
    select(pp, true, uvName);
    check(optionsOf(pp, true).back() == uvName && pp.props.s[kOfxParamPropChoiceOption].back() == uvName &&
          std::count(optionsOf(pp, true).begin(), optionsOf(pp, true).end(), uvName) == 1,
          "plane menu: a second rebuild keeps the saved uv once, with the host's label");
#endif

    OFX::Private::gHost = savedHost;
    *hd = saved;
}

// 6. The color plane of an output plane selector whose source clip is disconnected (Shuffle's Output Layer), on the
// host of 3

const char* const kOutInChannel = "j_in_channel";
const char* const kOutInPlane = "k_in_plane";
const char* const kOutLayer = "l_out_layer";

// an output plane selector on B that keeps its missing option, as Shuffle's Output Layer, and an input channel menu
// and an input plane menu of B
class OutputEffect
    : public MPE
{
public:
    explicit OutputEffect(OfxImageEffectHandle handle)
        : MPE(handle)
    {
        OFX::Clip* b = fetchClip("B");
        FetchChoiceParamOptions channel = FetchChoiceParamOptions::createFetchChoiceParamOptionsForInputChannel();
        channel.dependsClips.push_back(b);
        fetchDynamicMultiplaneChoiceParameter(kOutInChannel, channel);
        FetchChoiceParamOptions plane = FetchChoiceParamOptions::createFetchChoiceParamOptionsForOutputPlane();
        plane.isOutputPlaneChoice = false;
        plane.dependsClips.push_back(b);
        fetchDynamicMultiplaneChoiceParameter(kOutInPlane, plane);
        FetchChoiceParamOptions out = FetchChoiceParamOptions::createFetchChoiceParamOptionsForOutputPlane();
        out.keepMissingOption = true;
        out.dependsClips.push_back(b);
        fetchDynamicMultiplaneChoiceParameter(kOutLayer, out);
        onAllParametersFetched();
    }

private:
    void render(const OFX::RenderArguments& /*args*/) OVERRIDE {}
};

struct OutputCase
{
    const char* id;
    bool connected; // B is connected
    const char* components; // the components the host reports for B
    bool listsColor; // B lists the color plane among its planes present
    const char* output; // the components the host reports for Output
    int colorComponents; // the components expected for the output selector's color plane
};

void
runOutputCase(const OutputCase& c)
{
    const std::string id = std::string(c.id) + ": ";
    SxMock::Effect mock(NULL);
    mock.props.s[kOfxImageEffectPropContext] = { kOfxImageEffectContextGeneral };
    const std::string depth = Plane::mapPlaneToOFXPlaneString( Plane("depth", "depth", "", std::vector<std::string>{"Z"}) );
    // Natron lists the color plane with the project's layers, among the created planes
    mock.props.s[kNatronOfxExtraCreatedPlanes] = { kFnOfxImagePlaneColour, depth };
    mock.addClip(kOfxImageEffectOutputClipName).s[kOfxImageEffectPropComponents] = { c.output };
    SxMock::Props& b = mock.addClip("B");
    b.i[kOfxImageClipPropConnected] = { c.connected ? 1 : 0 };
    b.s[kOfxImageEffectPropComponents] = { c.components };
    b.s[kFnOfxImageEffectPropComponentsPresent]; // no planes (dimension 0)
    if (c.listsColor) {
        b.s[kFnOfxImageEffectPropComponentsPresent] = { kOfxMultiplaneColorPlaneID };
    }
    for (const char* name : { kOutInChannel, kOutInPlane }) {
        mock.addParam(name, kOfxParamTypeChoice, V{0.}).props.s[kOfxParamPropChoiceEnum];
    }
    // the output selector of a loaded project, at its default: the color plane
    std::string colorID, colorLabel;
    Plane::getRGBAComponents().getPlaneOption(&colorID, &colorLabel);
    SxMock::Param& po = mock.addParam(kOutLayer, kOfxParamTypeChoice, V{0.});
    po.props.s[kOfxParamPropChoiceOption] = { colorLabel };
    po.props.s[kOfxParamPropChoiceEnum] = { colorID };
    OutputEffect effect( mock.handle() );
    effect.refreshPlaneChoiceMenus(); // the menus that getClipPreferences or changedClip build

    // the output selector lists the color plane once, under its ID, the created depth, and not the None plane
    const std::vector<std::string> eo = po.props.s[kOfxParamPropChoiceEnum];
    const std::string none = Plane::getNoneComponents().getPlaneID();
    check(std::count(eo.begin(), eo.end(), colorID) == 1 && !has(eo, none) && has(eo, "depth"),
          id + "the output selector lists the color plane once, the created depth, and not none");
    // the color plane selected by name, as Natron does: Output's color plane, with the expected components
    po.value = V{ (double)indexOf(eo, colorID) };
    OFX::Clip* clip = NULL;
    Plane plane;
    int channel = -1;
    MPE::GetPlaneNeededRetCodeEnum got = effect.getPlaneNeeded(0., kOutLayer, &clip, &plane, &channel);
    const bool colorOK = got == MPE::eGetPlaneNeededRetCodeReturnedPlane && plane.isColorPlane() &&
                         plane.getNumComponents() == c.colorComponents && clip &&
                         clip->name() == kOfxImageEffectOutputClipName;
    check(colorOK, id + "the output selector's color option is the color plane of Output");
    if (!colorOK) {
        std::printf("  getPlaneNeeded returned %d, plane %s with %d components, expected %d\n", (int)got,
                    plane.getPlaneID().c_str(), plane.getNumComponents(), c.colorComponents);
    }

    // the input menus of B are as before: a disconnected B lists the None plane in place of its color plane, and its
    // channels are 0
    const std::vector<std::string> ep = mock.params.params[kOutInPlane]->props.s[kOfxParamPropChoiceEnum];
    if (c.connected) {
        check(has(ep, colorID) == c.listsColor && !has(ep, none), id + "the input plane menu lists B's color plane");
    } else {
        check( !has(ep, colorID) && has(ep, none) == c.listsColor,
               id + "the input plane menu lists none in place of a disconnected B's color plane" );
    }
    SxMock::Param& pc = *mock.params.params[kOutInChannel];
    std::string colorR, colorRLabel;
    Plane::getRGBAComponents().getChannelOption(0, &colorR, &colorRLabel);
    pc.value = V{ (double)indexOf(pc.props.s[kOfxParamPropChoiceEnum], colorR) };
    clip = NULL;
    got = effect.getPlaneNeeded(0., kOutInChannel, &clip, &plane, &channel);
    check( c.connected ? (got == MPE::eGetPlaneNeededRetCodeReturnedChannelInPlane && channel == 0)
                       : (got == MPE::eGetPlaneNeededRetCodeReturnedConstant0),
           id + (c.connected ? "the input channel menu's Color.R is channel 0 of B"
                             : "the input channel menu's Color.R is 0 for a disconnected B") );
}

void
runOutputColor()
{
    OFX::ImageEffectHostDescription* hd = OFX::getImageEffectHostDescription();
    const OFX::ImageEffectHostDescription saved = *hd;
    hd->isMultiPlanar = true;
    hd->supportsDynamicChoices = true;
    OfxHost* const savedHost = OFX::Private::gHost;
    OFX::Private::gHost = &gHost;
    // a describe reads the host's flags (dynamic choices, multi-plane suite v2), as in 3
    {
        static OfxParameterSuiteV1 prs = *OFX::Private::gParamSuite;
        prs.paramDefine = paramDefine;
        OfxParameterSuiteV1* const savedParamSuite = OFX::Private::gParamSuite;
        OFX::Private::gParamSuite = &prs;
        SxMock::Effect dmock(NULL);
        OFX::ImageEffectDescriptor desc( dmock.handle() );
        OFX::MultiPlane::Factory::describeInContextAddPlaneChoice(desc, NULL, kOutLayer, "Output Layer", "");
        OFX::Private::gParamSuite = savedParamSuite;
    }

    const OutputCase cases[] = {
        // Natron 2.6 reports None for a disconnected clip, as the spec says; the color plane comes from the created
        // planes, and from B's planes present if it lists it
        { "disconnected B, Output RGBA", false, kOfxImageComponentNone, false, kOfxImageComponentRGBA, 4 },
        { "disconnected B listing Color, Output RGB", false, kOfxImageComponentNone, true, kOfxImageComponentRGB, 3 },
        { "disconnected B, Output None", false, kOfxImageComponentNone, false, kOfxImageComponentNone, 4 },
        // a disconnected B with components (Natron 2.5.0 gave it those of the clip preferences): B's, as before
        { "disconnected RGB B, Output RGBA", false, kOfxImageComponentRGB, false, kOfxImageComponentRGBA, 3 },
        // a connected B: B's components, not Output's, as before
        { "connected RGB B, Output RGBA", true, kOfxImageComponentRGB, true, kOfxImageComponentRGBA, 3 },
    };
    for (const OutputCase& c : cases) {
        runOutputCase(c);
    }

    OFX::Private::gHost = savedHost;
    *hd = saved;
}
} // namespace created

namespace choice_option {
typedef std::vector<double> V;
using SxCheck::check;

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
    // one summary line per section, then the total
    const std::pair<const char*, void (*)()> sections[] = {
        { "multiplane clip preferences", clip_prefs::run },
        { "multiplane disconnected clip", disconnected::run },
        { "multiplane created planes and None", created::run },
        { "multiplane keepMissingOption", created::runKeepMissing },
        { "multiplane output color plane", created::runOutputColor },
        { "multiplane getChoiceOption", choice_option::run },
    };
    for (const auto& section : sections) {
        const int checks = SxCheck::gChecks, failures = SxCheck::gFailures;
        section.second();
        std::printf("%s: %d checks, %d failed\n", section.first, SxCheck::gChecks - checks, SxCheck::gFailures - failures);
    }

    return SxCheck::summary("multiplane");
}
