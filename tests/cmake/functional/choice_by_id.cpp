// functional_choice_by_id: the shared choice params that SupportExt defines with defineChoiceParamByID() (Filter,
// Downscale Filtering, Shutter Offset, By, Ramp Type, Skew Order, Extent, Output Components, Output Bit Depth),
// described by their real helpers on the fake host of common/MockHost.h, with four host descriptions:
// - an OFX 1.4 host (no StrChoice, no option enums);
// - a host with StrChoice and StrChoice animation but without kNatronOfxParamHostPropRestoresChoiceAsStrChoice;
// - a host with StrChoice and the restore property, without StrChoice animation;
// - a host with StrChoice, StrChoice animation and the restore property.
//
// What it checks, for each param and host:
// - its type: StrChoice only where the host has StrChoice and the restore property, and, for the params that
//   animate, StrChoice animation; Choice everywhere else;
// - its option IDs (kOfxParamPropChoiceEnum), where the host has them, and its number of options: the released IDs,
//   in their order, on every host;
// - its default: the ID of the default option on a StrChoice param, its index on a Choice param;
// - its animation (kOfxParamPropAnimates): Filter, Downscale Filtering, Shutter Offset and Skew Order animate, the
//   others don't.
// Ramp Type and Skew Order are also described with their old names (type, skewOrder), which Ramp, Transform, GodRays
// and others still use. It also checks that Format, whose options the host fills, stays a Choice param, and that
// Transform's Scale has no hard range (#422).
// Why: projects restore these params by option ID once they are StrChoice params, and by index before: the IDs, their
// order, the defaults and the animation must be those of the Choice params that the released versions saved.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <cfloat>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "MockHost.h"
#include "SxCheck.h"

#include "ofxsFilter.h"
#include "ofxsGenerator.h"
#include "ofxsMaskMix.h"
#include "ofxsRamp.h"
#include "ofxsTime.h"
#include "ofxsTransformInteract.h"

namespace {

using SxCheck::check;

// a host description, and which params of defineChoiceParamByID() are StrChoice params on it
struct HostProfile
{
    const char* what;
    bool strChoice;           // kOfxParamHostPropSupportsStrChoice
    bool strChoiceAnimation;  // kOfxParamHostPropSupportsStrChoiceAnimation
    bool restores;            // kNatronOfxParamHostPropRestoresChoiceAsStrChoice
    bool choiceEnum;          // the host has kOfxParamPropChoiceEnum on a Choice param (Natron)
    bool fixedIsStr;          // the params that don't animate are StrChoice params
    bool animatedIsStr;       // the params that animate are StrChoice params
};

const HostProfile kProfiles[] = {
    { "OFX 1.4 host", false, false, false, false, false, false },
    { "StrChoice, StrChoice animation, no restore", true, true, false, true, false, false },
    { "StrChoice, restore, no StrChoice animation", true, false, true, true, true, false },
    { "StrChoice, StrChoice animation, restore", true, true, true, true, true, true },
};

const HostProfile* gProfile = nullptr;

// paramDefine of the fake host (which has none): the param, in the effect's param set, with the option enums only
// on a host that has them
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
    p->props.s[kOfxParamPropChoiceOption]; // dimension 0: no option yet
    if (gProfile->strChoice || gProfile->choiceEnum) {
        p->props.s[kOfxParamPropChoiceEnum];
    }
    *propertySet = p->props.handle();

    return kOfxStatOK;
}

// clipDefine of the fake host: the clip's props, in the effect's clips, with no supported components yet
OfxStatus
clipDefine(OfxImageEffectHandle effect,
           const char* name,
           OfxPropertySetHandle* propertySet)
{
    std::unique_ptr<SxMock::Props>& c = reinterpret_cast<SxMock::Effect*>(effect)->clips[name];
    c.reset(new SxMock::Props);
    c->s[kOfxImageEffectPropSupportedComponents]; // dimension 0
    *propertySet = c->handle();

    return kOfxStatOK;
}

