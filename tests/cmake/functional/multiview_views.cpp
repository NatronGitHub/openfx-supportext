// functional_multiview_views: hostHasViews(), clampView() and the view params (ofxsMultiView.h), run on the fake
// host of common/MockHost.h, with a host suite fetch (OFX::Private::gHost) that gives the multiview plane suite v2
// (getViewCount), the Vegas stereoscopic suite, or neither, and a paramDefine that has the view chooser and view
// pair types or not.
//
// What it checks:
// - without either suite (an OFX 1.4 host), hostHasViews is false, and clampView returns the index as it is;
// - with the plane suite and three views, hostHasViews is true, and clampView clamps the index to [0, 2];
// - with the plane suite and one view, clampView returns the index as it is;
// - with the Vegas suite only, hostHasViews is true, and the index is not clamped (no view count);
// - a negative index is always 0;
// - defineViewParam and defineViewsParam define the host's view chooser and view pair where it has them, else Int
//   and Int2D params from 0 (left and right); visible on a host with views, hidden on one without; with
//   their label, hint and default (the view given; 0 and 1), not animated (#348);
// - fetchViewParam and fetchViewsParam fetch the param of either type, and getViewsAtTime gives the views clamped.
// Why: openfx-misc's Anaglyph, MixViews, OneView and SideBySide hide their view params on hosts without views,
// and fetch the clamped view: a project saved with more views than the host has must fetch an existing view.
// They share their describe and fetch code through these helpers.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <climits>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "MockHost.h"

#include "ofxsMacros.h" // OVERRIDE
#include "ofxsMultiView.h"
#ifdef OFX_EXTENSIONS_NUKE
#include "nuke/fnOfxExtensions.h"
#endif

#ifndef OFX_EXTENSIONS_NUKE
#error "functional_multiview_views needs OFX_EXTENSIONS_NUKE (openfx::Support's definitions)"
#endif

namespace OFX {
namespace Private {
extern FnOfxImageEffectPlaneSuiteV2* gImageEffectPlaneSuiteV2;
}
}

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

void
check(bool ok,
      const std::string& what)
{
    check( ok, what.c_str() );
}

// the host's view count and suites
int gViewCount = 1;
bool gHasPlaneSuite = false;
bool gHasVegasSuite = false;

OfxStatus
getViewCount(OfxImageEffectHandle,
             int* nViews)
{
    *nViews = gViewCount;

    return kOfxStatOK;
}

FnOfxImageEffectPlaneSuiteV2 gPlaneSuite;
int gVegasSuite; // only its address is used

const void*
fetchSuite(OfxPropertySetHandle,
           const char* name,
           int version)
{
    if ( gHasPlaneSuite && (std::strcmp(name, kFnOfxImageEffectPlaneSuite) == 0) && (version == 2) ) {
        return &gPlaneSuite;
    }
#ifdef OFX_EXTENSIONS_VEGAS
    if ( gHasVegasSuite && (std::strcmp(name, kOfxVegasStereoscopicImageEffectSuite) == 0) && (version == 1) ) {
        return &gVegasSuite;
    }
#endif

    return NULL;
}

OfxHost gHost = { NULL, fetchSuite };

// the host has the plane suite (as the Support library fetches it at load) with nViews views, or the Vegas suite
void
setHost(bool planeSuite,
        bool vegasSuite,
        int nViews)
{
    gHasPlaneSuite = planeSuite;
    gHasVegasSuite = vegasSuite;
    gViewCount = nViews;
    OFX::Private::gImageEffectPlaneSuiteV2 = planeSuite ? &gPlaneSuite : NULL;
}

// paramDefine of the fake host (which has none): the param, in the effect's param set; the view chooser and view
// pair types only if gHasViewParams (as Nuke), else kOfxStatErrUnsupported (as an OFX 1.4 host)
bool gHasViewParams = false;

