// functional_premult_changed: ofxsPremultDescribeParamChanged() (ofxsRGBAProcessing.h, #348) describes the hidden
// param that records that the user changed (Un)premult, on the fake host of common/MockHost.h, and
// ofxsPremultUpdateFromSourceClip() follows it.
//
// What it checks:
// - kParamPremultChanged is "premultChanged", the name of openfx-misc's params, which may define it again;
// - the param is a Boolean, false by default, hidden and disabled, not animated, its changes don't render again,
//   and it is on the page given;
// - with that param false, connecting a premultiplied RGBA source by hand checks (Un)premult; once it is true,
//   (Un)premult is left as it is.
// - ofxsProcessDescribeParams() checks R, G, B and A by default, and leaves A unchecked with
//   ProcessAlphaEnum::eProcessAlphaUnchecked; without alpha (false, or eProcessAlphaNone), it describes no A.
// Why: openfx-misc's colour plug-ins (Grade, Gamma, Invert...) describe that param the same way in 27 files.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "MockHost.h"

#include "ofxsMacros.h" // OVERRIDE
#include "ofxsRGBAProcessing.h"

// openfx-misc's plug-ins define it too, after the include: an identical redefinition, no warning (-Werror)
#define kParamPremultChanged "premultChanged"

namespace {

int gChecks = 0;
int gFailures = 0;

void
check(bool ok,
      const char* what)
{
    ++gChecks;
    if (!ok) {
        ++gFailures;
        std::printf("FAIL: %s\n", what);
    }
}

// paramDefine of the fake host (which has none): the param, in the effect's param set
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
    *propertySet = p->props.handle();

    return kOfxStatOK;
}

// the int property of a described param, or -2 if it has none
int
intProp(const SxMock::Param& p,
        const char* name)
{
    const auto it = p.props.i.find(name);

    return ( it == p.props.i.end() || it->second.empty() ) ? -2 : it->second[0];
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
    SxMock::install();
    check(std::string(kParamPremultChanged) == "premultChanged", "kParamPremultChanged is premultChanged");
    {
        static OfxParameterSuiteV1 prs = *OFX::Private::gParamSuite;
        prs.paramDefine = paramDefine;
        OfxParameterSuiteV1* const saved = OFX::Private::gParamSuite;
        OFX::Private::gParamSuite = &prs;
        SxMock::Effect mock(NULL);
        OFX::ImageEffectDescriptor desc( mock.handle() );
        OFX::PageParamDescriptor* page = desc.definePageParam("Controls");
        OFX::BooleanParamDescriptor* param = OFX::ofxsPremultDescribeParamChanged(desc, kParamPremultChanged, page);
        const auto it = mock.params.params.find(kParamPremultChanged);
        check(param && it != mock.params.params.end() && it->second->type == kOfxParamTypeBoolean, "a Boolean param");
        if ( it != mock.params.params.end() ) {
            const SxMock::Param& p = *it->second;
            check(intProp(p, kOfxParamPropDefault) == 0, "false by default");
            check(intProp(p, kOfxParamPropSecret) == 1 && intProp(p, kOfxParamPropEnabled) == 0, "hidden and disabled");
            check(intProp(p, kOfxParamPropAnimates) == 0, "not animated");
            check(intProp(p, kOfxParamPropEvaluateOnChange) == 0, "its changes don't render again");
        }
        const SxMock::Param& pageParam = *mock.params.params["Controls"];
        check(pageParam.props.s.count(kOfxParamPropPageChild) &&
              pageParam.props.s.at(kOfxParamPropPageChild) == std::vector<std::string>{ kParamPremultChanged },
              "on the page");
        OFX::Private::gParamSuite = saved;
    }

    // the channel selector's defaults: A checked (true, eProcessAlphaChecked), unchecked (eProcessAlphaUnchecked), and
    // no A (false, eProcessAlphaNone)
    for (int c = 0; c < 5; ++c) {
        const bool alpha = (c != 2) && (c != 4);
        const bool alphaDefault = (c == 0) || (c == 3);
        static OfxParameterSuiteV1 prs = *OFX::Private::gParamSuite;
        prs.paramDefine = paramDefine;
        OfxParameterSuiteV1* const saved = OFX::Private::gParamSuite;
        OFX::Private::gParamSuite = &prs;
        SxMock::Effect mock(NULL);
        OFX::ImageEffectDescriptor desc( mock.handle() );
        OFX::PageParamDescriptor* page = desc.definePageParam("Controls");
        if (c < 3) {
            const OFX::ProcessAlphaEnum a[3] = { OFX::ProcessAlphaEnum::eProcessAlphaChecked,
                                                 OFX::ProcessAlphaEnum::eProcessAlphaUnchecked,
                                                 OFX::ProcessAlphaEnum::eProcessAlphaNone };
            OFX::ofxsProcessDescribeParams(desc, page, a[c]);
        } else {
            OFX::ofxsProcessDescribeParams(desc, page, alpha); // the bool overload
        }
        const char* const names[4] = { kOfxsParamProcessR, kOfxsParamProcessG, kOfxsParamProcessB, kOfxsParamProcessA };
        for (int i = 0; i < 4; ++i) {
            const auto it = mock.params.params.find(names[i]);
            if ( (i == 3) && !alpha ) {
                check(it == mock.params.params.end(), "ofxsProcessDescribeParams without alpha: no A");
                continue;
            }
            check(it != mock.params.params.end() && intProp(*it->second, kOfxParamPropDefault) == ( (i < 3) || alphaDefault ),
                  "ofxsProcessDescribeParams: the default of R, G, B and A");
        }
        OFX::Private::gParamSuite = saved;
    }

    // the instance: (Un)premult follows a premultiplied source connected by hand until premultChanged is true
    for (int changed = 0; changed < 2; ++changed) {
        SxMock::Host host;
        SxMock::currentHost() = &host;
        SxMock::Effect mock(&host);
        mock.addClip(kOfxImageEffectOutputClipName);
        SxMock::Props& src = mock.addClip(kOfxImageEffectSimpleSourceClipName);
        src.s[kOfxImageEffectPropPreMultiplication] = { kOfxImagePreMultiplied };
        mock.addParam(kParamPremult, kOfxParamTypeBoolean, std::vector<double>{ 0. });
        mock.addParam(kParamPremultChanged, kOfxParamTypeBoolean, std::vector<double>{ (double)changed });
        TestEffect effect( mock.handle() );
        OFX::InstanceChangedArgs args = OFX::InstanceChangedArgs();
        args.reason = OFX::eChangeUserEdit;
        args.time = 0.;
        args.renderScale.x = args.renderScale.y = 1.;
        OFX::ofxsPremultUpdateFromSourceClip(args, kOfxImageEffectSimpleSourceClipName,
                                             effect.fetchClip(kOfxImageEffectSimpleSourceClipName),
                                             effect.fetchBooleanParam(kParamPremult),
                                             effect.fetchBooleanParam(kParamPremultChanged));
        check(mock.params.params[kParamPremult]->value[0] == (changed ? 0. : 1.),
              changed ? "changed by the user: (Un)premult is left" : "not changed: (Un)premult follows the source");
        SxMock::currentHost() = NULL;
    }
    std::printf("premult changed: %d checks, %d failed\n", gChecks, gFailures);

    return gFailures ? 1 : 0;
}