// what a param of defineChoiceParamByID() must be
struct Expected
{
    const char* name;
    std::vector<std::string> ids;
    int defaultIndex;
    bool animates;
};

void
checkByID(SxMock::Effect& mock,
          const Expected& e)
{
    const std::string what = std::string(gProfile->what) + ", " + e.name + ": ";
    const auto it = mock.params.params.find(e.name);
    check( it != mock.params.params.end(), what + "defined" );
    if ( it == mock.params.params.end() ) {
        return;
    }
    SxMock::Props& props = it->second->props;
    const bool str = e.animates ? gProfile->animatedIsStr : gProfile->fixedIsStr;
    check( it->second->type == (str ? kOfxParamTypeStrChoice : kOfxParamTypeChoice),
           what + "type " + it->second->type + ", expected " + (str ? "StrChoice" : "Choice") );
    check( props.s[kOfxParamPropChoiceOption].size() == e.ids.size(), what + "number of options" );
    if (gProfile->strChoice || gProfile->choiceEnum) {
        check( props.s[kOfxParamPropChoiceEnum] == e.ids, what + "option IDs" );
    }
    if (str) {
        check( props.s[kOfxParamPropDefault] == std::vector<std::string>{ e.ids[e.defaultIndex] }, what + "default ID" );
    } else {
        check( props.i[kOfxParamPropDefault] == std::vector<int>{ e.defaultIndex }, what + "default index" );
    }
    check( props.i[kOfxParamPropAnimates] == std::vector<int>{ e.animates ? 1 : 0 }, what + "animation" );
}

void
checkChoice(SxMock::Effect& mock,
            const char* name)
{
    const auto it = mock.params.params.find(name);
    check( it != mock.params.params.end() && it->second->type == kOfxParamTypeChoice,
           std::string(gProfile->what) + ", " + name + ": a Choice param" );
}