OfxStatus
paramDefine(OfxParamSetHandle paramSet,
            const char* paramType,
            const char* name,
            OfxPropertySetHandle* propertySet)
{
    if ( !gHasViewParams && ( (std::strcmp(paramType, kFnOfxParamTypeViewChooser) == 0) ||
                              (std::strcmp(paramType, kFnOfxParamTypeViewPair) == 0) ) ) {
        return kOfxStatErrUnsupported;
    }
    SxMock::ParamSet* ps = reinterpret_cast<SxMock::ParamSet*>(paramSet);
    std::unique_ptr<SxMock::Param>& p = ps->params[name];
    p.reset(new SxMock::Param);
    p->name = name;
    p->type = paramType;
    *propertySet = p->props.handle();

    return kOfxStatOK;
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

// the int property of a described param, or -2 if it has none
int
intProp(const SxMock::Param& p,
        const char* name,
        int index = 0)
{
    const auto it = p.props.i.find(name);

    return ( it == p.props.i.end() || (int)it->second.size() <= index ) ? -2 : it->second[index];
}

// the describe of a view and a pair of views on a host with views or not, and with view params or not (a host with
// views and without them is Natron 2.5, whose Support library defines no param of an unknown type)
void
testDescribe(bool views,
             bool viewParams)
{
    const std::string host = std::string(views ? "views" : "no views") + (viewParams ? ", view params: " : ", no view params: ");
    const auto what = [&host](const char* w) { return host + w; };
    setHost(views, false, views ? 2 : 1);
    gHasViewParams = viewParams;
    static OfxParameterSuiteV1 prs = *OFX::Private::gParamSuite;
    prs.paramDefine = paramDefine;
    OfxParameterSuiteV1* const saved = OFX::Private::gParamSuite;
    OFX::Private::gParamSuite = &prs;
    SxMock::Effect mock(NULL);
    OFX::ImageEffectDescriptor desc( mock.handle() );
    OFX::IntParamDescriptor* view = OFX::defineViewParam(desc, "view", "View", "The view.", 1, NULL);
    OFX::Int2DParamDescriptor* pair = OFX::defineViewsParam(desc, "views", "Views", "The views.", NULL);
    check(view && pair, what("the params are defined"));
    const SxMock::Param& v = *mock.params.params["view"];
    const SxMock::Param& vv = *mock.params.params["views"];
    const int secret = views ? 0 : 1;
    if (viewParams) {
        check(v.type == kFnOfxParamTypeViewChooser && vv.type == kFnOfxParamTypeViewPair,
              what("the host's view chooser and view pair"));
        check(intProp(v, kOfxParamPropMin) != 0 && intProp(vv, kOfxParamPropMin) != 0 &&
              vv.props.s.count(kOfxParamPropDimensionLabel) == 0,
              what("the host's view params keep their range, and have no dimension labels"));
    } else {
        check(v.type == kOfxParamTypeInteger && vv.type == kOfxParamTypeInteger2D,
              what("Int and Int2D params"));
        check(intProp(v, kOfxParamPropMin) == 0 && intProp(v, kOfxParamPropMax) == INT_MAX &&
              intProp(v, kOfxParamPropDisplayMin) == 0 && intProp(v, kOfxParamPropDisplayMax) == 1,
              what("the view index is from 0"));
        check(intProp(vv, kOfxParamPropMin, 1) == 0 && intProp(vv, kOfxParamPropMax, 1) == INT_MAX &&
              intProp(vv, kOfxParamPropDisplayMax, 1) == 1 && vv.props.s.count(kOfxParamPropDimensionLabel) &&
              vv.props.s.at(kOfxParamPropDimensionLabel) == std::vector<std::string>{ "left", "right" },
              what("the view indices are from 0, left and right"));
    }
    check(v.props.s.at(kOfxPropLabel) == std::vector<std::string>{ "View" } &&
          v.props.s.at(kOfxParamPropHint) == std::vector<std::string>{ "The view." } &&
          vv.props.s.at(kOfxPropLabel) == std::vector<std::string>{ "Views" } &&
          vv.props.s.at(kOfxParamPropHint) == std::vector<std::string>{ "The views." },
          what("the label and hint"));
    check(intProp(v, kOfxParamPropDefault) == 1 && intProp(vv, kOfxParamPropDefault) == 0 &&
          intProp(vv, kOfxParamPropDefault, 1) == 1, what("the defaults"));
    check(intProp(v, kOfxParamPropAnimates) == 0 && intProp(vv, kOfxParamPropAnimates) == 0, what("not animated"));
    check(intProp(v, kOfxParamPropSecret) == secret && intProp(vv, kOfxParamPropSecret) == secret &&
          intProp(v, kOfxParamPropEnabled) == 1 - secret && intProp(vv, kOfxParamPropEnabled) == 1 - secret,
          what(views ? "visible" : "hidden"));
    OFX::Private::gParamSuite = saved;
    gHasViewParams = false;
}

// the fetch of the params of either type, and the clamped views
void
testFetch()
{
    for (int views = 0; views < 2; ++views) {
        SxMock::Effect mock(NULL);
        mock.addClip(kOfxImageEffectOutputClipName);
        mock.addParam("view", views ? kFnOfxParamTypeViewChooser : kOfxParamTypeInteger, std::vector<double>{ 1. });
        mock.addParam("views", views ? kFnOfxParamTypeViewPair : kOfxParamTypeInteger2D, std::vector<double>{ 5., -1. });
        TestEffect effect( mock.handle() );
        OFX::IntParam* view = OFX::fetchViewParam(effect, "view");
        OFX::Int2DParam* pair = OFX::fetchViewsParam(effect, "views");
        check( view && view->getType() == (views ? OFX::eViewChooserParam : OFX::eIntParam) &&
               pair && pair->getType() == (views ? OFX::eViewPairParam : OFX::eInt2DParam),
               views ? "fetch: the view chooser and view pair" : "fetch: the Int and Int2D params" );
        if (!views) { // (the fake host gives no value of the view types)
            setHost(true, false, 3);
            int left = -2, right = -2;
            OFX::getViewsAtTime(effect, *pair, 0., &left, &right);
            check(left == 2 && right == 0, "three views: the pair of views clamped to [0, 2]");
        }
    }
}
} // namespace

