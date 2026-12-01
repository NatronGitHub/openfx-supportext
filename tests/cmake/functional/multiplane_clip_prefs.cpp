// functional_multiplane_clip_prefs: the clip components that MultiPlaneEffect's getClipPreferences
// sets from the output plane selector (#246), run through the real getClipPreferences of a minimal
// subclass on the fake host of common/MockHost.h (no dynamic choices, no multi-plane suite: the
// selector's menu is the hard-coded Color plane, RGBA, and its "None" option). A plane that maps to
// other components (3 to RGB, 2 to XY) needs the multi-plane suite or dynamic choices, which the
// fake host doesn't have.
//
// What it checks:
// - in the general context, with a plane selected, the Output clip gets that plane's components,
//   and the selector's source clip is not remapped;
// - in the filter context, no clip is remapped: "In all contexts, except for the general context,
//   mandated input clips cannot have their component types remapped, nor can the output"
//   (ofxClipPreferences.rst);
// - nothing is set when the selector gives no plane with components: "All planes" checked, a
//   failed lookup (a selected option the menu doesn't have), and "None", which is a plane without
//   components, returned as a plane (only the components check skips it);
// - an output selector registered without a source clip sets nothing, and doesn't crash.
//
// Why: from 2017 to #246 the base set the components of the selector's first source clip instead of
// the Output clip, in every context, and set a failed or "All planes" selector's clip to None; a
// subclass that relies on the base (WriteOIIO, when its Output Components is hidden) then remapped
// its input.
//
// Prints one line per failed check, and exits with 0 if all passed.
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
    std::map<std::string, std::string> names;
    for (const char* clip : { kOfxImageEffectOutputClipName, kOfxImageEffectSimpleSourceClipName }) {
        names[clip] = std::string("OfxImageClipPropComponents_") + clip;
    }
    OFX::ClipPreferencesSetter setter(OFX::PropertySet( out.handle() ), names, names, names);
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
}
} // namespace

int
main()
{
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;
    const Case cases[] = {
        { "general, Color plane", kOfxImageEffectContextGeneral, false, 0, false, kOfxImageComponentRGBA },
        { "filter, Color plane", kOfxImageEffectContextFilter, false, 0, false, NULL },
        { "general, All planes", kOfxImageEffectContextGeneral, true, 0, false, NULL },
        { "general, None", kOfxImageEffectContextGeneral, false, 1, false, NULL },
        { "general, failed lookup", kOfxImageEffectContextGeneral, false, 2, false, NULL },
        { "general, no source clip", kOfxImageEffectContextGeneral, false, 0, true, NULL },
    };
    for (const Case& c : cases) {
        runCase(c);
    }
    std::printf("multiplane clip preferences: %d checks, %d failed\n", gChecks, gFailures);

    return gFailures ? 1 : 0;
}