void
testProfile(const HostProfile& profile)
{
    gProfile = &profile;
    OFX::ImageEffectHostDescription* hd = OFX::getImageEffectHostDescription();
    hd->supportsStrChoice = profile.strChoice;
    hd->supportsStrChoiceAnimation = profile.strChoiceAnimation;
    hd->restoresChoiceAsStrChoice = profile.restores;

    SxMock::Effect mock(nullptr);
    // the plug-in's depths (Output Bit Depth lists those the host supports too)
    mock.props.s[kOfxImageEffectPropSupportedPixelDepths] = { kOfxBitDepthFloat, kOfxBitDepthByte };
    OFX::ImageEffectDescriptor desc( mock.handle() );

    OFX::ofxsFilterDescribeParamsInterpolate2D(desc, nullptr, true, OFX::eFilterSetSinc);
    OFX::ofxsFilterDescribeParamDownscale(desc, nullptr, OFX::eFilterDownscaleExact);
    OFX::shutterDescribeInContext(desc, OFX::eContextFilter, nullptr);
    OFX::ofxsPremultDescribeParams(desc, nullptr);
    OFX::ofxsRampDescribeParamType(desc, nullptr, nullptr, OFX::eRampTypeSmooth, false);
    OFX::ofxsTransformDescribeParams(desc, nullptr, nullptr, true, false, false, false);
    // the old names of Ramp Type and Skew Order (type, skewOrder), in an effect of their own: the old Transform
    // params share some names with the new ones
    SxMock::Effect oldMock(nullptr);
    OFX::ImageEffectDescriptor oldDesc( oldMock.handle() );
    OFX::ofxsRampDescribeParamType(oldDesc, nullptr, nullptr, OFX::eRampTypeSmooth, true);
    OFX::ofxsTransformDescribeParams(oldDesc, nullptr, nullptr, true, true, false, false);
    OFX::generatorDescribeFormat(nullptr, desc, eGeneratorExtentSize);
    OFX::ClipDescriptor* dst = desc.defineClip(kOfxImageEffectOutputClipName);
    dst->addSupportedComponent(OFX::ePixelComponentRGBA);
    dst->addSupportedComponent(OFX::ePixelComponentRGB);
    dst->addSupportedComponent(OFX::ePixelComponentAlpha);
    OFX::generatorDescribeOutputComponents(nullptr, desc, *dst, OFX::ePixelComponentRGB);

    checkByID(mock, { kParamFilterType,
                      { "impulse", "box", "bilinear", "cubic", "keys", "simon", "rifman", "mitchell", "parzen", "notch",
                        "lanczos4", "lanczos6", "sinc4" }, OFX::eFilterCubic, true });
    checkByID(mock, { kParamFilterDownscale, { "exact", "rows", "rowsCompat", "feline", "supersampling", "none" },
                      OFX::eFilterDownscaleExact, true });
    checkByID(mock, { kParamShutterOffset, { "centered", "start", "end", "custom" }, eShutterOffsetStart, true });
    checkByID(mock, { kParamPremultChannel, { "r", "g", "b", "a" }, 3, false });
    const std::vector<std::string> rampIDs = { "linear", "plinear", "easein", "easeout", "smooth", "none" };
    checkByID(mock, { kParamRampType, rampIDs, OFX::eRampTypeSmooth, false });
    checkByID(oldMock, { kParamRampTypeOld, rampIDs, OFX::eRampTypeSmooth, false });
    checkByID(mock, { kParamTransformSkewOrder, { "XY", "YX" }, 0, true });
    checkByID(oldMock, { kParamTransformSkewOrderOld, { "XY", "YX" }, 0, true });
    checkByID(mock, { kParamGeneratorExtent, { "format", "size", "project", "default" }, eGeneratorExtentSize,
                      false });
    checkByID(mock, { kParamGeneratorOutputComponents, { "RGBA", "RGB", "Alpha" }, 1, false });
    checkByID(mock, { kParamGeneratorOutputBitDepth, { "32f", "8u" }, 0, false });
    checkChoice(mock, kParamGeneratorFormat);
    // not a choice: Transform's Scale, which this test describes anyway, has no hard range, as in the reference host
    // (#422), with the display range [0.1, 10], under its new and its old name
    for (SxMock::Effect* m : { &mock, &oldMock }) {
        const char* const name = (m == &mock) ? kParamTransformScale : kParamTransformScaleOld;
        const auto& d = m->params.params[name]->props.d;
        check( (d.at(kOfxParamPropMin) == std::vector<double>{ -DBL_MAX, -DBL_MAX }) &&
               (d.at(kOfxParamPropMax) == std::vector<double>{ DBL_MAX, DBL_MAX }) &&
               (d.at(kOfxParamPropDisplayMin) == std::vector<double>{ 0.1, 0.1 }) &&
               (d.at(kOfxParamPropDisplayMax) == std::vector<double>{ 10., 10. }),
               std::string(gProfile->what) + ", " + name + ": no hard range, display range [0.1, 10]" );
    }
}
} // namespace

int
main()
{
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;
    static OfxParameterSuiteV1 prs = *OFX::Private::gParamSuite;
    prs.paramDefine = paramDefine;
    OFX::Private::gParamSuite = &prs;
    static OfxImageEffectSuiteV1 es = *OFX::Private::gEffectSuite;
    es.clipDefine = clipDefine;
    OFX::Private::gEffectSuite = &es;
    // the host supports the generator's components and depths, and several clip depths (for Output Bit Depth)
    OFX::ImageEffectHostDescription* hd = OFX::getImageEffectHostDescription();
    hd->_supportedComponents = { OFX::ePixelComponentRGBA, OFX::ePixelComponentRGB, OFX::ePixelComponentAlpha };
    hd->_supportedPixelDepths = { OFX::eBitDepthFloat, OFX::eBitDepthUByte };
    hd->supportsMultipleClipDepths = true;

    for (const HostProfile& profile : kProfiles) {
        testProfile(profile);
    }
    return SxCheck::summary("choice by id");
}