int
main()
{
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;
    std::memset( &gPlaneSuite, 0, sizeof(gPlaneSuite) );
    gPlaneSuite.getViewCount = getViewCount;
    OFX::Private::gHost = &gHost;
    SxMock::Effect mock(NULL);
    mock.addClip(kOfxImageEffectOutputClipName);
    TestEffect effect( mock.handle() );

    // an OFX 1.4 host: no suite
    setHost(false, false, 1);
    check(!OFX::hostHasViews(), "no suite: no views");
    check(OFX::clampView(effect, 5) == 5 && OFX::clampView(effect, 0) == 0, "no suite: the index as it is");
    check(OFX::clampView(effect, -1) == 0, "no suite: a negative index is 0");

    // the plane suite, three views: clamped to [0, 2]
    setHost(true, false, 3);
    check(OFX::hostHasViews(), "plane suite: views");
    check(OFX::clampView(effect, 5) == 2 && OFX::clampView(effect, 2) == 2 && OFX::clampView(effect, 1) == 1,
          "three views: the index clamped to [0, 2]");
    check(OFX::clampView(effect, -1) == 0, "three views: a negative index is 0");

    // the plane suite, one view: the index as it is
    setHost(true, false, 1);
    check(OFX::clampView(effect, 7) == 7 && OFX::clampView(effect, -3) == 0, "one view: the index as it is, a negative one 0");

#ifdef OFX_EXTENSIONS_VEGAS
    // the Vegas stereoscopic suite only: views, no view count
    setHost(false, true, 1);
    check(OFX::hostHasViews(), "Vegas suite: views");
    check(OFX::clampView(effect, 5) == 5 && OFX::clampView(effect, -1) == 0, "Vegas suite: the index as it is, a negative one 0");
#endif

    for (int views = 0; views < 2; ++views) {
        for (int viewParams = 0; viewParams < 2; ++viewParams) {
            testDescribe(views != 0, viewParams != 0);
        }
    }
    testFetch();

    OFX::Private::gHost = NULL;
    OFX::Private::gImageEffectPlaneSuiteV2 = NULL;
    std::printf("multiview views: %d checks, %d failed\n", gChecks, gFailures);

    return gFailures ? 1 : 0;
}
